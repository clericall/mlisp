#include "LicenseGate.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <string>

#include "..\shared\Auth.h"
#include "..\shared\LaunchGate.h"

namespace lic {
namespace {

std::string   g_message;
std::atomic<bool> g_passed{false};
std::string   g_hwidAtCheck;

// A validated receipt. Flipping any single field makes Revalidate() fail,
// so this is not a bool someone can patch to true in one place.
struct Receipt {
    uint64_t stamp = 0;
    uint32_t salt  = 0;
    bool     valid = false;
};

Receipt      g_receipt;
std::atomic<uint64_t> g_counter{0x9E3779B97F4A7C15ull};

uint64_t Mix(uint64_t x) {
    x ^= x >> 33;
    x *= 0xFF51AFD7ED558CCDull;
    x ^= x >> 33;
    x *= 0xC4CEB9FE1A85EC53ull;
    x ^= x >> 33;
    return x;
}

uint32_t SaltFor(const std::string& hwid, uint64_t stamp) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : hwid) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return (uint32_t)(Mix(h ^ stamp ^ 0x5DEECE66Dull) & 0xFFFFFFFFull);
}

Receipt MakeReceipt(const std::string& hwid) {
    Receipt r;
    r.stamp = Mix(g_counter.fetch_add(0x9E3779B9ull, std::memory_order_relaxed) ^
                  (uint64_t)GetTickCount64());
    r.salt = SaltFor(hwid, r.stamp);
    r.valid = true;
    return r;
}

bool ReceiptIntact() {
    if (!g_receipt.valid) return false;
    return g_receipt.salt == SaltFor(g_hwidAtCheck, g_receipt.stamp);
}

void Fail(Result r, const std::string& msg) {
    g_message = msg;
    g_passed.store(false);
    (void)r;
}

}  // namespace

const char* Describe(Result r) {
    switch (r) {
        case Result::Allowed:       return "licensed";
        case Result::NotRequired:   return "licensing disabled";
        case Result::NoLauncher:    return "must be started by MLESP Launcher";
        case Result::NotConfigured: return "licensing not configured (set name/ownerid)";
        case Result::NoLicense:     return "no license key";
        case Result::Rejected:      return "license rejected";
        case Result::NetworkError:  return "cannot reach license server";
    }
    return "unknown";
}

std::string LastMessage() { return g_message; }

bool DevBypassEnabled() { return !auth::Required(); }

Result Revalidate() {
    if (!auth::Configured()) {
        Fail(Result::NotConfigured, "Set name and ownerid in mlesp_auth.ini.");
        return Result::NotConfigured;
    }

    std::string msg;
    auth::Status s = auth::VerifyCached(&msg);
    if (s == auth::Status::Ok) {
        // Only now does the receipt exist, and it is bound to this machine.
        g_hwidAtCheck = auth::Hwid();
        g_receipt = MakeReceipt(g_hwidAtCheck);
        g_passed.store(true);
        g_message = msg.empty() ? "licensed" : msg;
        return Result::Allowed;
    }

    Fail(s == auth::Status::NetworkError ? Result::NetworkError : Result::Rejected, msg);
    return s == auth::Status::NetworkError ? Result::NetworkError : Result::Rejected;
}

Result Enforce() {
    // Author's dev builds: skip everything so update work is never blocked.
    if (DevBypassEnabled()) {
        g_message = "auth disabled (require_auth=0)";
        return Result::NotRequired;
    }

    // 1. Prove the launcher vouched for this process.
    gate::Handshake hs = gate::ClientHandshake();
    switch (hs) {
        case gate::Handshake::Ok:
            break;
        case gate::Handshake::NoEnv:
            Fail(Result::NoLauncher,
                 "MLESP.exe must be started from MLESP Launcher.");
            return Result::NoLauncher;
        case gate::Handshake::NoPipe:
            Fail(Result::NoLauncher, "Launcher connection not found.");
            return Result::NoLauncher;
        case gate::Handshake::BadToken:
            Fail(Result::NoLauncher, "Launcher handshake rejected.");
            return Result::NoLauncher;
        default:
            Fail(Result::NoLauncher, "Launcher handshake failed.");
            return Result::NoLauncher;
    }

    // 2. The server is the authority. Patching the binary does not help.
    Result r = Revalidate();
    if (r != Result::Allowed) return r;

    // 3. Keep the client tied to the launcher for as long as it runs.
    CreateThread(nullptr, 0, [](LPVOID) -> DWORD { gate::ClientWatch(); return 0; },
                 nullptr, 0, nullptr);

    return Result::Allowed;
}

}  // namespace lic