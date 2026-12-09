#pragma once

#include <cstdint>
#include <string>

namespace proc {

bool RunCapture(const std::string& cmdline,
                std::string&       out,
                uint32_t           timeoutMs = 20000,
                int*               exitCode  = nullptr);

std::string Quote(const std::string& s);

}  // namespace proc
