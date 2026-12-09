// Proves the overlay client was started by the launcher.
//
// The launcher creates a named pipe with a random name, passes the name plus a
// random token to the client through its environment block, then holds the
// connection open for the client's lifetime. The client must complete the
// handshake before it does anything else, and it watches the pipe afterwards:
// if the launcher goes away (or someone just runs MLESP.exe directly, where
// there is no pipe and no token) the client shuts down.
//
// This is a cost raiser, not a wall. Anyone determined can patch the check out
// of the binary. What actually protects the tool is the server-side license
// verification in Auth.cpp, which cannot be patched away - the server still
// has to say yes.
#ifndef MLESP_LAUNCHGATE_H
#define MLESP_LAUNCHGATE_H

#include <windows.h>

#include <string>

namespace gate {

constexpr const char* kEnvPipe  = "MLESP_LAUNCH_PIPE";
constexpr const char* kEnvToken = "MLESP_LAUNCH_TOKEN";

// ---------------------------------------------------------------- launcher
class Server {
public:
    ~Server();

    // Creates the pipe and a random token. Returns false if that failed.
    bool Create();

    // Name/token to hand to the child through its environment block.
    const std::string& pipeName() const { return pipe_; }
    const std::string& token() const { return token_; }

    // Accepts the client's handshake, validates the token, and blocks until
    // the client disconnects or Stop() is called. Run this on a helper thread.
    void Serve();

    // Unblocks Serve() (called when the launcher is closing).
    void Stop();

    bool clientConnected() const { return connected_; }

private:
    std::string pipe_;
    std::string token_;
    HANDLE      pipeHandle_ = INVALID_HANDLE_VALUE;
    HANDLE      stopEvent_ = nullptr;
    volatile bool connected_ = false;
};

// ------------------------------------------------------------------ client
enum class Handshake {
    Ok,
    NoEnv,        // started without the launcher's environment
    NoPipe,       // pipe disappeared
    BadToken,     // token mismatch
    IoError
};

// Performs the handshake. Returns Ok only when a live launcher vouched for us.
Handshake ClientHandshake();

// Blocks until the launcher closes the connection, so a killed launcher takes
// the client with it. Call this on a dedicated thread.
void ClientWatch();

// Seeds the pipe/token environment variables in this process so CreateProcess
// passes them to the child. Call before starting the client.
void ExportEnv(const std::string& pipeName, const std::string& token);

}  // namespace gate

#endif  // MLESP_LAUNCHGATE_H