#include "AdbShellMemory.h"
#include "Protocol.h"

#include <windows.h>
#include <wincrypt.h>

#include <inttypes.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>

#pragma comment(lib, "crypt32.lib")

namespace mem {

AdbShellMemory::AdbShellMemory(const std::string& adbPath) : m_adb(adbPath) {}

AdbShellMemory::~AdbShellMemory() { InvalidateCache(); }

bool AdbShellMemory::runAdb(const std::vector<std::string>& args, std::string& out, uint32_t timeoutMs) {
    std::string cmdline = m_adb;
    for (const auto& a : args) {
        cmdline += " ";
        cmdline += proc::Quote(a);
    }
    return proc::RunCapture(cmdline, out, timeoutMs);
}

bool AdbShellMemory::readPage(uint64_t pageAddr, std::vector<uint8_t>& out) {
    out.clear();
    std::string cmd = "su -c \"dd if=/proc/" + std::to_string(m_pid) + "/mem bs=4096 skip=" +
                      std::to_string(pageAddr / BLOCK_SIZE) + " count=1 2>/dev/null | base64 -w 0\"";
    std::string result;
    if (!runAdb({"exec-out", cmd}, result, 30000)) return false;
    if (result.empty()) return false;

    DWORD decodedLen = 0;
    if (!CryptStringToBinaryA(result.c_str(), 0, CRYPT_STRING_BASE64,
                               nullptr, &decodedLen, nullptr, nullptr)) return false;
    if (decodedLen != BLOCK_SIZE) return false;

    out.resize(decodedLen);
    if (!CryptStringToBinaryA(result.c_str(), 0, CRYPT_STRING_BASE64,
                               out.data(), &decodedLen, nullptr, nullptr)) return false;
    return true;
}

bool AdbShellMemory::readPages(uint64_t addr, size_t len, std::vector<uint8_t>& out) {
    out.clear();
    if (len == 0) return true;
    if (!Valid(addr) || !Valid(addr + len - 1)) return false;

    const uint64_t startPage = addr & ~(BLOCK_SIZE - 1);
    const uint64_t endPage   = (addr + len - 1) & ~(BLOCK_SIZE - 1);
    const int      numPages  = (int)(endPage - startPage) / (int)BLOCK_SIZE + 1;

    out.resize(len);
    uint8_t* p = out.data();

    for (int i = 0; i < numPages; ++i) {
        uint64_t pageAddr = startPage + (uint64_t)i * BLOCK_SIZE;
        uint64_t destOff  = pageAddr - addr;
        size_t   copyLen  = BLOCK_SIZE;
        if (i == numPages - 1) {
            copyLen = (size_t)(addr + len - pageAddr);
        }

        auto it = m_blockCache.find(pageAddr);
        if (it != m_blockCache.end()) {
            memcpy(p + destOff, it->second.data.data(), copyLen);
            continue;
        }

        std::vector<uint8_t> page;
        if (!readPage(pageAddr, page)) return false;

        memcpy(p + destOff, page.data(), copyLen);

        if (m_blockCache.size() >= MAX_CACHE_BLOCKS) m_blockCache.clear();
        Block b;
        b.base = pageAddr;
        b.data = std::move(page);
        m_blockCache[pageAddr] = std::move(b);
    }
    return true;
}

bool AdbShellMemory::ReadRaw(uint64_t addr, void* out, size_t len) {
    if (!m_pid || !Valid(addr)) return false;
    if (addr + len < addr) return false;

    std::vector<uint8_t> buf;
    if (!readPages(addr, len, buf)) return false;
    memcpy(out, buf.data(), len);
    return true;
}

uint64_t AdbShellMemory::ModuleBase(const char* moduleName, uint64_t* sizeOut) {
    if (!m_pid) return 0;
    std::lock_guard<std::mutex> lock(m_mapsMu);
    std::vector<Region> regions;
    if (!parseMaps(regions)) return 0;

    uint64_t base = 0, end = 0;
    for (const auto& r : regions) {
        if (r.name.find(moduleName) == std::string::npos) continue;
        if (base == 0) { base = r.base; end = r.base + r.size; }
        else if (r.base + r.size > end) end = r.base + r.size;
    }
    if (sizeOut) *sizeOut = end - base;
    return base;
}

bool AdbShellMemory::parseMaps(std::vector<Region>& regions) {
    std::string maps;
    std::string cmd = "su -c \"cat /proc/" + std::to_string(m_pid) + "/maps\"";
    if (!runAdb({"exec-out", cmd}, maps, 30000)) return false;
    if (maps.empty()) return false;

    m_mapsCache = maps;
    regions.clear();

    std::istringstream iss(maps);
    std::string        line;
    while (std::getline(iss, line)) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf_s(line.c_str(), "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms, static_cast<unsigned>(_countof(perms))) != 3) continue;
        if (perms[0] != 'r') continue;

        Region r;
        r.base = s;
        r.size = e - s;
        r.prot = (perms[0] == 'r' ? MLRD_PROT_R : 0) |
                 (perms[1] == 'w' ? MLRD_PROT_W : 0) |
                 (perms[2] == 'x' ? MLRD_PROT_X : 0);
        r.name = line;
        regions.push_back(r);
    }
    return !regions.empty();
}

bool AdbShellMemory::Regions(std::vector<Region>& out) {
    if (!m_pid) return false;
    std::lock_guard<std::mutex> lock(m_mapsMu);
    return parseMaps(out);
}

void AdbShellMemory::InvalidateCache() {
    std::lock_guard<std::mutex> lock(m_mapsMu);
    m_blockCache.clear();
    m_mapsCache.clear();
}

bool AdbShellMemory::Attach(const char* processName) {
    m_procName = processName;
    InvalidateCache();

    std::string pidStr;
    std::string cmd = "su -c \"pidof " + std::string(processName) + "\"";
    if (!runAdb({"exec-out", cmd}, pidStr, 10000)) {
        std::string psOut;
        std::string psCmd = "su -c \"ps | grep " + std::string(processName) + "\"";
        if (!runAdb({"exec-out", psCmd}, psOut, 10000)) return false;
        m_pid = (int)strtoul(psOut.c_str(), nullptr, 10);
    } else {
        m_pid = (int)strtoul(pidStr.c_str(), nullptr, 10);
    }
    if (m_pid <= 0) return false;

    std::string maps;
    std::string mapsCmd = "su -c \"cat /proc/" + std::to_string(m_pid) + "/maps\"";
    if (!runAdb({"exec-out", mapsCmd}, maps, 10000)) return false;
    m_mapsCache = maps;
    return true;
}

}  // namespace mem
