#pragma once

#include "IMemory.h"

#include <cstdint>
#include <string>
#include <vector>

namespace mem {

// Offsets recovered from the live field tables (stable per game version;
// re-verify after a game update - see ESP_RECIPE.md).
//
// BattleManager field table layout (stride 0x20):
//   { u32 fieldOffset, u32 token, char* name, type* }
// ShowEntity field table layout (stride 0x20):
//   { char* name, type*, klass*, u32 fieldOffset, u32 token }
struct GameOffsets {
    uint32_t bmShowPlayers = 0x70;   // BattleManager.m_ShowPlayers
    uint32_t bmShowMonsters = 0x78;  // BattleManager.m_ShowMonsters
    uint32_t entityLogicFighter = 0x3C8; // ShowEntity._logicFighter
};

struct EntitySnapshot {
    uint64_t showEntity = 0;
    uint64_t logicFighter = 0;
    float    pos[3] = {0, 0, 0};
    bool     valid = false;
};

class Discovery {
public:
    explicit Discovery(IMemory& m) : m_mem(m) {}

    // Scan anonymous writable regions for a byte pattern.
    std::vector<uint64_t> FindBytes(const std::vector<Region>& regions,
                                    const void* pat, size_t patlen);

    // Scan for an 8-byte little-endian pointer value.
    std::vector<uint64_t> FindPointer(const std::vector<Region>& regions,
                                      uint64_t value);

    // Full BattleManager discovery chain:
    //  1. find "BattleManager\0" string
    //  2. find field-table entry pointing at it -> klass pointer
    //  3. scan GC regions for instances (first qword == klass)
    //  4. validate candidates via m_ShowPlayers List shape
    // Returns instance address (0 on failure). klassOut receives the klass.
    uint64_t FindBattleManager(const std::vector<Region>& regions,
                               const GameOffsets& off,
                               uint64_t* klassOut = nullptr,
                               uint32_t* listCountOut = nullptr,
                               uint64_t* listOut = nullptr);

    // Walk m_ShowPlayers and read one entity snapshot.
    bool ReadEntities(uint64_t bmInstance, const GameOffsets& off,
                      std::vector<EntitySnapshot>& out);

    // Read a NUL-terminated string from memory.
    std::string ReadCString(uint64_t addr, size_t maxLen = 64);

private:
    bool ReadChunk(uint64_t addr, size_t len, std::vector<uint8_t>& out);

    IMemory& m_mem;
};

}  // namespace mem
