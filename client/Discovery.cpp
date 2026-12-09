#include "Discovery.h"
#include "Protocol.h"

#include <cstdio>
#include <cstring>

namespace mem {

// Only regions that are anonymous (no path), writable and >= 4MB are scanned:
// GC heap chunks plus the il2cpp runtime/string-pool allocations live there.
// This skips liblogic text/data and small thread stacks.
static bool ScannableRegion(const Region& r) {
    if (r.prot & MLRD_PROT_W) { /* keep */ } else return false;
    if (r.name.find('/') != std::string::npos) return false;
    if (r.name.find(".so") != std::string::npos) return false;
    return r.size >= (4u << 20);
}

bool Discovery::ReadChunk(uint64_t addr, size_t len, std::vector<uint8_t>& out) {
    out.resize(len);
    return m_mem.ReadRaw(addr, out.data(), len);
}

std::string Discovery::ReadCString(uint64_t addr, size_t maxLen) {
    std::string s;
    char buf[64];
    while (s.size() < maxLen) {
        if (!m_mem.ReadRaw(addr + s.size(), buf, sizeof buf)) return s;
        for (char c : buf) {
            if (c == '\0') return s;
            s.push_back(c);
            if (s.size() >= maxLen) return s;
        }
    }
    return s;
}

std::vector<uint64_t> Discovery::FindBytes(const std::vector<Region>& regions,
                                           const void* pat, size_t patlen) {
    std::vector<uint64_t> hits;
    const uint8_t* p = (const uint8_t*)pat;

    for (const Region& r : regions) {
        if (!ScannableRegion(r)) continue;
        const uint64_t chunk = 1u << 20;  // 1MB
        std::vector<uint8_t> buf;
        for (uint64_t off = r.base; off < r.base + r.size; off += chunk) {
            uint64_t remain = r.base + r.size - off;
            size_t  want = (size_t)(remain < chunk ? remain : chunk);
            // overlap so patterns straddling chunk edges are still found
            size_t rd = want + patlen - 1;
            if (!ReadChunk(off, rd, buf)) {
                // fault inside chunk: halve and retry a few times, then skip
                size_t half = want / 2;
                if (ReadChunk(off, half, buf)) {
                    for (size_t i = 0; i + patlen <= buf.size(); ++i)
                        if (!memcmp(buf.data() + i, p, patlen)) hits.push_back(off + i);
                }
                continue;
            }
            for (size_t i = 0; i + patlen <= want; ++i)
                if (!memcmp(buf.data() + i, p, patlen)) hits.push_back(off + i);
        }
        if (hits.size() > 4096) break;  // something is wrong; bail
    }
    return hits;
}

std::vector<uint64_t> Discovery::FindPointer(const std::vector<Region>& regions,
                                             uint64_t value) {
    uint8_t pat[8];
    memcpy(pat, &value, 8);
    return FindBytes(regions, pat, 8);
}

uint64_t Discovery::FindBattleManager(const std::vector<Region>& regions,
                                       const GameOffsets& off,
                                       uint64_t* klassOut,
                                       uint32_t* listCountOut,
                                       uint64_t* listOut) {
    // --- Step 1: the class-name string ---------------------------------
    const char* kName = "BattleManager";
    std::vector<uint64_t> strHits = FindBytes(regions, kName, strlen(kName));
    // the class name is its own string, not a substring hit: require that the
    // next byte is NUL
    std::vector<uint64_t> nameAddrs;
    for (uint64_t h : strHits) {
        uint8_t nb = 0;
        if (m_mem.ReadRaw(h + strlen(kName), &nb, 1) && nb == 0)
            nameAddrs.push_back(h);
    }
    printf("[DISC] 'BattleManager' strings: %zu candidate(s)\n", nameAddrs.size());
    if (nameAddrs.empty()) return 0;

    // --- Step 2: field-table entry -> klass -----------------------------
    // Entry layout: { u32 offset, u32 token, char* name, type* } with the
    // m_ShowPlayers row inside; the BattleManager klass pointer sits in the
    // il2cpp class that OWNS the table. Instead of parsing the table, find
    // the Il2CppClass directly: a class struct has { ..., name*, namespace* }
    // at +0x10/+0x18 and we can recognise it by name + empty namespace.
    uint64_t klass = 0;
    for (uint64_t a : nameAddrs) {
        for (uint64_t hit : FindPointer(regions, a)) {
            // hit points at a struct whose +0x00 is name; check +0x10 within
            // Il2CppClass: this is a ->class layout where name at +0x10.
            uint64_t maybeKlass = hit - 0x10;
            uint64_t namePtr = 0, nsPtr = 0;
            if (!m_mem.ReadPtr(maybeKlass + 0x10, namePtr)) continue;
            if (!m_mem.ReadPtr(maybeKlass + 0x18, nsPtr)) continue;
            if (namePtr != a) continue;
            // namespace must be empty string (global namespace)
            char ns[2] = {1, 0};
            if (nsPtr) {
                if (!m_mem.ReadRaw(nsPtr, ns, 1)) continue;
            }
            if (ns[0] != '\0') continue;
            // cross-check: the class should reference the m_ShowPlayers name
            // string somewhere (field table rows for this class point to both)
            klass = maybeKlass;
            break;
        }
        if (klass) break;
    }
    if (!klass) {
        puts("[DISC] could not resolve BattleManager klass");
        return 0;
    }
    printf("[DISC] BattleManager klass = 0x%llx\n", (unsigned long long)klass);
    if (klassOut) *klassOut = klass;

    // --- Step 3: instances ----------------------------------------------
    std::vector<uint64_t> insts = FindPointer(regions, klass);
    printf("[DISC] klass references: %zu\n", insts.size());

    // --- Step 4: validate via m_ShowPlayers List shape -------------------
    for (uint64_t inst : insts) {
        for (uint32_t fieldOff : {off.bmShowPlayers, off.bmShowMonsters}) {
            uint64_t list = 0;
            if (!m_mem.ReadPtr(inst + fieldOff, list)) continue;
            if (!Valid(list)) continue;

            uint64_t items = 0;
            uint32_t count = 0xFFFFFFFF;
            if (!m_mem.ReadPtr(list + 0x10, items)) continue;
            if (!m_mem.ReadInto(list + 0x18, count)) continue;
            if (count > 20) continue;           // 5v5 + extras; >20 is junk
            if (count > 0 && !Valid(items)) continue;

            printf("[DISC] VALID instance 0x%llx (list@+0x%x count=%u)\n",
                   (unsigned long long)inst, fieldOff, count);
            if (listCountOut) *listCountOut = count;
            if (listOut) *listOut = list;
            return inst;
        }
    }
    puts("[DISC] no validated instance (game not in a match?)");
    return 0;
}

bool Discovery::ReadEntities(uint64_t bmInstance, const GameOffsets& off,
                             std::vector<EntitySnapshot>& out) {
    out.clear();
    uint64_t list = 0;
    if (!m_mem.ReadPtr(bmInstance + off.bmShowPlayers, list)) return false;
    if (!Valid(list)) return false;

    uint64_t items = 0;
    uint32_t count = 0;
    if (!m_mem.ReadPtr(list + 0x10, items)) return false;
    if (!m_mem.ReadInto(list + 0x18, count)) return false;
    if (count > 20 || !Valid(items)) return false;

    for (uint32_t i = 0; i < count; ++i) {
        EntitySnapshot e;
        if (!m_mem.ReadPtr(items + 0x20 + 8ull * i, e.showEntity)) continue;
        if (!Valid(e.showEntity)) continue;

        if (!m_mem.ReadPtr(e.showEntity + off.entityLogicFighter, e.logicFighter))
            continue;
        if (!Valid(e.logicFighter)) { e.logicFighter = 0; e.valid = true; out.push_back(e); continue; }

        // read position: LogicFighter position is unknown until we inspect a
        // live object; read the first 0x100 bytes worth of candidate floats
        // is too noisy - leave pos zero for now, the caller inspects.
        e.valid = true;
        out.push_back(e);
    }
    return !out.empty();
}

}  // namespace mem
