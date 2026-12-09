#include "Proc.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <vector>

namespace proc {

std::string Quote(const std::string& s) {
    std::string r = "\"";
    for (char c : s) {
        if (c == '"') r += '\\';
        r += c;
    }
    r += '"';
    return r;
}

bool RunCapture(const std::string& cmdline, std::string& out, uint32_t timeoutMs, int* exitCode) {
    out.clear();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 1 << 20)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb         = sizeof(si);
    si.dwFlags    = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError  = wr;
    si.hStdInput  = nullptr;

    PROCESS_INFORMATION pi{};

    std::vector<char> cmd(cmdline.begin(), cmdline.end());
    cmd.push_back('\0');

    BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);

    if (!ok) {
        CloseHandle(rd);
        return false;
    }

    const DWORD deadline = GetTickCount() + timeoutMs;
    char        buf[16384];

    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr)) break;

        if (avail == 0) {
            if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
                if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) break;
            } else {
                if (GetTickCount() > deadline) {
                    TerminateProcess(pi.hProcess, 1);
                    break;
                }
                Sleep(1);
                continue;
            }
        }

        DWORD got = 0;
        if (!ReadFile(rd, buf, sizeof(buf), &got, nullptr) || got == 0) break;
        out.append(buf, got);
    }

    WaitForSingleObject(pi.hProcess, 2000);

    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    if (exitCode) *exitCode = static_cast<int>(code);

    CloseHandle(rd);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

}  // namespace proc
