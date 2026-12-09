#pragma once

#include "IMemory.h"
#include "Proc.h"

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <map>
#include <mutex>

namespace mem {

class AdbShellMemory : public IMemory {
public:
    explicit AdbShellMemory(const std::string& adbPath = "adb");
    ~AdbShellMemory() override;

    const char* Backend() const override { return "adb-shell"; }

    bool     Attach(const char* processName) override;
    bool     IsAttached() const override { return m_pid != 0; }
    int32_t  Pid() const override { return m_pid; }
    uint64_t ModuleBase(const char* moduleName, uint64_t* sizeOut = nullptr) override;
    bool     ReadRaw(uint64_t addr, void* out, size_t len) override;
    bool     Regions(std::vector<Region>& out) override;

    void     SetAdbPath(const std::string& path) { m_adb = path; }
    void     InvalidateCache();

private:
    std::string   m_adb;
    int32_t       m_pid = 0;
    std::string   m_procName;
    std::string   m_mapsCache;
    std::mutex    m_mapsMu;

    struct Block {
        uint64_t    base = 0;
        std::vector<uint8_t> data;
    };
    std::map<uint64_t, Block> m_blockCache;
    static constexpr uint64_t BLOCK_SIZE = 4096;
    static constexpr size_t    MAX_CACHE_BLOCKS = 256;

    bool     readPages(uint64_t addr, size_t len, std::vector<uint8_t>& out);
    bool     readPage(uint64_t pageAddr, std::vector<uint8_t>& out);
    bool     parseMaps(std::vector<Region>& regions);
    uint64_t extractAddress(const std::string& line, int field);
    bool     runAdb(const std::vector<std::string>& args, std::string& out, uint32_t timeoutMs = 30000);
    static std::vector<std::string> splitAdbArgs(const std::string& cmd);
};

}  // namespace mem
