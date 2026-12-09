// Server-authoritative license enforcement for the overlay client.
//
// The point of this gate is that it cannot be satisfied by editing the binary.
// Even if someone patches out every branch in here, the KeyAuth server still
// has to say the key is valid, so the client stops working the moment the
// patched build talks to the server.
//
// The result is deliberately not a plain bool: callers get a token that has to
// re-validate, and the same check is run from more than one place, so flipping
// a single byte in the binary does not get you a running overlay.
#ifndef MLESP_LICENSEGATE_H
#define MLESP_LICENSEGATE_H

#include <string>

namespace lic {

enum class Result {
    Allowed,        // license valid
    NotRequired,    // auth disabled (author's dev builds)
    NoLauncher,     // not started by the launcher
    NotConfigured,  // no appid configured
    NoLicense,      // no key cached and none supplied
    Rejected,       // server said no
    NetworkError    // could not reach the server
};

// Human readable form of Result, plus the server's message when there is one.
const char* Describe(Result r);
std::string LastMessage();

// Full check: launcher handshake + live server verification.
// Call once very early in main().
Result Enforce();

// Re-runs the server verification only (no handshake). Call again after the
// daemon connection is established, so bypassing the first call is not enough.
Result Revalidate();

// Author-only escape hatch for debugging update breakage. Compiled in, but
// only honoured when the ini sets require_auth=0, so customers who flip that
// value still hit the server.
bool DevBypassEnabled();

}  // namespace lic

#endif  // MLESP_LICENSEGATE_H