// One-shot diagnostic: talks to the license server and prints exactly what it
// said. Exists because the KeyAuth dashboard's "Application ID" can be hard to
// locate, and guessing which value belongs in appid is faster to settle with a
// live response than by reasoning about the UI.
#ifndef MLESP_AUTHTEST_H
#define MLESP_AUTHTEST_H

#include <string>

namespace authtest {

// Runs init (+ license when a key is given) and returns a readable transcript
// including the raw server payloads. Never throws; failures come back as text.
std::string Probe(const std::string& key);

// Echoes the values the launcher is actually going to use.
std::string ShowConfig();

}  // namespace authtest

#endif  // MLESP_AUTHTEST_H