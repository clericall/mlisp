// MLESP Launcher - GUI front end for the daemon + overlay.
//
// Replaces launch_overlay.ps1: same flow (adb -> daemon -> adb forward ->
// wait for entities -> start the overlay) but with visible status instead of a
// console full of dots. All slow work runs on a worker thread so the window
// never freezes.
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef EM_SETBKGNDCOLOR
#define EM_SETBKGNDCOLOR 0x00D9u
#endif

#include "Auth.h"
#include "..\shared\Protocol.h"
#include "AutoTest.h"
#include "LaunchGate.h"

namespace {

const char* const kTarget = "com.mobile.legends:UnityKillsMe";
const char* const kRemoteBin = "/data/local/tmp/.mdservice";
const int   kReadyTimeoutSec = 600;

enum Dot { kIdle = 0, kOk, kWarn, kErr };

struct Row {
    const char* label;
    std::string value;
    int         dot;
};

struct Shared {
    std::mutex  mu;
    Row         rows[4];
    bool        busy = false;
    bool        ready = false;
    std::string phase;
};

Shared        g_sh;
CRITICAL_SECTION g_ui;
std::vector<std::string> g_lines;
std::atomic<bool> g_cancel{false};
std::thread      g_worker;

std::string g_dir;
std::string g_adb;
HINSTANCE   g_inst = nullptr;
HWND        g_main = nullptr;
HWND        g_log = nullptr;
HWND        g_key = nullptr;
HFONT       g_font = nullptr;
HFONT       g_fontBold = nullptr;
HBRUSH      g_bgBrush = nullptr;
HFONT       g_fontSmall = nullptr;
HFONT       g_fontTitle = nullptr;
HFONT       g_fontMono = nullptr;
std::atomic<int> g_mode{0};

// Must outlive StartOverlay: when this is destroyed the pipe closes and the
// client's watcher exits the process.
static gate::Server g_gateServer;

struct Mode { const char* label; const char* hint; const char* args; };
const Mode kModes[] = {
    {"Normal",     "overlay + radar",              "--overlay"},
    {"Stream",     "radar window for Discord/OBS",  "--overlay --stream"},
    {"Stream XL",  "stream, large radar",          "--overlay --stream --radar 300"},
    {"No radar",   "boxes and lines only",         "--overlay --noradar"},
};
constexpr int kModeCount = 4;

std::atomic<bool> g_licensed{false};

bool        g_verbose = false;
bool        g_hoverStart = false, g_hoverStop = false;

// ---------------------------------------------------------------- palette
const COLORREF kBg        = RGB(0x14, 0x17, 0x1C);
const COLORREF kPanel     = RGB(0x1B, 0x1F, 0x26);
const COLORREF kPanelEdge = RGB(0x2A, 0x30, 0x3A);
const COLORREF kText      = RGB(0xE6, 0xE9, 0xEF);
const COLORREF kDim       = RGB(0x8A, 0x93, 0xA3);
const COLORREF kAccent    = RGB(0xE8, 0x45, 0x3C);
const COLORREF clrOk      = RGB(0x3D, 0xD6, 0x8C);
const COLORREF clrWarn    = RGB(0xF5, 0xA6, 0x23);
const COLORREF clrErr     = RGB(0xFF, 0x5C, 0x5C);
const COLORREF clrIdle    = RGB(0x4A, 0x52, 0x61);

// ---------------------------------------------------------------- helpers
std::wstring Widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string Trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::string ExeDir() {
    char buf[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string p(buf);
    size_t slash = p.find_last_of("\\/");
    return slash == std::string::npos ? std::string(".") : p.substr(0, slash);
}

// Run a console tool with no window, capturing stdout+stderr.
bool RunCapture(const std::string& exe, const std::string& args, std::string* out,
                DWORD waitMs = 60000) {
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si = {sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    // All three handles must be valid or the child's stdio never initialises,
    // which silently loses its stderr output.
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi = {0};

    std::string cmd = "\"" + exe + "\" " + args;
    std::vector<char> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back('\0');

    if (!CreateProcessA(exe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(rd);
        CloseHandle(wr);
        return false;
    }
    CloseHandle(wr);

    std::string acc;
    char buf[4096];
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail == 0) {
            if (WaitForSingleObject(pi.hProcess, 10) == WAIT_OBJECT_0) {
                DWORD left = 0;
                if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &left, nullptr) || left == 0) break;
            }
            continue;
        }
        DWORD want = avail < sizeof(buf) ? avail : (DWORD)sizeof(buf);
        DWORD got = 0;
        if (!ReadFile(rd, buf, want, &got, nullptr) || got == 0) break;
        acc.append(buf, got);
        if (acc.size() > (1u << 20)) break;
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
            DWORD left = 0;
            if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &left, nullptr) || left == 0) break;
        }
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT &&
            WaitForSingleObject(pi.hProcess, 0) != WAIT_TIMEOUT) break;
    }
    if (WaitForSingleObject(pi.hProcess, waitMs) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 0);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    if (out) *out = acc;
    return true;
}

// adb shell "su -c '<cmd>'" as a single adb argument, so the quotes survive the
// trip through the Windows command line parser and reach the device shell.
std::string ShellArg(const std::string& cmd) {
    return "shell \"su -c '" + cmd + "'\"";
}

bool Adb(const std::string& args, std::string* out, DWORD waitMs = 60000) {
    return RunCapture(g_adb, args, out, waitMs);
}

// Log lines are buffered and the UI is told to repaint. This must never use
// SendMessage from the worker: the UI thread can be sitting in join() waiting
// for that worker, and the two would wait on each other forever.
void LogLine(const std::string& line) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    char stamp[16];
    snprintf(stamp, sizeof stamp, "%02d:%02d:%02d  ", st.wHour, st.wMinute, st.wSecond);

    EnterCriticalSection(&g_ui);
    g_lines.push_back(std::string(stamp) + line);
    if (g_lines.size() > 500) g_lines.erase(g_lines.begin());
    LeaveCriticalSection(&g_ui);
    if (g_main) PostMessage(g_main, WM_APP + 1, 0, 0);
}

void FlushLog() {
    EnterCriticalSection(&g_ui);
    std::string all;
    for (const std::string& l : g_lines) {
        all += l;
        all += "\r\n";
    }
    LeaveCriticalSection(&g_ui);
}
void SetRow(int idx, int dot, const std::string& value) {
    EnterCriticalSection(&g_ui);
    g_sh.rows[idx].dot = dot;
    g_sh.rows[idx].value = value;
    LeaveCriticalSection(&g_ui);
    PostMessage(g_main, WM_APP + 1, 0, 0);
}

void SetPhase(const std::string& phase, bool busy, bool ready) {
    EnterCriticalSection(&g_ui);
    g_sh.phase = phase;
    g_sh.busy = busy;
    g_sh.ready = ready;
    LeaveCriticalSection(&g_ui);
    PostMessage(g_main, WM_APP + 1, 0, 0);
}

// ---------------------------------------------------------------- protocol
bool Probe(uint64_t* count, uint64_t* state) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return false;

    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(MLRD_HOST_PORT);
    a.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (connect(s, (sockaddr*)&a, sizeof a) != 0) {
        closesocket(s);
        return false;
    }

    auto sendAll = [&](const void* p, size_t n) {
        const char* c = (const char*)p;
        size_t left = n;
        while (left) {
            int k = send(s, c, (int)left, 0);
            if (k <= 0) return false;
            c += k;
            left -= (size_t)k;
        }
        return true;
    };
    auto recvAll = [&](void* p, size_t n) {
        char* c = (char*)p;
        size_t left = n;
        while (left) {
            int k = recv(s, c, (int)left, 0);
            if (k <= 0) return false;
            c += k;
            left -= (size_t)k;
        }
        return true;
    };

    size_t tlen = strlen(kTarget) + 1;
    MlrdReq req = {};
    req.magic = MLRD_MAGIC;
    req.op = OP_ATTACH;
    req.a = MLRD_VERSION;
    req.payload_len = (uint32_t)tlen;
    MlrdResp resp = {};

    bool ok = sendAll(&req, sizeof req) && sendAll(kTarget, tlen) &&
              recvAll(&resp, sizeof resp) && resp.status == ST_OK;
    if (ok) {
        MlrdReq f = {};
        f.magic = MLRD_MAGIC;
        f.op = OP_ESP_FRAME;
        ok = sendAll(&f, sizeof f) && recvAll(&resp, sizeof resp) && resp.status == ST_OK;
    }
    if (ok) {
        if (count) *count = resp.a;
        if (state) *state = resp.b;
        uint32_t left = resp.payload_len;
        std::vector<char> sink(64 * 1024);
        while (left) {
            size_t want = left < sink.size() ? left : sink.size();
            int k = recv(s, sink.data(), (int)want, 0);
            if (k <= 0) break;
            left -= (uint32_t)k;
        }
    }
    closesocket(s);
    return ok;
}

bool DaemonRunning(std::string* psOut) {
    std::string out;
    if (!Adb(ShellArg("ps -A"), &out)) return false;
    if (psOut) *psOut = out;
    return out.find("mdservice") != std::string::npos;
}

std::string GamePid() {
    std::string out;
    if (!Adb(ShellArg(std::string("pidof ") + kTarget), &out)) return "";
    return Trim(out);
}

// ---------------------------------------------------------------- flow
// Start a program and return immediately. Must not go through RunCapture:
// that waits on the handle and kills the process when the wait expires, which
// would take the overlay down a few seconds after launching it.
void StartDetached(const std::string& exe, const std::string& args) {
    STARTUPINFOA si = {sizeof(si)};
    PROCESS_INFORMATION pi = {0};
    std::string cmd = "\"" + exe + "\" " + args;
    std::vector<char> buf(cmd.begin(), cmd.end());
    buf.push_back('\0');
    if (!CreateProcessA(exe.c_str(), buf.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        nullptr, &si, &pi)) {
        LogLine("Failed to launch overlay (error " + std::to_string(GetLastError()) + ")");
        return;
    }
    // If it dies straight away, say so instead of silently showing nothing.
    if (WaitForSingleObject(pi.hProcess, 2500) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        LogLine("Overlay exited immediately (code " + std::to_string(code) + ")");
    } else {
        LogLine("Overlay running (pid " + std::to_string(pi.dwProcessId) + ")");
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
}

void StartOverlay() {
    int m = g_mode.load();
    const Mode& md = kModes[m];
    // A stale client would fight over the socket, so replace it.
    RunCapture("taskkill.exe", "/f /im MLESP.exe", nullptr, 15000);

    // Prove to the client that a real launcher is behind it. Without this the
    // client refuses to run at all.
    gate::Server& srv = g_gateServer;
    if (!srv.Create()) {
        LogLine("Could not create the launcher handshake pipe.");
        StartDetached(g_dir + "\\MLESP.exe", md.args);
        return;
    }
    gate::ExportEnv(srv.pipeName(), srv.token());

    // Status channel. The client appends the reason it cannot start, which a
    // GUI launcher would otherwise never see - without this the overlay just
    // fails to appear and the log says "starting overlay" and nothing else.
    static std::atomic<int> gen{0};
    int g = ++gen;
    char tmp[MAX_PATH] = {0};
    if (!GetTempPathA(sizeof tmp, tmp)) strcpy_s(tmp, ".");
    char path[MAX_PATH] = {0};
    snprintf(path, sizeof path, "%smlesp_status_%d_%d.txt", tmp,
             (int)GetCurrentProcessId(), g);
    DeleteFileA(path);
    SetEnvironmentVariableA("MLESP_STATUS_FILE", path);

    // Capture by reference: a copy would close the shared pipe handle when the
    // thread unwound and take the live client down with it.
    std::thread serve([&srv]() { srv.Serve(); });
    serve.detach();

    LogLine(std::string("Mode: ") + md.label + "  (" + md.hint + ")");
    StartDetached(g_dir + "\\MLESP.exe", md.args);

    std::thread watch([path]() {
        DWORD offset = 0;

        for (int i = 0; i < 80; ++i) {
            HANDLE h = CreateFileA(path, GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_TEMPORARY, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER size = {};
                GetFileSizeEx(h, &size);
                if ((DWORD)size.QuadPart > offset) {
                    SetFilePointer(h, offset, nullptr, FILE_BEGIN);
                    std::string acc;
                    char buf[512];
                    DWORD got = 0;
                    while (ReadFile(h, buf, sizeof buf - 1, &got, nullptr) && got) {
                        acc.append(buf, got);
                        if (acc.size() > (1u << 16)) break;
                    }
                    offset = (DWORD)size.QuadPart;
                    size_t pos;
                    while ((pos = acc.find('\n')) != std::string::npos) {
                        std::string line = Trim(acc.substr(0, pos));
                        acc.erase(0, pos + 1);
                        if (!line.empty()) LogLine("client: " + line);
                    }
                }
                CloseHandle(h);
            }
            Sleep(250);
        }
    });
    watch.detach();
}

// Parse "adb devices" and return the serial to use.
// Prefers a ready device; falls back to an offline one so we can report it.
std::string FirstDevice(const std::string& out) {
    std::string offline;
    size_t pos = 0;
    while (pos < out.size()) {
        size_t eol = out.find('\n', pos);
        if (eol == std::string::npos) eol = out.size();
        std::string line = Trim(out.substr(pos, eol - pos));
        pos = eol + 1;
        if (line.empty()) continue;
        if (line.rfind("List of devices", 0) == 0) continue;
        if (line.rfind("*", 0) == 0) continue;
        size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        std::string serial = Trim(line.substr(0, tab));
        std::string state = Trim(line.substr(tab + 1));
        if (state == "device") return serial;
        if (offline.empty() && !state.empty() && state != "unauthorized")
            offline = serial;
    }
    return offline;
}

// Find a usable device, retrying while the emulator finishes booting.
//
// Deliberately does NOT "adb disconnect 127.0.0.1:5555" any more: that is the
// port LDPlayer actually serves adb on, so the old blind disconnect could
// remove the only registration we had and report "no device" on a running
// emulator. Instead we ask adb to connect, then re-read the list.
std::string EnsureDevice() {
    std::string lastSeen;
    for (int attempt = 0; attempt < 8; ++attempt) {
        std::string out;
        if (Adb("devices", &out, 15000)) {
            std::string serial = FirstDevice(out);
            if (!serial.empty() && serial.rfind("emulator-", 0) == 0) return serial;
            if (!serial.empty()) lastSeen = serial;
            else lastSeen.clear();
        }
        if (attempt == 1) {
            // The emulator may not have registered itself with this adb server.
            Adb("connect 127.0.0.1:5555", nullptr, 15000);
        }
        Sleep(attempt < 3 ? 1000 : 2000);
    }
    return lastSeen;
}

void Worker() {
    SetRow(0, kWarn, "looking for device...");
    std::string serial = EnsureDevice();
    if (serial.empty()) {
        SetRow(0, kErr, "no device");
        SetRow(3, kErr, "start LDPlayer first");
        SetPhase("No device connected", false, false);
        LogLine("No adb device. Start LDPlayer, wait for it to finish loading, then press Start.");
        return;
    }
    SetRow(0, kOk, serial);

    auto refreshGame = [&]() {
        std::string pid = GamePid();
        if (pid.empty()) {
            SetRow(1, kErr, "not running");
            return false;
        }
        std::string first = pid.substr(0, pid.find(' '));
        SetRow(1, kOk, "running (pid " + first + ")");
        return true;
    };
    refreshGame();

    SetPhase("Starting daemon...", true, false);
    if (DaemonRunning(nullptr)) {
        LogLine("Daemon already running - reusing it.");
        SetRow(2, kOk, "running");
    } else {
        LogLine("Pushing daemon to device...");
        std::string local = g_dir + "\\daemon\\mlrd.exe";
        std::string out;
        if (!Adb("push \"" + local + "\" " + kRemoteBin, &out, 120000) ||
            out.find("1 file pushed") == std::string::npos) {
            SetRow(2, kErr, "push failed");
            SetPhase("Failed to push daemon", false, false);
            LogLine("Could not push daemon\\mlrd.exe - was the project built?");
            return;
        }
        Adb(ShellArg("chmod 755 " + std::string(kRemoteBin)), nullptr, 20000);

        std::string cmd = "nohup " + std::string(kRemoteBin) + " --name " + kTarget + " ";
        if (g_verbose) cmd += "--v > /data/local/tmp/.mdservice.log 2>&1 ";
        else cmd += ">/dev/null 2>&1 ";
        cmd += "</dev/null &";
        Adb(ShellArg(cmd), nullptr, 30000);

        for (int i = 0; i < 20 && !g_cancel.load(); ++i) {
            Sleep(300);
            if (DaemonRunning(nullptr)) break;
        }
        if (DaemonRunning(nullptr)) {
            LogLine(g_verbose ? "Daemon started (verbose log on device)."
                              : "Daemon started.");
            SetRow(2, kOk, "running");
        } else {
            SetRow(2, kErr, "failed to start");
            SetPhase("Daemon failed to start", false, false);
            LogLine("Daemon did not start. Root (su) access is required.");
            return;
        }
    }

    Adb("forward tcp:28960 localabstract:" MLRD_SOCKET_NAME, nullptr, 20000);
    LogLine("Waiting for entities (are you in a match?)...");

    int waited = 0;
    while (waited < kReadyTimeoutSec && !g_cancel.load()) {
        refreshGame();
        uint64_t count = 0, st = 1;
        if (Probe(&count, &st) && st == 0 && count > 0) {
            char buf[64];
            snprintf(buf, sizeof buf, "%llu entities", (unsigned long long)count);
            SetRow(3, kOk, buf);
            SetPhase("Ready", false, true);
            LogLine("Ready - starting overlay.");
            StartOverlay();
            return;
        }
        if (waited == 0) SetRow(3, kWarn, "discovering...");
        Sleep(1000);
        ++waited;
        if (waited % 5 == 0) {
            char buf[64];
            snprintf(buf, sizeof buf, "discovering... %ds", waited);
            SetRow(3, kWarn, buf);
        }
    }
    if (g_cancel.load()) {
        SetPhase("Cancelled", false, false);
        return;
    }
    SetRow(3, kErr, "timed out");
    SetPhase("Timed out waiting for entities", false, false);
    LogLine("Timed out. The daemon only reports entities inside a match.");
}

void StopEverything() {
    g_cancel.store(true);
    RunCapture("taskkill.exe", "/f /im MLESP.exe", nullptr, 15000);
    Adb(ShellArg("pkill -x .mdservice"), nullptr, 20000);
    LogLine("Stopped overlay and daemon.");
    SetRow(2, kIdle, "stopped");
    SetRow(3, kIdle, "not started");
    SetPhase("Ready", false, false);
}

void BeginStart() {
    bool busy;
    EnterCriticalSection(&g_ui);
    busy = g_sh.busy;
    LeaveCriticalSection(&g_ui);
    if (busy) {
        LogLine("Already starting - wait for it to finish.");
        return;
    }
    g_cancel.store(false);
    LogLine("---- start ----");
    if (g_worker.joinable()) g_worker.detach();
    g_worker = std::thread(Worker);
}
void DoLogin() {
    if (!auth::Configured()) {
        LogLine("Licensing is not configured - set name and ownerid in mlesp_auth.ini.");
        return;
    }
    int len = GetWindowTextLengthW(g_key);
    if (len == 0) {
        LogLine("Enter your license key first.");
        SetFocus(g_key);
        return;
    }
    std::wstring w((size_t)len + 1, L'\0');
    GetWindowTextW(g_key, &w[0], len + 1);
    std::string key(w.begin(), w.begin() + len);

    SetRow(0, kWarn, "checking license...");
    LogLine("Verifying license...");
    std::string msg;
    auth::Status s = auth::Verify(key, &msg);
    if (s == auth::Status::Ok) {
        g_licensed.store(true);
        LogLine(std::string("License accepted. ") + msg);
        SetWindowTextW(g_key, L"");
        InvalidateRect(g_main, nullptr, FALSE);
    } else {
        g_licensed.store(false);
        LogLine(std::string("License rejected: ") + msg);
        InvalidateRect(g_main, nullptr, FALSE);
    }
}

// Re-check a previously activated license without asking for the key again.
void CheckCachedLicense() {
    if (!auth::Required() || !auth::Configured()) return;
    if (!auth::HasCachedLicense()) return;
    std::string msg;
    auth::Status s = auth::VerifyCached(&msg);
    if (s == auth::Status::Ok) {
        g_licensed.store(true);
        LogLine("License verified from this machine.");
        InvalidateRect(g_main, nullptr, FALSE);
    } else {
        LogLine(std::string("Saved license not valid: ") + msg);
    }
}
std::string WideToUtf8(const wchar_t* w) {
    if (!w || !*w) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s((size_t)(n > 0 ? n - 1 : 0), 0);
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

// ---------------------------------------------------------------- painting
void FillRoundRect(HDC dc, RECT r, COLORREF fill, COLORREF edge) {
    HPEN pen = CreatePen(PS_SOLID, 1, edge);
    HBRUSH br = CreateSolidBrush(fill);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBr = SelectObject(dc, br);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, 10, 10);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBr);
    DeleteObject(pen);
    DeleteObject(br);
}

void DrawDot(HDC dc, int cx, int cy, int dot) {
    COLORREF c = clrIdle;
    switch (dot) {
        case kOk:   c = clrOk; break;
        case kWarn: c = clrWarn; break;
        case kErr:  c = clrErr; break;
        default:    c = clrIdle; break;
    }
    HBRUSH br = CreateSolidBrush(c);
    HGDIOBJ old = SelectObject(dc, br);
    HPEN pen = CreatePen(PS_NULL, 0, 0);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    Ellipse(dc, cx - 4, cy - 4, cx + 5, cy + 5);
    SelectObject(dc, oldPen);
    SelectObject(dc, old);
    DeleteObject(br);
    DeleteObject(pen);
}

const wchar_t* kRowLabels[4] = {L"Device", L"Game", L"Daemon", L"Discovery"};

// Layout (client area is 560 x 636)
RECT g_editKey  = {96, 90, 424, 114};
RECT g_btnLogin = {436, 88, 524, 116};
RECT g_btnStart = {20, 576, 200, 616};
RECT g_btnStop  = {212, 576, 332, 616};
RECT g_btnChk   = {350, 582, 540, 610};

RECT ModeRect(int i) {
    const int w = 124, gap = 8, top = 530;
    return RECT{20 + i * (w + gap), top, 20 + i * (w + gap) + w, top + 34};
}

void DrawButton(HDC dc, const RECT& r, const wchar_t* text, bool hover, bool accent,
                bool disabled = false) {
    COLORREF fill = accent ? kAccent : kPanel;
    if (disabled) fill = RGB(0x22, 0x26, 0x2C);
    else if (hover) fill = accent ? RGB(0xF2, 0x59, 0x50) : RGB(0x24, 0x29, 0x32);
    FillRoundRect(dc, r, fill, accent ? fill : kPanelEdge);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, disabled ? RGB(0x5A, 0x62, 0x70)
                              : (accent ? RGB(0xFF, 0xFF, 0xFF) : kText));
    HFONT f = (HFONT)SelectObject(dc, accent ? g_fontBold : g_font);
    RECT t = r;
    if (accent) t.top -= 1;   // optical centring for the bold face
    DrawTextW(dc, text, -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, f);
}

LRESULT HitTest(int x, int y, bool* onChk) {
    auto inside = [&](const RECT& r) {
        POINT p{x, y};
        return PtInRect(&r, p);
    };
    if (inside(g_btnLogin)) return 4;
    if (inside(g_btnStart)) return 1;
    if (inside(g_btnStop)) return 2;
    if (inside(g_btnChk)) { *onChk = true; return 3; }
    for (int i = 0; i < kModeCount; ++i)
        if (inside(ModeRect(i))) return 10 + i;
    return 0;
}

// Rolling activity view, drawn by hand. A real EDIT control drags in the
// system scrollbar and focus rectangle, which is bright white against this
// palette and was the ugliest thing on screen.
void DrawLog(HDC dc, const RECT& box, int clientW) {
    FillRoundRect(dc, box, RGB(0x15, 0x18, 0x1D), kPanelEdge);

    SetBkMode(dc, TRANSPARENT);
    HFONT f = (HFONT)SelectObject(dc, g_fontSmall);
    SetTextColor(dc, RGB(0x6C, 0x75, 0x84));
    RECT cap = {box.left + 14, box.top + 8, box.right - 14, box.top + 26};
    DrawTextW(dc, L"ACTIVITY", -1, &cap, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, f);

    const int lh = 17;
    const int top = box.top + 32;
    const int capacity = (box.bottom - 8 - top) / lh;
    if (capacity < 1) return;

    size_t total = g_lines.size();
    size_t first = total > (size_t)capacity ? total - (size_t)capacity : 0;

    HFONT mono = (HFONT)SelectObject(dc, g_fontMono);
    for (size_t i = first; i < total; ++i) {
        const std::string& line = g_lines[i];
        int y = top + (int)(i - first) * lh;

        // Timestamp in a muted colour, message in the normal one. The mono
        // face keeps the two columns aligned.
        size_t sp = line.find("  ");
        if (sp != std::string::npos && sp <= 9) {
            SetTextColor(dc, RGB(0x55, 0x5D, 0x6A));
            RECT t1 = {box.left + 14, y, box.left + 14 + 58, y + lh};
            DrawTextW(dc, Widen(line.substr(0, sp)).c_str(), -1, &t1,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            SetTextColor(dc, kText);
            RECT t2 = {box.left + 78, y, box.right - 14, y + lh};
            DrawTextW(dc, Widen(line.substr(sp + 2)).c_str(), -1, &t2,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        } else {
            SetTextColor(dc, kText);
            RECT t = {box.left + 14, y, box.right - 14, y + lh};
            DrawTextW(dc, Widen(line).c_str(), -1, &t,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
    }
    SelectObject(dc, mono);

    // Fade hint when there is more history than fits.
    if (total > (size_t)capacity) {
        RECT fade = {box.right - 92, box.bottom - 22, box.right - 14, box.bottom - 6};
        SetBkMode(dc, TRANSPARENT);
        HFONT f2 = (HFONT)SelectObject(dc, g_fontSmall);
        SetTextColor(dc, RGB(0x55, 0x5D, 0x6A));
        wchar_t more[32];
        swprintf_s(more, L"+%d older", (int)(total - (size_t)capacity));
        DrawTextW(dc, more, -1, &fade, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        SelectObject(dc, f2);
    }
    (void)clientW;
}

void Paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);

    HBRUSH bg = CreateSolidBrush(kBg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    // A hairline of brand colour under the header ties the window together.
    RECT rule = {20, 68, 64, 70};
    HBRUSH acc = CreateSolidBrush(kAccent);
    FillRect(dc, &rule, acc);
    DeleteObject(acc);

    EnterCriticalSection(&g_ui);

    SetBkMode(dc, TRANSPARENT);

    // Header
    HFONT old = (HFONT)SelectObject(dc, g_fontTitle);
    SetTextColor(dc, kText);
    RECT head = {20, 16, 300, 44};
    DrawTextW(dc, L"MLESP", -1, &head, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    SelectObject(dc, g_fontSmall);
    SetTextColor(dc, RGB(0x6C, 0x75, 0x84));
    RECT sub = {20, 44, 300, 62};
    DrawTextW(dc, L"Mobile Legends overlay", -1, &sub,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    // Phase reads as a quiet status word, not a heading.
    SelectObject(dc, g_font);
    SetTextColor(dc, g_sh.busy ? RGB(0xF5, 0xA6, 0x23) : kDim);
    RECT headR = {300, 16, rc.right - 20, 44};
    DrawTextW(dc, Widen(g_sh.phase).c_str(), -1, &headR,
              DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, old);

    // License card
    RECT card = {20, 78, rc.right - 20, 126};
    FillRoundRect(dc, card, kPanel, kPanelEdge);
    HFONT fl = (HFONT)SelectObject(dc, g_font);
    SetTextColor(dc, kDim);
    RECT lr = {36, 90, 92, 114};
    DrawTextW(dc, L"License", -1, &lr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, fl);

    bool req = auth::Required();
    bool lic = g_licensed.load();
    const wchar_t* pill = !req ? L"Auth off" : (lic ? L"Licensed" : L"Login");
    DrawButton(dc, g_btnLogin, pill, false, lic);

    // Status card
    RECT panel = {20, 138, rc.right - 20, 310};
    FillRoundRect(dc, panel, kPanel, kPanelEdge);
    for (int i = 0; i < 4; ++i) {
        int y = panel.top + 26 + i * 36;
        // Hairline separators give the rows structure without extra chrome.
        if (i) {
            RECT sep = {panel.left + 16, y - 9, panel.right - 16, y - 8};
            HBRUSH sb = CreateSolidBrush(RGB(0x24, 0x29, 0x32));
            FillRect(dc, &sep, sb);
            DeleteObject(sb);
        }
        DrawDot(dc, panel.left + 28, y + 8, g_sh.rows[i].dot);

        HFONT f = (HFONT)SelectObject(dc, g_font);
        SetTextColor(dc, RGB(0x7C, 0x85, 0x94));
        RECT lrow = {panel.left + 44, y, panel.left + 140, y + 18};
        DrawTextW(dc, kRowLabels[i], -1, &lrow, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

        SetTextColor(dc, kText);
        RECT vrow = {panel.left + 148, y, panel.right - 18, y + 18};
        DrawTextW(dc, Widen(g_sh.rows[i].value).c_str(), -1, &vrow,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        SelectObject(dc, f);
    }

    // Activity
    RECT lg = {20, 322, rc.right - 20, 500};
    DrawLog(dc, lg, rc.right);

    bool busy = g_sh.busy;
    bool ready = g_sh.ready;

    LeaveCriticalSection(&g_ui);

    // Mode picker
    SetBkMode(dc, TRANSPARENT);
    HFONT f0 = (HFONT)SelectObject(dc, g_font);
    SetTextColor(dc, kDim);
    RECT cap = {20, 504, 200, 524};
    DrawTextW(dc, L"Launch mode", -1, &cap, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, g_fontSmall);
    SetTextColor(dc, RGB(0x6C, 0x75, 0x84));
    RECT hint = {200, 504, rc.right - 20, 524};
    DrawTextW(dc, Widen(kModes[g_mode.load()].hint).c_str(), -1, &hint,
              DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, f0);

    int sel = g_mode.load();
    for (int i = 0; i < kModeCount; ++i) {
        RECT r = ModeRect(i);
        bool on = (i == sel);
        FillRoundRect(dc, r, on ? RGB(0x39, 0x1D, 0x1B) : RGB(0x18, 0x1B, 0x21),
                      on ? kAccent : kPanelEdge);
        if (on) DrawDot(dc, r.left + 16, (r.top + r.bottom) / 2, kErr);
        SetBkMode(dc, TRANSPARENT);
        HFONT f = (HFONT)SelectObject(dc, on ? g_fontBold : g_font);
        SetTextColor(dc, on ? kText : RGB(0x8A, 0x93, 0xA3));
        RECT tr = r;
        if (on) tr.left += 26;
        DrawTextW(dc, Widen(kModes[i].label).c_str(), -1, &tr,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, f);
    }

    // Buttons
    DrawButton(dc, g_btnStart, busy ? L"Starting..." : (ready ? L"Restart" : L"Start"),
               g_hoverStart, !busy, busy);
    DrawButton(dc, g_btnStop, L"Stop", g_hoverStop, false);

    // Verbose checkbox
    SetBkMode(dc, TRANSPARENT);
    HFONT f = (HFONT)SelectObject(dc, g_font);
    SetTextColor(dc, RGB(0x7C, 0x85, 0x94));
    int bx = g_btnChk.left, by = g_btnChk.top + 4;
    RECT box = {bx, by, bx + 18, by + 18};
    FillRoundRect(dc, box, g_verbose ? kAccent : RGB(0x18, 0x1B, 0x21),
                  g_verbose ? kAccent : kPanelEdge);
    if (g_verbose) {
        HPEN p = CreatePen(PS_SOLID, 2, RGB(0xFF, 0xFF, 0xFF));
        HGDIOBJ op = SelectObject(dc, p);
        MoveToEx(dc, bx + 4, by + 9, nullptr);
        LineTo(dc, bx + 8, by + 13);
        LineTo(dc, bx + 14, by + 5);
        SelectObject(dc, op);
        DeleteObject(p);
    }
    RECT cl = {bx + 28, by - 4, g_btnChk.right, by + 24};
    DrawTextW(dc, L"Verbose daemon log", -1, &cl, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, f);

    EndPaint(hwnd, &ps);
}

// ---------------------------------------------------------------- window
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            // Only the license box is a real control now; the activity view is
            // painted by hand so no system scrollbar sits in the middle of the
            // dark UI.
            g_key = CreateWindowExW(0, L"EDIT", L"",
                                   WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_PASSWORD,
                                   100, 92, 320, 20, hwnd, nullptr, g_inst, nullptr);
            SendMessageW(g_key, WM_SETFONT, (WPARAM)g_font, TRUE);
            SendMessageW(g_key, EM_SETBKGNDCOLOR, (WPARAM)kPanel, 0);
            SendMessageW(g_key, EM_SETCUEBANNER, (WPARAM)L"Paste license key",
                         (LPARAM)RGB(0x7C, 0x85, 0x94));
            return 0;
        }

        case WM_APP + 1:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_APP + 2:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_APP + 3:
            BeginStart();
            return 0;

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC: {
            HDC cdc = (HDC)wp;
            SetTextColor(cdc, kText);
            SetBkColor(cdc, kBg);
            return (LRESULT)g_bgBrush;
        }

        case WM_PAINT:
            Paint(hwnd);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_MOUSEMOVE: {
            bool chk = false;
            int hit = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), &chk);
            bool hs = (hit == 1), hp = (hit == 2);
            if (hs != g_hoverStart || hp != g_hoverStop) {
                g_hoverStart = hs;
                g_hoverStop = hp;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&t);
            return 0;
        }

        case WM_MOUSELEAVE:
            g_hoverStart = g_hoverStop = false;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_LBUTTONDOWN: {
            bool chk = false;
            int hit = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), &chk);
            if (hit == 4) {
                DoLogin();
            } else if (hit == 1) {
                if (auth::Required() && !g_licensed.load()) {
                    LogLine("Enter your license key and press Login first.");
                    return 0;
                }
                BeginStart();
            } else if (hit == 2) {
                g_cancel.store(true);
                StopEverything();
            } else if (hit >= 10) {
                g_mode.store(hit - 10);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (hit == 3) {
                g_verbose = !g_verbose;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_CLOSE:
            if (g_cancel.load()) g_cancel.store(true);
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            g_cancel.store(true);
            if (g_worker.joinable()) g_worker.detach();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    g_inst = inst;
    g_dir = ExeDir();
    g_adb = g_dir + "\\platform-tools\\adb.exe";

    if (HMODULE user = GetModuleHandleW(L"user32.dll")) {
        if (FARPROC set = GetProcAddress(user, "SetProcessDpiAwarenessContext")) {
            typedef BOOL(WINAPI* Fn)(HANDLE);
            reinterpret_cast<Fn>(set)(reinterpret_cast<HANDLE>(1));
        }
    }
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    InitializeCriticalSection(&g_ui);
// --auth-test [key] : talk to the license server and print exactly what it
    // says. Useful for working out which value belongs in appid without
    // needing the game, the emulator or adb.
// --auth-login <key> : run the real license redemption (the same code path the
    // GUI Login button uses) and print the outcome. Handy for verifying a key
    // without typing it into the launcher.
    if (wcsstr(GetCommandLineW(), L"--auth-login")) {
        int ac = 0;
        LPWSTR* av = CommandLineToArgvW(GetCommandLineW(), &ac);
        std::string key = (av && ac >= 3) ? WideToUtf8(av[2]) : "";
        if (av) LocalFree(av);
        std::string msg;
        auth::Status st = key.empty() ? auth::VerifyCached(&msg)
                                  : auth::Verify(key, &msg);
        printf("status : %s\n", st == auth::Status::Ok          ? "OK"
                                : st == auth::Status::Rejected  ? "REJECTED"
                                : st == auth::Status::NetworkError ? "NETWORK ERROR"
                                                                  : "NOT CONFIGURED");
        printf("message: %s\n", msg.c_str());
        printf("cached : %s\n", auth::HasCachedLicense() ? "yes" : "no");
        return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--auth-test")) {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        std::string key;
        if (argv && argc >= 3) key = WideToUtf8(argv[2]);
        if (argv) LocalFree(argv);
        if (key.empty())
            printf("(no key given - will probe init only)\n\n");
        printf("%s", authtest::Probe(key).c_str());
        return 0;
    }

    g_sh.rows[0] = {"", "not checked", kIdle};
    g_sh.rows[1] = {"", "not checked", kIdle};
    g_sh.rows[2] = {"", "not started", kIdle};
    g_sh.rows[3] = {"", "not started", kIdle};
    g_sh.phase = "Ready";

    LOGFONTW lf = {};
    lf.lfHeight = -15;
    lf.lfWeight = FW_NORMAL;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    g_font = CreateFontIndirectW(&lf);
    lf.lfHeight = -19;
    lf.lfWeight = FW_SEMIBOLD;
    g_fontBold = CreateFontIndirectW(&lf);
    g_bgBrush = CreateSolidBrush(kBg);
    LOGFONTW sf = {};
    sf.lfHeight = -14;
    sf.lfWeight = FW_NORMAL;
    wcscpy_s(sf.lfFaceName, L"Segoe UI");
    g_fontSmall = CreateFontIndirectW(&sf);
    sf.lfHeight = -24;
    sf.lfWeight = FW_SEMIBOLD;
    wcscpy_s(sf.lfFaceName, L"Segoe UI Semibold");
    g_fontTitle = CreateFontIndirectW(&sf);
    sf.lfHeight = -14;
    sf.lfWeight = FW_NORMAL;
    wcscpy_s(sf.lfFaceName, L"Consolas");
    g_fontMono = CreateFontIndirectW(&sf);

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.hInstance = inst;
    wc.lpfnWndProc = WndProc;
    wc.lpszClassName = L"MLESPLauncher";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    if (!RegisterClassExW(&wc)) return 1;

    g_main = CreateWindowExW(0, wc.lpszClassName, L"MLESP Launcher",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                             CW_USEDEFAULT, CW_USEDEFAULT, 560, 672,
                             nullptr, nullptr, inst, nullptr);
    if (!g_main) return 1;

            SendMessageW(g_key, WM_SETFONT, (WPARAM)g_font, TRUE);
    ShowWindow(g_main, SW_SHOW);
    UpdateWindow(g_main);
    LogLine("Ready. Press Start to launch the overlay.");
    WIN32_FIND_DATAA fd;
    char tmp[MAX_PATH] = {0};
    if (GetTempPathA(sizeof tmp, tmp)) {
        std::string pat = std::string(tmp) + "mlesp_status_*.txt";
        HANDLE hf = FindFirstFileA(pat.c_str(), &fd);
        if (hf != INVALID_HANDLE_VALUE) {
            do { DeleteFileA(fd.cFileName); } while (FindNextFileA(hf, &fd));
            FindClose(hf);
        }
    }
    CheckCachedLicense();
    if (wcsstr(GetCommandLineW(), L"--autostart")) PostMessage(g_main, WM_APP + 3, 0, 0);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DeleteObject(g_font);
    DeleteObject(g_fontBold);
    DeleteObject(g_bgBrush);
    DeleteObject(g_fontSmall);
    DeleteObject(g_fontTitle);
    DeleteObject(g_fontMono);
    DeleteCriticalSection(&g_ui);
    WSACleanup();
    return 0;
}
