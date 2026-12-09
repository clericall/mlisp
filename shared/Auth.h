// License verification for the MLESP launcher.
//
// Talks to a KeyAuth-compatible endpoint (https://keyauth.win/api/1.2/ by
// default) over HTTPS. Only the public app id is used - the KeyAuth *secret*
// must never be compiled into a client, because anyone can extract it from the
// binary and mint licenses.
//
// The license key is cached locally encrypted with DPAPI, bound to the
// machine's HWID, so a normal launch does not need the key typed again.
#ifndef MLESP_AUTH_H
#define MLESP_AUTH_H

#include <string>

namespace auth {

// Result of a verification attempt.
enum class Status {
    Ok,
    NotConfigured,   // no app id in the ini file - auth is simply off
    NetworkError,    // could not reach the server
    Rejected,        // server said no (bad key, HWID mismatch, expired...)
};

// Verifies a license key and, if the endpoint is configured, caches it.
Status Verify(const std::string& key, std::string* message);

// Re-checks the cached license (no key needed - it is stored encrypted).
Status VerifyCached(std::string* message);

// True when a valid cached license exists and auth is switched on.
bool HasCachedLicense();

// Wipes the cached license from disk.
void Forget();

// Whether the launcher should enforce licensing at all (ini: require_auth).
bool Required();

// Whether an endpoint/app id has been configured.
bool Configured();

// Human-readable machine id, useful when a user is told to reset their HWID.
std::string Hwid();


// Diagnostic helpers used by the launcher's --auth-test switch. They reuse
// the exact same transport as Verify(), so what the probe prints is what the
// client would really do.
std::string DescribeConfig();
std::string ProbeTranscript(const std::string& key);
}  // namespace auth

#endif  // MLESP_AUTH_H
