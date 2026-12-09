#include "LaunchGate.h"

#include <windows.h>

#include <bcrypt.h>
#include <string>
#include <vector>
#include <cstdio>

#pragma comment(lib, "bcrypt.lib")

namespace gate {
namespace {

constexpr DWORD kVersion = 1;
constexpr DWORD kMaxMsg = 512;

// Handshake message: magic, version, token length, token bytes.
struct Hello {
    DWORD magic;
    DWORD version;
    DWORD tokenLen;
};

constexpr DWORD kMagic = 0x4C41554Du;  // 'MUAL'

std::string RandomHex(size_t bytes) {
    std::vector<unsigned char> raw(bytes);
    BCryptGenRandom(nullptr, raw.data(), (ULONG)raw.size(), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    char hex[65] = {0};
    for (size_t i = 0; i < raw.size() && i < 32; ++i)
        snprintf(hex + i * 2, 3, "%02x", raw[i]);
    return hex;
}


std::string EnvValue(const char* name) {
    char buf[256] = {0};
    DWORD n = GetEnvironmentVariableA(name, buf, sizeof buf);
    if (n == 0 || n >= sizeof buf) return "";
    return buf;
}

}  // namespace

// Kept at gate scope so the linker can resolve it across the LTCG unit.
HANDLE g_clientPipe = INVALID_HANDLE_VALUE;

// ---------------------------------------------------------------- launcher
Server::~Server() {
    Stop();
    if (pipeHandle_ != INVALID_HANDLE_VALUE) CloseHandle(pipeHandle_);
    if (stopEvent_) CloseHandle(stopEvent_);
}

bool Server::Create() {
    // Restarting: drop the previous pipe first, or Serve() would keep
    // holding a handle we are about to leak.
    if (pipeHandle_ != INVALID_HANDLE_VALUE) {
        Stop();
        CloseHandle(pipeHandle_);
        pipeHandle_ = INVALID_HANDLE_VALUE;
        connected_ = false;
    }
    if (!stopEvent_) stopEvent_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (!stopEvent_) return false;

    // Random name so the pipe cannot be guessed or pre-created by name squatting.
    token_ = RandomHex(32);
    pipe_  = "\\\\.\\pipe\\MLESP-" + RandomHex(12);

    DWORD mode = PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE;
    pipeHandle_ = CreateNamedPipeA(pipe_.c_str(), mode,
                                   PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                                   PIPE_UNLIMITED_INSTANCES, kMaxMsg, kMaxMsg,
                                   5000, nullptr);
    return pipeHandle_ != INVALID_HANDLE_VALUE;
}

void Server::Serve() {
    if (pipeHandle_ == INVALID_HANDLE_VALUE) return;

    for (;;) {
        if (WaitForSingleObject(stopEvent_, 0) == WAIT_OBJECT_0) return;
        if (!ConnectNamedPipe(pipeHandle_, nullptr) &&
            GetLastError() != ERROR_PIPE_CONNECTED) {
            return;
        }

        Hello h = {};
        DWORD got = 0;
        bool ok = ReadFile(pipeHandle_, &h, sizeof h, &got, nullptr) && got == sizeof h &&
                  h.magic == kMagic && h.version == kVersion &&
                  h.tokenLen > 0 && h.tokenLen <= kMaxMsg;
        if (ok) {
            std::string got_token(h.tokenLen, '\0');
            ok = ReadFile(pipeHandle_, &got_token[0], h.tokenLen, &got, nullptr) &&
                 got == h.tokenLen;
            if (ok && got_token != token_) ok = false;   // wrong launcher
        }
        if (!ok) {
            DisconnectNamedPipe(pipeHandle_);
            continue;      // let a real client retry
        }

        connected_ = true;
        DWORD ack = kMagic;
        WriteFile(pipeHandle_, &ack, sizeof ack, &got, nullptr);

        // Hold the connection open. If the client dies or the launcher stops,
        // the blocking read returns and we go back to accepting.
        for (;;) {
            char scratch[64];
            if (!ReadFile(pipeHandle_, scratch, sizeof scratch, &got, nullptr)) break;
            if (WaitForSingleObject(stopEvent_, 0) == WAIT_OBJECT_0) return;
        }
        connected_ = false;
        DisconnectNamedPipe(pipeHandle_);
        if (WaitForSingleObject(stopEvent_, 0) == WAIT_OBJECT_0) return;
    }
}

void Server::Stop() {
    if (stopEvent_) SetEvent(stopEvent_);
    if (pipeHandle_ != INVALID_HANDLE_VALUE) {
        CancelIoEx(pipeHandle_, nullptr);
        FlushFileBuffers(pipeHandle_);
        DisconnectNamedPipe(pipeHandle_);
    }
}

void ExportEnv(const std::string& pipeName, const std::string& token) {
    SetEnvironmentVariableA(kEnvPipe, pipeName.c_str());
    SetEnvironmentVariableA(kEnvToken, token.c_str());
}

// ------------------------------------------------------------------ client
Handshake ClientHandshake() {
    std::string pipe = EnvValue(kEnvPipe);
    std::string token = EnvValue(kEnvToken);
    if (pipe.empty() || token.empty()) return Handshake::NoEnv;

    // The variable is cleared immediately so child processes (and anything that
    // dumps our environment) cannot reuse the handshake.
    SetEnvironmentVariableA(kEnvPipe, nullptr);
    SetEnvironmentVariableA(kEnvToken, nullptr);

    HANDLE h = CreateFileA(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return Handshake::NoPipe;

    Hello hmsg = {};
    hmsg.magic = kMagic;
    hmsg.version = kVersion;
    hmsg.tokenLen = (DWORD)token.size();
    DWORD got = 0;
    bool ok = WriteFile(h, &hmsg, sizeof hmsg, &got, nullptr) && got == sizeof hmsg &&
              WriteFile(h, token.data(), (DWORD)token.size(), &got, nullptr) &&
              got == token.size();

    Handshake result = Handshake::IoError;
    if (ok) {
        DWORD ack = 0;
        if (ReadFile(h, &ack, sizeof ack, &got, nullptr) && got == sizeof ack &&
            ack == kMagic) {
            result = Handshake::Ok;
        } else {
            result = Handshake::BadToken;
        }
    }
    // Keep the handle open: ClientWatch() needs it.
    SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
    extern HANDLE g_clientPipe;
    g_clientPipe = h;
    return result;
}

void ClientWatch() {
    HANDLE h = g_clientPipe;
    if (h == INVALID_HANDLE_VALUE) return;
    char scratch[64];
    DWORD got = 0;
    for (;;) {
        // Blocking read: returns 0/false when the launcher closes its side.
        if (!ReadFile(h, scratch, sizeof scratch, &got, nullptr)) break;
        if (got == 0) break;
    }
    // Launcher is gone - end the client rather than run unsupervised.
    ExitProcess(0);
}

}  // namespace gate
