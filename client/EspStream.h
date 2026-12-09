#pragma once

#include "DaemonMemory.h"
#include "Protocol.h"

#include <cstdint>
#include <vector>

namespace esp {

struct Entity {
    uint32_t tag = 0;
    uint32_t index = 0;
    uint64_t showEntity = 0;
    float    x = 0, y = 0, z = 0;
    uint32_t camp = 0;
    uint32_t hp = 0;
    uint32_t hpMax = 0;
    uint32_t flags = 0;     // bit0 = local player
    uint32_t actorId = 0;
    float    ndc_x = 0, ndc_y = 0;   // projected NDC (y up)
    uint32_t onscreen = 0;           // 1 = in front & on screen
    float    depth = 0;              // view depth (for perspective sizing)
    uint32_t heroId = 0;             // m_ID (hero/config id)
};

class EspStream {
public:
    explicit EspStream(mem::DaemonMemory& mem) : m_mem(mem) {}

    // Fetch one frame. Returns false on transport failure (fatal).
    // A successful fetch with 0 entities = no match running.
    bool Poll(std::vector<Entity>& out);

    bool Discovering() const { return m_discovering; }

private:
    mem::DaemonMemory& m_mem;
    std::vector<uint8_t> m_buf;
    bool m_discovering = false;
};

}  // namespace esp
