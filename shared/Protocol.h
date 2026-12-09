#ifndef MLRD_PROTOCOL_H
#define MLRD_PROTOCOL_H

#include <stdint.h>

#define MLRD_MAGIC        0x44524C4Du
#define MLRD_VERSION      1u
#define MLRD_SOCKET_NAME  "com.android.media.codec2"
#define MLRD_HOST_PORT    28960

enum MlrdOp {
    OP_PING       = 0,
    OP_ATTACH     = 1,
    OP_MODULE     = 2,
    OP_READ       = 3,
    OP_READ_BATCH = 4,
    OP_REGIONS    = 5,
    OP_BYE        = 6,
    OP_ESP_FRAME  = 7,
    OP_CAM        = 8
};

enum MlrdStatus {
    ST_OK          = 0,
    ST_BADREQ      = 1,
    ST_NOPROC      = 2,
    ST_NOMODULE    = 3,
    ST_READFAIL    = 4,
    ST_TOOBIG      = 5,
    ST_NOTATTACHED = 6
};

#pragma pack(push, 1)

typedef struct {
    uint32_t magic;
    uint16_t op;
    uint16_t reserved;
    uint64_t a;
    uint64_t b;
    uint32_t payload_len;
} MlrdReq;

typedef struct {
    uint32_t magic;
    uint16_t status;
    uint16_t reserved;
    uint64_t a;
    uint64_t b;
    uint32_t payload_len;
} MlrdResp;

typedef struct {
    uint64_t addr;
    uint32_t len;
    uint32_t pad;
} MlrdDesc;

typedef struct {
    uint64_t base;
    uint64_t size;
    uint32_t prot;
    uint32_t pad;
} MlrdRegion;

// One tracked entity in an ESP frame.
typedef struct {
    uint32_t tag;       // which list it came from: 1 = m_ShowPlayers slot,
                        // 2 = the +8 slot (this is the one that holds heroes
                        // in the current build), 0 = any other list
    uint32_t index;     // slot in its list
    uint64_t showEntity;
    float    x, y, z;   // world position
    uint32_t camp;      // m_EntityCampType (team)
    uint32_t hp;        // m_Hp
    uint32_t hpMax;     // m_HpMax
    uint32_t flags;     // bit0 = local player
    uint32_t actorId;   // m_acId (hero id)
    float    ndc_x, ndc_y;  // projected NDC (-1..1, y up), valid if onscreen
    uint32_t onscreen;      // 1 = projection valid and in front of camera
    float    depth;
    uint32_t heroId;        // m_ID (hero/config id)
} MlrdEspEntry;

#pragma pack(pop)

#define MLRD_MAX_PAYLOAD (4u * 1024u * 1024u)
#define MLRD_MAX_BATCH   1024u

#define MLRD_PROT_R 1u
#define MLRD_PROT_W 2u
#define MLRD_PROT_X 4u

#endif
