#include "EspStream.h"

#include <cstring>

namespace esp {

bool EspStream::Poll(std::vector<Entity>& out) {
    out.clear();
    if (!m_mem.IsAttached()) return false;

    if (!m_mem.SendReqRaw(OP_ESP_FRAME, 0, 0, nullptr, 0)) return false;

    MlrdResp resp;
    if (!m_mem.RecvRespRaw(resp)) return false;
    if (resp.status != ST_OK) return false;
    m_discovering = (resp.b != 0);

    uint32_t count = (uint32_t)resp.a;
    if (count > 64) count = 64;
    size_t bytes = (size_t)count * sizeof(MlrdEspEntry);
    if (count == 0) return true;

    m_buf.resize(bytes);
    if (!m_mem.RecvPayloadRaw(m_buf.data(), (uint32_t)bytes)) return false;

    const MlrdEspEntry* ents = (const MlrdEspEntry*)m_buf.data();
    out.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        out[i].tag        = ents[i].tag;
        out[i].index      = ents[i].index;
        out[i].showEntity = ents[i].showEntity;
        out[i].x          = ents[i].x;
        out[i].y          = ents[i].y;
        out[i].z          = ents[i].z;
        out[i].camp       = ents[i].camp;
        out[i].hp         = ents[i].hp;
        out[i].hpMax      = ents[i].hpMax;
        out[i].flags      = ents[i].flags;
        out[i].actorId    = ents[i].actorId;
        out[i].ndc_x      = ents[i].ndc_x;
        out[i].ndc_y      = ents[i].ndc_y;
        out[i].onscreen   = ents[i].onscreen;
        out[i].depth      = ents[i].depth;
        out[i].heroId     = ents[i].heroId;
    }
    return true;
}

}  // namespace esp
