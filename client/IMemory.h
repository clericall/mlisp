#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace mem {

struct Region {
    uint64_t    base = 0;
    uint64_t    size = 0;
    uint32_t    prot = 0;
    std::string name;
};

struct ReadJob {
    uint64_t addr = 0;
    uint32_t len  = 0;
    void*    out  = nullptr;
    bool     ok   = false;
};

inline bool Valid(uint64_t p) {
    return p >= 0x1000ull && p < 0x8000000000ull && (p & 0x3ull) == 0;
}

class IMemory {
public:
    virtual ~IMemory() = default;

    virtual const char* Backend() const = 0;

    virtual bool     Attach(const char* processName)                        = 0;
    virtual bool     IsAttached() const                                    = 0;
    virtual int32_t  Pid() const                                           = 0;
    virtual uint64_t ModuleBase(const char* moduleName, uint64_t* sizeOut) = 0;
    virtual bool     ReadRaw(uint64_t addr, void* out, size_t len)         = 0;
    virtual bool     Regions(std::vector<Region>& out)                     = 0;

    virtual bool ReadBatch(ReadJob* jobs, size_t count) {
        bool all = true;
        for (size_t i = 0; i < count; ++i) {
            jobs[i].ok = ReadRaw(jobs[i].addr, jobs[i].out, jobs[i].len);
            if (!jobs[i].ok) all = false;
        }
        return all;
    }

    uint64_t ModuleBase(const char* moduleName) { return ModuleBase(moduleName, nullptr); }

    template <typename T>
    T Read(uint64_t addr) {
        T v{};
        if (!ReadRaw(addr, &v, sizeof(T))) return T{};
        return v;
    }

    template <typename T>
    bool ReadInto(uint64_t addr, T& out) {
        return ReadRaw(addr, &out, sizeof(T));
    }

    bool ReadPtr(uint64_t addr, uint64_t& out) {
        uint64_t v = 0;
        if (!ReadRaw(addr, &v, sizeof(v))) return false;
        out = v;
        return true;
    }

    uint64_t Chain(uint64_t base, const std::vector<int64_t>& hops) {
        uint64_t cur = base;
        for (int64_t h : hops) {
            if (!Valid(cur)) return 0;
            uint64_t next = 0;
            if (!ReadPtr(cur + static_cast<uint64_t>(h), next)) return 0;
            cur = next;
        }
        return Valid(cur) ? cur : 0;
    }

    std::string ReadCStr(uint64_t addr, size_t maxLen = 256) {
        if (!Valid(addr)) return {};
        std::string s;
        char buf[64];
        while (s.size() < maxLen) {
            size_t want = sizeof(buf);
            if (!ReadRaw(addr + s.size(), buf, want)) return s;
            for (size_t i = 0; i < want; ++i) {
                if (buf[i] == '\0') return s;
                s.push_back(buf[i]);
                if (s.size() >= maxLen) return s;
            }
        }
        return s;
    }
};

}  // namespace mem
