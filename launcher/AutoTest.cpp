#include "AutoTest.h"

#include <string>

#include "Auth.h"

namespace authtest {
namespace {

std::string Trim2(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

}  // namespace

// auth::Probe* are declared in Auth.h; the raw transport is reused through a
// small friend-free shim so the diagnostic cannot drift from the real client.
std::string Probe(const std::string& key) {
    return auth::ProbeTranscript(key);
}

std::string ShowConfig() {
    return auth::DescribeConfig();
}

}  // namespace authtest