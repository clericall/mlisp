// mlrd - read-only external memory server for Android guests.
//
// Opens /proc/<pid>/mem read-only and serves batched reads over an abstract
// unix socket (or loopback TCP). Never writes, never ptrace-attaches, never
// loads code into the target. The target process is not modified in any way.
//
// Build: see build_ndk.bat

#define _GNU_SOURCE
#define _LARGEFILE64_SOURCE

#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "Protocol.h"
#include "Strings.h"

static pid_t g_pid   = 0;
static int   g_memfd = -1;
static char  g_procName[192] = {0};   // --name target, re-resolved after a relaunch

// plausible userspace pointer sanity check (x86_64 Android)
static int ValidPtr(uint64_t p) {
    return p >= 0x1000 && p < 0x800000000000ull;
}

// forward decls: serve() references the ESP frame collector
static int esp_collect(MlrdEspEntry* out, int cap);
static void esp_reset(void);
static int esp_is_ready(void);
static int cam_solve(void);
static void esp_switch_pid(pid_t p);
static int esp_reattach(void);

static ssize_t pvreadv(pid_t pid, const struct iovec* lv, unsigned long lc,
                       const struct iovec* rv, unsigned long rc) {
    return (ssize_t)syscall(__NR_process_vm_readv, (long)pid, lv, lc, rv, rc, 0L);
}

static int slurp(const char* path, char* buf, size_t cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = '\0';
    return (int)n;
}

static pid_t find_pid(const char* name) {
    DIR* d = opendir("/proc");
    if (!d) return 0;

    struct dirent* e;
    pid_t          found = 0;
    char           path[64];
    char           buf[1024];

    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        snprintf(path, sizeof path, "/proc/%s/cmdline", e->d_name);
        if (slurp(path, buf, sizeof buf) <= 0) continue;
        if (strcmp(buf, name) == 0) {
            found = (pid_t)atoi(e->d_name);
            break;
        }
    }
    closedir(d);
    return found;
}

static int module_range(pid_t pid, const char* name, uint64_t* base, uint64_t* size) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", pid);
    FILE* f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "mlrd: cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }

    char     line[2048];
    uint64_t lo = 0, hi = 0;

    while (fgets(line, sizeof line, f)) {
        // A pathname, when present, is the final field in /proc/<pid>/maps.
        // Match the complete record instead of trying to count variable-width
        // whitespace columns; Android's maps formatting varies by version.
        if (!strstr(line, name)) continue;

        uint64_t s = 0, e = 0;
        if (sscanf(line, "%" SCNx64 "-%" SCNx64, &s, &e) != 2) continue;
        if (lo == 0) lo = s;
        if (e > hi) hi = e;
    }

    if (lo == 0) {
        fprintf(stderr, "mlrd: module not present: %s\n", name);
        return -1;
    }
    *base = lo;
    *size = hi - lo;
    return 0;
}

static int open_mem(void) {
    char path[64];
    if (g_memfd >= 0) close(g_memfd);
    snprintf(path, sizeof path, "/proc/%d/mem", g_pid);
    g_memfd = open(path, O_RDONLY | O_CLOEXEC);
    return g_memfd;
}

static int read_one(uint64_t addr, void* out, size_t len) {
    if (g_memfd >= 0) {
        ssize_t n = pread64(g_memfd, out, len, (off64_t)addr);
        if (n == (ssize_t)len) return 1;
    }
    struct iovec l = {out, len};
    struct iovec r = {(void*)(uintptr_t)addr, len};
    return pvreadv(g_pid, &l, 1, &r, 1) == (ssize_t)len;
}

static int read_all(int fd, void* buf, size_t len) {
    uint8_t* p = (uint8_t*)buf;
    while (len) {
        ssize_t n = recv(fd, p, len, 0);
        if (n == 0) return 0;
        if (n < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        p += n;
        len -= (size_t)n;
    }
    return 1;
}

static int write_all(int fd, const void* buf, size_t len) {
    const uint8_t* p = (const uint8_t*)buf;
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        p += n;
        len -= (size_t)n;
    }
    return 1;
}

static int reply(int fd, uint16_t status, uint64_t a, uint64_t b,
                 const void* payload, uint32_t plen) {
    MlrdResp r;
    memset(&r, 0, sizeof r);
    r.magic       = MLRD_MAGIC;
    r.status      = status;
    r.a           = a;
    r.b           = b;
    r.payload_len = plen;
    if (!write_all(fd, &r, sizeof r)) return 0;
    if (plen && !write_all(fd, payload, plen)) return 0;
    return 1;
}

static int do_batch(int fd, const MlrdReq* req, uint8_t* inbuf) {
    uint32_t count = (uint32_t)req->a;
    if (count == 0 || count > MLRD_MAX_BATCH) return reply(fd, ST_BADREQ, 0, 0, NULL, 0);
    if (req->payload_len != count * sizeof(MlrdDesc)) return reply(fd, ST_BADREQ, 0, 0, NULL, 0);

    const MlrdDesc* desc  = (const MlrdDesc*)inbuf;
    uint64_t        total = 0;
    for (uint32_t i = 0; i < count; ++i) total += desc[i].len;
    if (total + count > MLRD_MAX_PAYLOAD) return reply(fd, ST_TOOBIG, 0, 0, NULL, 0);

    uint8_t* out = (uint8_t*)malloc((size_t)total + count);
    if (!out) return reply(fd, ST_TOOBIG, 0, 0, NULL, 0);

    uint8_t* status = out;
    uint8_t* data   = out + count;
    memset(status, 0, count);

    struct iovec* lv = (struct iovec*)malloc(sizeof(struct iovec) * count);
    struct iovec* rv = (struct iovec*)malloc(sizeof(struct iovec) * count);
    int            fast = 0;

    if (lv && rv) {
        uint64_t off = 0;
        for (uint32_t i = 0; i < count; ++i) {
            lv[i].iov_base = data + off;
            lv[i].iov_len  = desc[i].len;
            rv[i].iov_base = (void*)(uintptr_t)desc[i].addr;
            rv[i].iov_len  = desc[i].len;
            off += desc[i].len;
        }
        if (pvreadv(g_pid, lv, count, rv, count) == (ssize_t)total) {
            memset(status, 1, count);
            fast = 1;
        }
    }
    free(lv);
    free(rv);

    if (!fast) {
        uint64_t off = 0;
        for (uint32_t i = 0; i < count; ++i) {
            status[i] = (uint8_t)read_one(desc[i].addr, data + off, desc[i].len);
            if (!status[i]) memset(data + off, 0, desc[i].len);
            off += desc[i].len;
        }
    }

    int ok = reply(fd, ST_OK, count, total, out, (uint32_t)(total + count));
    free(out);
    return ok;
}

static int do_regions(int fd) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* f = fopen(path, "r");
    if (!f) return reply(fd, ST_NOPROC, 0, 0, NULL, 0);

    size_t      cap = 512, n = 0;
    MlrdRegion* v   = (MlrdRegion*)malloc(cap * sizeof(MlrdRegion));
    char        line[2048];

    while (v && fgets(line, sizeof line, f)) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r') continue;

        if (n == cap) {
            cap *= 2;
            MlrdRegion* nv = (MlrdRegion*)realloc(v, cap * sizeof(MlrdRegion));
            if (!nv) break;
            v = nv;
        }
        v[n].base = s;
        v[n].size = e - s;
        v[n].prot = (perms[0] == 'r' ? MLRD_PROT_R : 0) |
                    (perms[1] == 'w' ? MLRD_PROT_W : 0) |
                    (perms[2] == 'x' ? MLRD_PROT_X : 0);
        v[n].pad = 0;
        ++n;
    }

    int ok = reply(fd, ST_OK, n, 0, v, (uint32_t)(n * sizeof(MlrdRegion)));
    free(v);
    return ok;
}

static void serve(int fd) {
    MlrdReq  req;
    // Keep one extra byte available for the NUL terminator used by the
    // string-based ATTACH and MODULE requests.
    uint8_t* inbuf = (uint8_t*)malloc(MLRD_MAX_PAYLOAD + 1);
    uint8_t* outbuf = (uint8_t*)malloc(MLRD_MAX_PAYLOAD);
    if (!inbuf || !outbuf) {
        free(inbuf);
        free(outbuf);
        return;
    }

    for (;;) {
        if (!read_all(fd, &req, sizeof req)) break;
        if (req.magic != MLRD_MAGIC) break;
        if (req.payload_len > MLRD_MAX_PAYLOAD) break;
        if (req.payload_len && !read_all(fd, inbuf, req.payload_len)) break;

        if (req.op == OP_BYE) break;

        if (req.op == OP_PING) {
            if (!reply(fd, ST_OK, MLRD_VERSION, (uint64_t)g_pid, NULL, 0)) break;
            continue;
        }

        if (req.op == OP_ATTACH) {
            inbuf[req.payload_len] = '\0';
            pid_t p = find_pid((const char*)inbuf);
            if (!p) {
                if (!reply(fd, ST_NOPROC, 0, 0, NULL, 0)) break;
                continue;
            }
            esp_switch_pid(p);
            open_mem();
            if (!reply(fd, ST_OK, (uint64_t)g_pid, g_memfd >= 0, NULL, 0)) break;
            continue;
        }

        if (!g_pid) {
            if (!reply(fd, ST_NOTATTACHED, 0, 0, NULL, 0)) break;
            continue;
        }

        if (req.op == OP_MODULE) {
            inbuf[req.payload_len] = '\0';
            uint64_t base = 0, size = 0;
            if (module_range(g_pid, (const char*)inbuf, &base, &size) != 0) {
                if (!reply(fd, ST_NOMODULE, 0, 0, NULL, 0)) break;
                continue;
            }
            if (!reply(fd, ST_OK, base, size, NULL, 0)) break;
            continue;
        }

        if (req.op == OP_READ) {
            uint32_t len = (uint32_t)req.b;
            if (len == 0 || len > MLRD_MAX_PAYLOAD) {
                if (!reply(fd, ST_TOOBIG, 0, 0, NULL, 0)) break;
                continue;
            }
            if (!read_one(req.a, outbuf, len)) {
                if (!reply(fd, ST_READFAIL, 0, 0, NULL, 0)) break;
                continue;
            }
            if (!reply(fd, ST_OK, req.a, len, outbuf, len)) break;
            continue;
        }

        if (req.op == OP_READ_BATCH) {
            if (!do_batch(fd, &req, inbuf)) break;
            continue;
        }

        if (req.op == OP_REGIONS) {
            if (!do_regions(fd)) break;
            continue;
        }

        if (req.op == OP_ESP_FRAME) {
            MlrdEspEntry ents[64];
            int n = esp_collect(ents, 64);
            if (n < 0) {
                esp_reset();   // background thread will re-discover
                n = 0;
            }
            uint64_t state = esp_is_ready() ? 0 : 1;   // 1 = still discovering
            if (!reply(fd, ST_OK, (uint64_t)n, state, ents,
                       (uint32_t)(n * sizeof(MlrdEspEntry)))) break;
            continue;
        }

        if (!reply(fd, ST_BADREQ, 0, 0, NULL, 0)) break;
    }

    free(inbuf);
    free(outbuf);
}

static int listen_abstract(const char* name) {
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return -1;

    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    a.sun_path[0] = '\0';
    size_t n = strlen(name);
    if (n > sizeof(a.sun_path) - 2) n = sizeof(a.sun_path) - 2;
    memcpy(a.sun_path + 1, name, n);

    socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
    if (bind(s, (struct sockaddr*)&a, len) < 0) {
        close(s);
        return -1;
    }
    if (listen(s, 4) < 0) {
        close(s);
        return -1;
    }
    return s;
}

static int listen_tcp(int port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;

    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family      = AF_INET;
    a.sin_port        = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(0x7F000001u);

    if (bind(s, (struct sockaddr*)&a, sizeof a) < 0) {
        close(s);
        return -1;
    }
    if (listen(s, 4) < 0) {
        close(s);
        return -1;
    }
    return s;
}

static int dump_meta(const char* outfile) {
    if (!g_pid) {
        fprintf(stderr, "mlrd: --dumpmeta requires --name <process> first\n");
        return 1;
    }
    if (g_memfd < 0 && open_mem() < 0) {
        fprintf(stderr, "mlrd: cannot open /proc/%d/mem: %s\n", g_pid, strerror(errno));
        return 1;
    }

    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* mf = fopen(path, "r");
    if (!mf) {
        fprintf(stderr, "mlrd: cannot open maps: %s\n", strerror(errno));
        return 1;
    }

    // MLBB ships an encrypted global-metadata.dat: the on-disk header keeps
    // the magic but a fake version, and identifier strings are scrambled.
    // The il2cpp runtime decrypts it into anonymous memory at load, so scan
    // for the real header: magic + version in [16,31] + sane first offset.
    static const uint8_t magic[4] = {0xAF, 0x1B, 0xB1, 0xFA};
    const size_t   CHUNK = 1u << 20;
    const uint64_t MAXDUMP = 8ull << 20;

    uint8_t* buf = (uint8_t*)malloc(CHUNK + 8);
    char     line[2048];
    int      found = 0;

    while (!found && fgets(line, sizeof line, mf)) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r') continue;
        if (e - s < 0x100000) continue;  // decrypted blob is >4MB

        for (uint64_t off = s; off + 8 <= e && !found; ) {
            size_t want = (size_t)(e - off);
            if (want > CHUNK) want = CHUNK;
            // over-read 8 bytes to catch a header straddling chunk bounds
            ssize_t n = pread64(g_memfd, buf, want + 8, (off64_t)off);
            if (n < 8) break;

            for (size_t p = 0; p + 12 <= (size_t)n; ++p) {
                if (memcmp(buf + p, magic, 4) != 0) continue;
                uint32_t ver = 0, o1 = 0;
                memcpy(&ver, buf + p + 4, 4);
                memcpy(&o1,  buf + p + 8, 4);
                if (ver < 16 || ver > 31) continue;      // filters the fake 1024
                if (o1 < 0x40 || o1 > 0x100000) continue;
                if (p + 12 > want) continue;              // header must be inside this region

                uint64_t cand = off + p;
                fprintf(stderr, "mlrd: metadata candidate at 0x%" PRIx64 " (version %u)\n", cand, ver);

                FILE* out = fopen(outfile, "wb");
                if (!out) {
                    fprintf(stderr, "mlrd: cannot write %s: %s\n", outfile, strerror(errno));
                    found = 1;  // stop scanning; report failure below
                    break;
                }
                uint8_t* dbuf = (uint8_t*)malloc(CHUNK);
                uint64_t total = e - cand;
                if (total > MAXDUMP) total = MAXDUMP;
                uint64_t done = 0;
                while (done < total) {
                    size_t w = (size_t)(total - done);
                    if (w > CHUNK) w = CHUNK;
                    ssize_t r = pread64(g_memfd, dbuf, w, (off64_t)(cand + done));
                    if (r <= 0) break;
                    fwrite(dbuf, 1, (size_t)r, out);
                    done += (uint64_t)r;
                }
                free(dbuf);
                fclose(out);
                chmod(outfile, 0644);
                fprintf(stderr, "mlrd: dumped %" PRIu64 " bytes to %s\n", done, outfile);
                found = 1;
                break;
            }

            // advance, keeping an 8-byte overlap for boundary-straddling magic
            off += (uint64_t)n - 7;
        }
    }

    fclose(mf);
    free(buf);
    if (!found) fprintf(stderr, "mlrd: no decrypted metadata found in memory\n");
    return found ? 0 : 1;
}

// Loose debug scan: report every occurrence of the metadata magic with
// context, no version filtering. Used to understand what the runtime keeps
// in memory when the strict dump_meta() finds nothing.
static int scan_meta_loose(void) {
    if (!g_pid) {
        fprintf(stderr, "mlrd: --scanmeta requires --name <process> first\n");
        return 1;
    }
    if (g_memfd < 0 && open_mem() < 0) {
        fprintf(stderr, "mlrd: cannot open /proc/%d/mem: %s\n", g_pid, strerror(errno));
        return 1;
    }

    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* mf = fopen(path, "r");
    if (!mf) {
        fprintf(stderr, "mlrd: cannot open maps: %s\n", strerror(errno));
        return 1;
    }

    static const uint8_t magic[4] = {0xAF, 0x1B, 0xB1, 0xFA};
    const size_t CHUNK = 1u << 20;

    uint8_t* buf = (uint8_t*)malloc(CHUNK + 32);
    char     line[2048];
    int      hits = 0;

    while (fgets(line, sizeof line, mf)) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r') continue;
        if (e - s < 0x10000) continue;

        for (uint64_t off = s; off + 32 <= e; ) {
            size_t want = (size_t)(e - off);
            if (want > CHUNK) want = CHUNK;
            ssize_t n = pread64(g_memfd, buf, want + 32, (off64_t)off);
            if (n < 32) break;

            for (size_t p = 0; p + 32 <= (size_t)n; ++p) {
                if (memcmp(buf + p, magic, 4) != 0) continue;
                if (p + 32 > want && p + 32 > (size_t)n) continue;
                uint32_t ver = 0;
                memcpy(&ver, buf + p + 4, 4);
                fprintf(stderr, "mlrd: magic at 0x%" PRIx64 " %s ver=%u ctx:",
                        off + p, perms, ver);
                for (int k = 8; k < 32; ++k) fprintf(stderr, " %02X", buf[p + k]);
                fprintf(stderr, "\n");
                if (++hits >= 256) { fprintf(stderr, "mlrd: too many hits, stopping\n"); goto done; }
            }
            off += (uint64_t)n - 31;
        }
    }
done:
    fclose(mf);
    free(buf);
    fprintf(stderr, "mlrd: scan complete, %d hit(s)\n", hits);
    return 0;
}

// Generic memory scanner helpers -------------------------------------------
//
// The game ships a custom encrypted metadata format, so static dumping is a
// dead end. The il2cpp runtime itself keeps decrypted identifier strings and
// FieldInfo structs in memory (it needs them for reflection/lookup), so:
//   --find <ascii>        locate decrypted strings
//   --findptr <hexaddr>   locate pointers to those strings (FieldInfo.name,
//                         Il2CppClass.name, ...)
//   --read <hex> <len>    quick hex dump for analysis
// FieldInfo (x64): { const char* name; type*; klass*; int32 offset; token }
//                  so a --findptr hit that points at a FieldInfo gives the
//                  instance field offset at hit+0x18.

typedef struct {
    const uint8_t* pat;
    size_t         patlen;
    int            is_ptr;      // 1 = scan for 8-byte LE value instead
    uint64_t       ptrval;
    int            hits;
    int            maxhits;
} ScanCtx;

static void scan_region(int memfd, uint64_t s, uint64_t e, ScanCtx* sc) {
    const size_t CHUNK = 1u << 20;
    static uint8_t* buf = NULL;
    if (!buf) buf = (uint8_t*)malloc(CHUNK + 4096);
    if (!buf) return;

    for (uint64_t off = s; off + sc->patlen <= e;) {
        size_t want = (size_t)(e - off);
        if (want > CHUNK) want = CHUNK;
        size_t rd = want + sc->patlen - 1;
        ssize_t n = pread64(memfd, buf, rd, (off64_t)off);
        if (n < (ssize_t)sc->patlen) break;
        if ((size_t)n > want + 4096) n = want + 4096;

        for (size_t p = 0; p + sc->patlen <= (size_t)n; ++p) {
            int match;
            if (sc->is_ptr) {
                uint64_t v;
                memcpy(&v, buf + p, 8);
                match = (v == sc->ptrval);
            } else {
                match = (memcmp(buf + p, sc->pat, sc->patlen) == 0);
            }
            if (!match) continue;
            if (p >= want) break;  // only report within this chunk's range
            fprintf(stderr, "mlrd: match at 0x%" PRIx64, off + p);
            if (sc->is_ptr) {
                // print the 8 bytes AFTER the pointer: FieldInfo would show
                // {type*, klass*} and further out offset/token
                fprintf(stderr, " next:");
                for (int k = 8; k < 40; ++k) fprintf(stderr, " %02X", buf[p + k]);
            }
            fprintf(stderr, "\n");
            if (++sc->hits >= sc->maxhits) return;
        }
        if (sc->hits >= sc->maxhits) return;
        off += want;
    }
}

static int scan_all(const char* pattern, int is_ptr, uint64_t ptrval) {
    if (!g_pid) {
        fprintf(stderr, "mlrd: scan requires --name <process> first\n");
        return 1;
    }
    if (g_memfd < 0 && open_mem() < 0) {
        fprintf(stderr, "mlrd: cannot open /proc/%d/mem: %s\n", g_pid, strerror(errno));
        return 1;
    }
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* mf = fopen(path, "r");
    if (!mf) {
        fprintf(stderr, "mlrd: cannot open maps: %s\n", strerror(errno));
        return 1;
    }

    ScanCtx sc;
    memset(&sc, 0, sizeof sc);
    sc.is_ptr  = is_ptr;
    sc.ptrval  = ptrval;
    sc.pat     = (const uint8_t*)pattern;
    sc.patlen  = is_ptr ? 8 : strlen(pattern);
    sc.maxhits = 4096;

    char line[2048];
    while (fgets(line, sizeof line, mf)) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r') continue;
        // GC heap chunks: anonymous (no path), writable, at least 1MB.
        // This skips liblogic.so text/data and the small metadata tables.
        if (perms[1] != 'w') continue;
        if (e - s < (1u << 20)) continue;
        if (strstr(line, "/")) continue;
        scan_region(g_memfd, s, e, &sc);
        if (sc.hits >= sc.maxhits) break;
    }
    fclose(mf);
    fprintf(stderr, "mlrd: scan complete, %d hit(s)\n", sc.hits);
    return 0;
}

static int read_dump(uint64_t addr, size_t len) {
    if (!g_pid) {
        fprintf(stderr, "mlrd: --read requires --name <process> first\n");
        return 1;
    }
    if (g_memfd < 0 && open_mem() < 0) {
        fprintf(stderr, "mlrd: cannot open /proc/%d/mem: %s\n", g_pid, strerror(errno));
        return 1;
    }
    uint8_t buf[4096];
    while (len) {
        size_t w = len < sizeof buf ? len : sizeof buf;
        ssize_t n = pread64(g_memfd, buf, w, (off64_t)addr);
        if (n <= 0) {
            fprintf(stderr, "mlrd: read failed at 0x%" PRIx64 ": %s\n", addr, strerror(errno));
            return 1;
        }
        fprintf(stderr, "0x%" PRIx64 ":", addr);
        for (ssize_t i = 0; i < n; ++i) {
            if (i % 16 == 0) fprintf(stderr, "\n  +%04zx:", (size_t)i);
            fprintf(stderr, " %02X", buf[i]);
        }
        fprintf(stderr, "\n");
        addr += (uint64_t)n;
        len -= (size_t)n;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// --bm : full BattleManager discovery, entirely daemon-local (fast).
// Chain: S_BattleManager() string -> klass (name@+0x10, ns@+0x18) -> instances
// (first qword == klass) -> validate via List shape at +0x70/+0x78 (and a
// fallback slot scan) -> walk m_ShowPlayers entities.
// ---------------------------------------------------------------------------

#define BM_MAX_HITS 2048
static uint64_t g_bmHits[BM_MAX_HITS];
static int      g_bmCount;

typedef struct { uint64_t s, e; } BmRange;

// One scan stripe: every `stride`-th range starting at `first`, so the work
// splits evenly regardless of how the individual regions are sized.
typedef struct {
    const void*    pat;
    size_t         patlen;
    const BmRange* ranges;
    int            nranges;
    int            first;
    int            stride;
    uint64_t*      hits;
    int            n;
} BmTask;

static void* bm_stripe(void* arg) {
    BmTask* t = (BmTask*)arg;
    const size_t CHUNK = 1u << 20;
    uint8_t* buf = (uint8_t*)malloc(CHUNK + 64);
    if (!buf) return NULL;


    for (int i = t->first; i < t->nranges; i += t->stride) {
        uint64_t s = t->ranges[i].s;
        uint64_t e = t->ranges[i].e;
        for (uint64_t off = s; off + t->patlen <= e;) {
            size_t want = (size_t)(e - off);
            if (want > CHUNK) want = CHUNK;
            ssize_t n = pread64(g_memfd, buf, want + t->patlen - 1, (off64_t)off);
            if (n < (ssize_t)t->patlen) break;   // unreadable chunk: skip it
            size_t lim = (size_t)n + 1 - t->patlen;
            if (lim > want) lim = want;
            for (size_t p = 0; p < lim; ++p)
                if (memcmp(buf + p, t->pat, t->patlen) == 0 && t->n < BM_MAX_HITS)
                    t->hits[t->n++] = off + p;
            off += want;
        }
    }
    free(buf);
    return NULL;
}

// Parallel scan over an explicit region list. Reading /proc/<pid>/mem is the
// bottleneck and it scales across cores, which is what brings a cold
// rediscovery down from tens of seconds to a couple.
static int bm_collect_ranges(const BmRange* r, int nr, const void* pat, size_t patlen) {
    g_bmCount = 0;
    if (nr <= 0) return 0;

    int nthreads = 8;
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    if (cpus > 0 && cpus < nthreads) nthreads = (int)cpus;
    if (nthreads < 1) nthreads = 1;
    if (nthreads > nr) nthreads = nr;

    static uint64_t bufs[16][BM_MAX_HITS];
    pthread_t th[16];
    BmTask    tasks[16];
    int started = 0;

    for (int i = 0; i < nthreads; ++i) {
        tasks[i].pat     = pat;
        tasks[i].patlen  = patlen;
        tasks[i].ranges  = r;
        tasks[i].nranges = nr;
        tasks[i].first   = i;
        tasks[i].stride  = nthreads;
        tasks[i].hits    = bufs[i];
        tasks[i].n       = 0;
        if (pthread_create(&th[i], NULL, bm_stripe, &tasks[i]) != 0) break;
        started = i + 1;
    }

    // A partial thread pool would silently skip stripes, so redo it serially.
    if (started < nthreads) {
        for (int i = 0; i < started; ++i) pthread_join(th[i], NULL);
        BmTask t = { pat, patlen, r, nr, 0, 1, g_bmHits, 0 };
        bm_stripe(&t);
        g_bmCount = t.n;
        return g_bmCount;
    }

    for (int i = 0; i < started; ++i) pthread_join(th[i], NULL);
    for (int i = 0; i < started; ++i)
        for (int j = 0; j < tasks[i].n && g_bmCount < BM_MAX_HITS; ++j)
            g_bmHits[g_bmCount++] = tasks[i].hits[j];
    return g_bmCount;
}

static void bm_collect_region(uint64_t s, uint64_t e, const void* pat, size_t patlen) {
    BmRange r = { s, e };
    bm_collect_ranges(&r, 1, pat, patlen);
}

// Readable, non-exec regions. With metaOnly the sweep is limited to the il2cpp
// metadata files, which are named in /proc/<pid>/maps; field-name strings live
// there, so they can be resolved without touching the rest of the heap.
static int bm_collect_scan(const void* pat, size_t patlen, int metaOnly) {
    static BmRange r[1024];
    int nr = 0;
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* mf = fopen(path, "r");
    if (!mf) return -1;

    char line[2048];
    while (fgets(line, sizeof line, mf) && nr < 1024) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r') continue;       // readable (incl. rw-s file maps)
        if (perms[2] == 'x') continue;       // skip code
        if (e - s < 0x10000) continue;       // skip tiny regions
        if (metaOnly && !strstr(line, S_metadata_dat())) continue;
        r[nr].s = s;
        r[nr].e = e;
        ++nr;
    }
    fclose(mf);
    uint64_t total = 0;
    for (int i = 0; i < nr; ++i) total += r[i].e - r[i].s;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int n = bm_collect_ranges(r, nr, pat, patlen);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    fprintf(stderr, "mlrd: scan %s %d range(s) %.1f MB -> %d hit(s) in %.0f ms\
",
            metaOnly ? "meta" : "all", nr, total / 1048576.0, n,
            (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
    return n;
}

static int bm_collect_all(const void* pat, size_t patlen) {
    return bm_collect_scan(pat, patlen, 0);
}

// Look for a field-name string in the metadata first; if a future build moves
// them, fall back to the full sweep so discovery still succeeds.
static int bm_collect_meta(const void* pat, size_t patlen) {
    if (bm_collect_scan(pat, patlen, 1) > 0) return g_bmCount;
    return bm_collect_scan(pat, patlen, 0);
}

static int rd64(uint64_t addr, uint64_t* out) {
    return pread64(g_memfd, out, 8, (off64_t)addr) == 8;
}
static int rd32(uint64_t addr, uint32_t* out) {
    return pread64(g_memfd, out, 4, (off64_t)addr) == 4;
}

static int bm_valid_list(uint64_t list, uint64_t* itemsOut, uint32_t* countOut) {
    uint64_t items = 0;
    uint32_t count = 0xFFFFFFFF;
    if (!ValidPtr(list)) return 0;
    if (!rd64(list + 0x10, &items)) return 0;
    if (!rd32(list + 0x18, &count)) return 0;
    if (count > 20) return 0;
    if (count > 0 && !ValidPtr(items)) return 0;
    if (itemsOut)  *itemsOut = items;
    if (countOut)  *countOut = count;
    return 1;
}

// Resolve a field-table row for an exact NUL-terminated field name.
// Row layout (stride 0x20): {u32 offset@+0, u32 token@+4, char* name@+8,
// type*@+0x10, klass*@+0x18}. Returns 1 and fills out params on success.
// Verify that a candidate klass is an Il2CppClass whose name (at +0x10)
// equals wantName. This is the layout confirmed in the first live session.
static int bm_klass_named(uint64_t klass, const char* wantName, size_t wlen) {
    uint64_t namep = 0;
    if (!rd64(klass + 0x10, &namep)) return 0;
    if (!ValidPtr(namep)) return 0;
    char buf[40];
    if (wlen + 1 > sizeof buf) return 0;
    if (pread64(g_memfd, buf, wlen + 1, (off64_t)namep) != (ssize_t)(wlen + 1)) return 0;
    if (memcmp(buf, wantName, wlen) != 0) return 0;
    return buf[wlen] == '\0';
}

static int bm_field_row(const char* fieldName, size_t flen,
                        uint32_t* offOut, uint64_t* klassOut, uint64_t* nameAddrOut,
                        const char* klassMustBe) {
    // 1. exact string instances (must be NUL-terminated)
    if (bm_collect_meta(fieldName, flen) <= 0) {
        fprintf(stderr, "bm:   [%s] string not found\n", fieldName);
        return 0;
    }
    uint64_t strAddrs[64];
    int      nStr = 0;
    for (int i = 0; i < g_bmCount && nStr < 64; ++i) {
        uint8_t nb = 1;
        if (pread64(g_memfd, &nb, 1, (off64_t)(g_bmHits[i] + flen)) == 1 && nb == 0)
            strAddrs[nStr++] = g_bmHits[i];
    }
    fprintf(stderr, "bm:   [%s] %d exact string(s)\n", fieldName, nStr);
    if (!nStr) return 0;

    // 2. pointers to each string = name slot of a row (row+0x08)
    for (int i = 0; i < nStr; ++i) {
        uint8_t pat[8];
        memcpy(pat, &strAddrs[i], 8);
        int refs = bm_collect_all(pat, 8);
        if (refs <= 0) continue;
        fprintf(stderr, "bm:   [%s] str 0x%llx -> %d ref(s)\n", fieldName,
                (unsigned long long)strAddrs[i], refs);
        for (int j = 0; j < g_bmCount; ++j) {
            uint64_t nameSlot = g_bmHits[j];       // == row + 0x08
            uint64_t row = nameSlot - 8;
            uint32_t off = 0;
            uint64_t typep = 0, klass = 0;
            if (!rd32(row, &off)) { fprintf(stderr, "bm:     row 0x%llx: unreadable off\n", (unsigned long long)row); continue; }
            if (off < 0x10 || off > 0x4000) { fprintf(stderr, "bm:     row 0x%llx: off 0x%x out of range\n", (unsigned long long)row, off); continue; }
            if (!rd64(nameSlot + 8, &typep)) { fprintf(stderr, "bm:     row 0x%llx: unreadable type*\n", (unsigned long long)row); continue; }
            if (!rd64(nameSlot + 0x10, &klass)) { fprintf(stderr, "bm:     row 0x%llx: unreadable klass*\n", (unsigned long long)row); continue; }
            if (!ValidPtr(typep) || !ValidPtr(klass)) { fprintf(stderr, "bm:     row 0x%llx: type*/klass* implausible\n", (unsigned long long)row); continue; }
            if (klassMustBe && !bm_klass_named(klass, klassMustBe, strlen(klassMustBe))) {
                fprintf(stderr, "bm:     row 0x%llx: klass 0x%llx not named '%s', rejecting\n",
                        (unsigned long long)row, (unsigned long long)klass, klassMustBe);
                continue;
            }
            fprintf(stderr, "bm:   [%s] row 0x%llx off=0x%x klass=0x%llx (verified)\n",
                    fieldName, (unsigned long long)row, off, (unsigned long long)klass);
            if (offOut) *offOut = off;
            if (klassOut) *klassOut = klass;
            if (nameAddrOut) *nameAddrOut = strAddrs[i];
            return 1;
        }
    }
    fprintf(stderr, "bm:   [%s] no valid row\n", fieldName);
    return 0;
}

static int bm_find(void) {
    if (!g_pid) {
        fprintf(stderr, "mlrd: --bm requires --name <process> first\n");
        return 1;
    }
    if (g_memfd < 0 && open_mem() < 0) {
        fprintf(stderr, "mlrd: cannot open /proc/%d/mem: %s\n", g_pid, strerror(errno));
        return 1;
    }

    // --- 1. m_ShowPlayers row -> BattleManager klass + field offset -------
    uint32_t showPlayersOff = 0;
    uint64_t klass = 0, spName = 0;
    fprintf(stderr, "bm: resolving %s field row...\n", S_m_ShowPlayers());
    if (!bm_field_row(S_m_ShowPlayers(), 13, &showPlayersOff, &klass, &spName, S_BattleManager())) {
    fprintf(stderr, "bm: %s row (%s) not found\n", S_m_ShowPlayers(), S_BattleManager());
        return 1;
    }
    fprintf(stderr, "bm: %s = +0x%x, klass = 0x%llx\n", S_m_ShowPlayers(),
            showPlayersOff, (unsigned long long)klass);

    // --- 2. _logicFighter row -> ShowEntity field offset ------------------
    uint32_t logicFighterOff = 0;
    uint64_t seKlass = 0;
    if (bm_field_row(S__logicFighter(), 13, &logicFighterOff, &seKlass, NULL, S_ShowEntity())) {
    fprintf(stderr, "bm: %s = +0x%x (%s klass 0x%llx)\n", S__logicFighter(),
                         logicFighterOff, S_ShowEntity(), (unsigned long long)seKlass);
    } else {
        logicFighterOff = 0x3C8;  // legacy fallback (unverified)
    fprintf(stderr, "bm: %s row not found, fallback +0x%x\n", S__logicFighter(), logicFighterOff);
    }

    // --- 3. instances -------------------------------------------------------
    fprintf(stderr, "bm: scanning for %s instances...\n", S_BattleManager());
    uint8_t pat[8];
    memcpy(pat, &klass, 8);
    if (bm_collect_all(pat, 8) <= 0) {
        fprintf(stderr, "bm: no references to klass (match not running?)\n");
        return 1;
    }
    fprintf(stderr, "bm: %d klass reference(s)\n", g_bmCount);
    for (int j = 0; j < g_bmCount; ++j)
        fprintf(stderr, "bm:   ref[%d] 0x%llx\n", j, (unsigned long long)g_bmHits[j]);

    // --- 4. validate ------------------------------------------------------
    // Score each candidate by how far the full chain resolves:
    //   inst -> list -> items[i] -> (readable ShowEntity ptr)
    // Real in-match BattleManager: 5-10 valid entities. False positives: 0.
    // Because the exact m_ShowPlayers offset may have shifted, slot-scan
    // every 8-aligned field of the candidate for a List shape.
    uint64_t bestInst = 0, bestItems = 0, bestList = 0;
    uint32_t bestCount = 0, bestScore = 0, bestFieldOff = 0;
    for (int j = 0; j < g_bmCount; ++j) {
        uint64_t inst = g_bmHits[j];
        if (inst & 7) continue;                            // object alignment
        if (inst > klass - 0x100000 && inst < klass + 0x100000)
            continue;                                      // class/metadata area
        uint64_t klassSelf = 0;
        if (!rd64(inst, &klassSelf) || klassSelf != klass) continue;

        for (uint32_t fo = 0x10; fo <= 0x600; fo += 8) {
            uint64_t list = 0, items = 0;
            uint32_t count = 0;
            if (!rd64(inst + fo, &list)) continue;
            if (!bm_valid_list(list, &items, &count)) continue;
            if (count == 0 || !items) continue;            // need entities

            uint32_t score = 0;
            for (uint32_t i = 0; i < count && i < 12; ++i) {
                uint64_t se = 0;
                if (!rd64(items + 0x20 + 8ull * i, &se)) continue;
                if (!ValidPtr(se)) continue;
                uint64_t probe = 0;
                if (pread64(g_memfd, &probe, 8, (off64_t)se) != 8) continue;
                if (!ValidPtr(probe)) continue;            // ShowEntity header
                ++score;
            }
            fprintf(stderr, "bm: candidate 0x%llx field+0x%x count=%u score=%u\n",
                    (unsigned long long)inst, fo, count, score);
            if (score > bestScore) {
                bestInst = inst; bestItems = items; bestCount = count;
                bestList = list; bestScore = score; bestFieldOff = fo;
            }
        }
    }
    if (!bestInst || bestScore == 0) {
        fprintf(stderr, "bm: no instance passed chain validation.\n");
        return 1;
    }
    if (bestFieldOff != showPlayersOff)
        fprintf(stderr, "bm: NOTE live offset 0x%x differs from table 0x%x\n",
                bestFieldOff, showPlayersOff);

    printf("RESULT instance=0x%llx klass=0x%llx showoff=0x%x lfoff=0x%x count=%u list=0x%llx items=0x%llx\n",
           (unsigned long long)bestInst, (unsigned long long)klass,
           bestFieldOff, logicFighterOff, bestCount,
           (unsigned long long)bestList, (unsigned long long)bestItems);

    // --- 5. entities ------------------------------------------------------
    if (bestCount == 0 || !bestItems) return 0;
    for (uint32_t i = 0; i < bestCount; ++i) {
        uint64_t se = 0, lf = 0;
        if (!rd64(bestItems + 0x20 + 8ull * i, &se)) continue;
        if (!ValidPtr(se)) continue;
        rd64(se + logicFighterOff, &lf);
        printf("ENTITY %u show=0x%llx fighter=0x%llx\n", i,
               (unsigned long long)se, (unsigned long long)lf);

        // dump ShowEntity (0x100) around the _logicFighter area for layout truth
        uint8_t eb[0x100];
        if (pread64(g_memfd, eb, sizeof eb, (off64_t)(se + logicFighterOff - 0x40)) == (ssize_t)sizeof eb) {
            printf("SHOW_DUMP %llu +%llx..%llx\n", (unsigned long long)se,
                   (unsigned long long)(logicFighterOff - 0x40),
                   (unsigned long long)(logicFighterOff + 0xC0));
            for (int row = 0; row < 0x100; row += 16) {
                printf("+%03llx:", (unsigned long long)(logicFighterOff - 0x40 + row));
                for (int k = 0; k < 16; ++k) printf(" %02X", eb[row + k]);
                printf("  |");
                for (int k = 0; k < 16; k += 4) {
                    float f;
                    memcpy(&f, eb + row + k, 4);
                    if (f > -1000.0f && f < 1000.0f) printf(" %8.2f", f);
                    else                       printf(" %8s", ".");
                }
                printf("\n");
            }
        }

        // dump LogicFighter (0x400) hunting for position floats
        if (lf && ValidPtr(lf)) {
            uint8_t fb[0x400];
            if (pread64(g_memfd, fb, sizeof fb, (off64_t)lf) == (ssize_t)sizeof fb) {
                printf("FIGHTER_DUMP 0x%llx 0x400\n", (unsigned long long)lf);
                for (int row = 0; row < 0x400; row += 16) {
                    // only print rows that contain at least one plausible float
                    int any = 0;
                    for (int k = 0; k < 16; k += 4) {
                        float f;
                        memcpy(&f, fb + row + k, 4);
                        if (f > -1000.0f && f < 1000.0f && f != 0.0f) any = 1;
                    }
                    if (!any) continue;
                    printf("+%03x:", row);
                    for (int k = 0; k < 16; ++k) printf(" %02X", fb[row + k]);
                    printf("  |");
                    for (int k = 0; k < 16; k += 4) {
                        float f;
                        memcpy(&f, fb + row + k, 4);
                        if (f > -1000.0f && f < 1000.0f) printf(" %8.2f", f);
                        else                       printf(" %8s", ".");
                    }
                    printf("\n");
                }
            }
        }
    }
    return 0;
}

// --- persistent ESP discovery state (shared by --esp and OP_ESP_FRAME) ---
// Discovery is expensive (several full-memory passes, ~1 min). The server
// runs it in a background thread that retries until a live match instance
// is found; OP_ESP_FRAME only reads the cached state under a mutex.
static uint64_t g_espInst   = 0;    // BattleManager instance
// ShowEntity -> world Vector3. Was +0x3FC; the class shifted by -8 in a game
// update (field offsets also moved, e.g. camp 0xd8->0xd0). Re-verify on updates.
#define ESP_POS_OFF 0x3F4u
static uint64_t g_espKlass  = 0;
static uint64_t g_espLists[16];
static uint32_t g_espFoffs[16];
static int      g_espNLists = 0;

// Instance + list heads resolved by a previous run. These are stable for a
// given game build, so a relaunch can skip scanning entirely; the addresses are
// re-validated before use and the region scan is only a fallback.
static uint64_t g_cachedInst   = 0;
static uint64_t g_cachedLists[16];
static uint32_t g_cachedFoffs[16];
static int      g_cachedNLists = 0;
static uint32_t g_espShowOff = 0x70;
static int      g_espReady  = 0;
static int      g_espLayoutValid = 0;   // klass + offsets cached for this pid
static pid_t    g_espLayoutPid   = 0;
static int      g_espLayoutFromCache = 0; // layout was loaded from disk (offsets
                                          // are per-build; may need re-scan after
                                          // a game update -> validated on use)
static int      g_skipLayoutCache = 0;    // set when the disk cache proved stale
static uint64_t g_instLo = 0, g_instHi = 0; // region that held the instance
// extra per-entity fields resolved from the class tables
static uint32_t g_espCampOff  = 0;   // ShowEntity.m_EntityCampType (team)
static uint32_t g_espHpOff    = 0;   // ShowEntity.m_Hp
static uint32_t g_espHpMaxOff = 0;   // ShowEntity.m_HpMax
static uint32_t g_espAcIdOff  = 0;   // ShowEntity.m_acId
static uint32_t g_espIdOff    = 0;   // ShowEntity.m_ID (hero id)
static uint32_t g_espLocalOff = 0;   // BattleManager.m_LocalPlayerShow
static uint64_t g_espLocalShow = 0;  // resolved local-player ShowEntity
static uint32_t g_espLfOff   = 0;    // ShowEntity._logicFighter offset

// Camera (world->screen). Projection P is constant; view matrix V changes
// each frame and is read fresh in esp_collect().
static uint64_t g_espProjAddr = 0;
static uint64_t g_espViewAddr = 0;
static float    g_espProj[16];
static int      g_espHaveCam  = 0;
static volatile int g_espCamStale = 0;   // projection no longer matches reality
static int g_espCamBad = 0;              // consecutive bad-self frames
static uint64_t g_camLo = 0, g_camHi = 0; // region that held the camera
static uint64_t g_camLastP = 0;           // last solved projection address

static void mat_mul4(const float* A, const float* B, float* C) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += A[k*4+i] * B[j*4+k];
            C[j*4+i] = s;
        }
}

static int proj_ndc(const float* vp, float x, float y, float z,
                    float* nx, float* ny) {
    float cx = vp[0]*x + vp[4]*y + vp[8]*z  + vp[12];
    float cy = vp[1]*x + vp[5]*y + vp[9]*z  + vp[13];
    float cw = vp[3]*x + vp[7]*y + vp[11]*z + vp[15];
    if (cw <= 1e-4f) return 0;
    *nx = cx / cw; *ny = cy / cw;
    return 1;
}

// Layout cache file: avoids the expensive scans when the daemon restarts but
// the game process is unchanged (same pid).
#define LAYOUT_FILE      "/data/local/tmp/mlesp_layout4.dat"
// Decoded at runtime; see tools/gen_strings.py. Keeping the path out of the
// binary stops `strings` from pointing at the file the new build deletes.
#define LAYOUT_FILE_OLD  S__data_local_tmp_mlesp_layout3_txt()

// On-disk path of <name> as mapped into the target.
static int module_path(const char* name, char* out, size_t cap) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", (int)g_pid);
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    char  line[2048];
    int   found = 0;
    while (fgets(line, sizeof line, f)) {
        if (!strstr(line, name)) continue;
        // A pathname, when present, is the final field in /proc/<pid>/maps.
        // Step over the five fixed columns rather than splitting on spaces,
        // which breaks on variable-width whitespace.
        char* p = line;
        for (int col = 0; col < 5; ++col) {
            while (*p == ' ' || *p == '\t') ++p;
            while (*p && *p != ' ' && *p != '\t') ++p;
        }
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) continue;   // anonymous mapping, no path column
        p[strcspn(p, "\r\n")] = '\0';
        snprintf(out, cap, "%s", p);
        found = 1;
        break;
    }
    return found ? 0 : -1;
}

// Cache key is the game *build*, not the pid. Field offsets only move when the
// app is updated; relaunching MLBB keeps them identical, so keying on pid made
// every restart pay for a full multi-minute rescan.
static void build_tag(char* out, size_t cap) {
    static const char* mods[] = {"liblogic.so", "libil2cpp.so", "libunity.so"};
    char   path[256];
    size_t off = 0;

    out[0] = '\0';
    for (size_t i = 0; i < sizeof mods / sizeof mods[0]; ++i) {
        struct stat st;
        if (module_path(mods[i], path, sizeof path) != 0) continue;
        if (stat(path, &st) != 0) continue;
        int n = snprintf(out + off, cap - off, "%s=%lld.%lld;",
                         mods[i], (long long)st.st_size, (long long)st.st_mtime);
        if (n < 0 || (size_t)n >= cap - off) break;
        off += (size_t)n;
    }
    if (!out[0]) snprintf(out, cap, "unknown");
}

// ---------------------------------------------------------------------------
// Layout cache file.
//
// This file used to be written as plain text, which meant anyone with root
// could run `adb shell cat <layout cache>` and read every
// field offset straight off the device - no reversing required. That undid all
// the work of hiding the strings in the binary.
//
// It is now stored obfuscated with a per-build keystream.
//
// Honesty about the threat model: this is OBFUSCATION, not real cryptography.
// The key lives in this binary, so anyone who seriously reverses mlrd can
// recover it. What it does buy is that the offsets are no longer handed over
// for free by a one-line adb command, and tampering is detected. Real secrecy
// for these offsets requires serving them from a licence-checked server.
// ---------------------------------------------------------------------------

#include "LayoutCrypto.h"
static void save_layout(void) {
    char tag[192];
    build_tag(tag, sizeof tag);

    char text[1024];
    int n = snprintf(text, sizeof text,
                     "%s %llx %x %x %x %x %x %x %x %llx %llx %llx %llx %llx %llx %llx %d",
                     tag,
                     (unsigned long long)g_espKlass, g_espShowOff,
                     g_espCampOff, g_espHpOff, g_espHpMaxOff, g_espAcIdOff, g_espIdOff,
                     g_espLfOff,
                     (unsigned long long)g_espProjAddr, (unsigned long long)g_espViewAddr,
                     (unsigned long long)g_camLo, (unsigned long long)g_camHi,
                     (unsigned long long)g_instLo, (unsigned long long)g_instHi,
                     (unsigned long long)g_espInst, g_espNLists);
    if (n <= 0) return;
    for (int i = 0; i < g_espNLists && i < 16 && n < (int)sizeof text - 24; ++i)
        n += snprintf(text + n, sizeof text - (size_t)n, " %llx %x",
                      (unsigned long long)g_espLists[i], g_espFoffs[i]);
    if (n > 0) layout_write_encrypted(LAYOUT_FILE, text, tag);
}

static int load_layout(void) {
    // Decrypt into memory, then parse the plain text from there. Also clears
    // the old plaintext file if it is still lying around from a previous build.
    char text[2048] = {0};
    char tagForRead[192];
    build_tag(tagForRead, sizeof tagForRead);
    if (layout_read_encrypted(LAYOUT_FILE, text, sizeof text, tagForRead) != 0) {
        remove(LAYOUT_FILE_OLD);
        return 0;
    }
    remove(LAYOUT_FILE_OLD);

    char   tag[192] = {0};
    unsigned long long klass = 0, paddr = 0, vaddr = 0, camLo = 0, camHi = 0;
    unsigned long long instLo = 0, instHi = 0;
    unsigned so = 0, co = 0, ho = 0, hmo = 0, ao = 0, io = 0, lo = 0;
    unsigned long long cachedInst = 0;
    int cachedNLists = 0;
    int n = sscanf(text,
                   "%191s %llx %x %x %x %x %x %x %x %llx %llx %llx %llx %llx %llx %llx %d",
                   tag, &klass, &so, &co, &ho, &hmo, &ao, &io, &lo, &paddr, &vaddr,
                   &camLo, &camHi, &instLo, &instHi, &cachedInst, &cachedNLists);
    if (n < 0) n = 0;

    char cur[192];
    build_tag(cur, sizeof cur);
    // Offsets survive a relaunch; the class pointer survives it too because the
    // game is mapped at a fixed base. A real app update changes the build tag
    // and forces a full rescan.
    if (n < 9 || strcmp(tag, cur) != 0 || !ValidPtr(klass)) return 0;
    g_espKlass       = klass;
    g_espShowOff     = so;
    g_espCampOff     = co;
    g_espHpOff       = ho;
    g_espHpMaxOff    = hmo;
    g_espAcIdOff     = ao;
    g_espIdOff       = io;
    g_espLfOff       = lo;
    g_espLayoutPid   = g_pid;
    g_espLayoutValid = 1;
    if (n >= 12) { g_camLo = camLo; g_camHi = camHi; }
    if (n >= 15) { g_instLo = instLo; g_instHi = instHi; }
    g_cachedInst = 0;
    g_cachedInst = 0;
    g_cachedNLists = 0;
    if (n >= 17 && ValidPtr(cachedInst) && cachedNLists > 0 && cachedNLists <= 16) {
        uint64_t cl[16];
        uint32_t cf[16];
        int got = 0;
        // Walk the " <list> <foff>" pairs that follow the fixed fields, using
        // the end offset sscanf() reports so the cursor actually advances.
        const char* p = text;
        int consumed = 0;
        char tagTok[256];
        // Field 1 is the build tag (text), then 16 numeric fields follow:
        // klass, 7 offsets, 6 pointers, inst, nLists.
        if (sscanf(p, "%255s%n", tagTok, &consumed) == 1 && consumed > 0) {
            p += consumed;
            for (int i = 0; i < 16; ++i) {
                unsigned long long scratch;
                if (sscanf(p, " %llx%n", &scratch, &consumed) != 1 || consumed <= 0) break;
                p += consumed;
            }
        }
        for (int i = 0; i < cachedNLists; ++i) {
            if (sscanf(p, " %llx %x%n", &cl[i], &cf[i], &consumed) != 2 || consumed <= 0) break;
            p += consumed;
            if (!ValidPtr(cl[i])) { got = 0; break; }
            got++;
        }
        if (got == cachedNLists) {
            g_cachedInst = cachedInst;
            g_cachedNLists = cachedNLists;
            memcpy(g_cachedLists, cl, sizeof cl);
            memcpy(g_cachedFoffs, cf, sizeof cf);
        }
    }
    if (n >= 10 && ValidPtr(paddr) && ValidPtr(vaddr)) {
        float P[16];
        if (pread64(g_memfd, P, 64, (off64_t)paddr) == 64 &&
            isfinite(P[0]) && P[0] > 0.3f && P[0] < 12.f &&
            P[11] < -0.95f && P[11] > -1.05f) {
            memcpy(g_espProj, P, sizeof g_espProj);
            g_espProjAddr = paddr;
            g_espViewAddr = vaddr;
            g_espHaveCam  = 1;
            g_camLastP    = paddr;
        }
    }
    fprintf(stderr, "mlrd: loaded cached layout (%s) cam=%d inst=%d\n", cur, g_espHaveCam, g_cachedNLists);
    return 1;
}

// One-shot: re-key an old pid-based cache file onto the build tag, so a layout
// that was already solved does not have to be rediscovered after the change.
static int migrate_layout(const char* from) {
    FILE* f = fopen(from, "r");
    if (!f) {
        fprintf(stderr, "mlrd: cannot open %s\n", from);
        return 1;
    }
    int   pid = 0;
    unsigned long long klass = 0, paddr = 0, vaddr = 0, camLo = 0, camHi = 0;
    unsigned long long instLo = 0, instHi = 0;
    unsigned so = 0, co = 0, ho = 0, hmo = 0, ao = 0, io = 0, lo = 0;
    int n = fscanf(f, "%d %llx %x %x %x %x %x %x %x %llx %llx %llx %llx %llx %llx",
                   &pid, &klass, &so, &co, &ho, &hmo, &ao, &io, &lo, &paddr, &vaddr,
                   &camLo, &camHi, &instLo, &instHi);
    if (n < 9 || !ValidPtr(klass)) {
        fprintf(stderr, "mlrd: %s is not a usable layout\n", from);
        return 1;
    }
    g_espKlass    = klass;
    g_espShowOff  = so;
    g_espCampOff  = co;
    g_espHpOff    = ho;
    g_espHpMaxOff = hmo;
    g_espAcIdOff  = ao;
    g_espIdOff    = io;
    g_espLfOff    = lo;
    g_espProjAddr = paddr;
    g_espViewAddr = vaddr;
    g_camLo       = camLo;
    g_camHi       = camHi;
    g_instLo      = instLo;
    g_instHi      = instHi;
    save_layout();
    char tag[192];
    build_tag(tag, sizeof tag);
    fprintf(stderr, "mlrd: migrated pid %d layout -> %s (%s)\n", pid, LAYOUT_FILE, tag);
    return 0;
}

// Scan the class once for a set of wanted field names, filling offsets.
static void scan_class_fields(uint64_t klass, const char** names, uint32_t* outs, int count) {
    uint8_t pat[8];
    memcpy(pat, &klass, 8);
    if (bm_collect_all(pat, 8) <= 0) return;
    int remaining = count;
    for (int j = 0; j < g_bmCount && remaining > 0; ++j) {
        uint64_t H = g_bmHits[j];
        if (H < 0x18) continue;
        uint64_t row = H - 0x18;
        uint32_t off = 0;
        uint64_t namep = 0;
        if (!rd32(row, &off)) continue;
        if (off > 0x2000) continue;
        if (!rd64(row + 8, &namep)) continue;
        if (!ValidPtr(namep)) continue;
        char nm[64];
        ssize_t n = pread64(g_memfd, nm, sizeof nm - 1, (off64_t)namep);
        if (n <= 0) continue;
        nm[n] = '\0';
        for (int k = 0; k < count; ++k) {
            if (outs[k] == 0 && strcmp(nm, names[k]) == 0) { outs[k] = off; --remaining; }
        }
    }
}
static pthread_mutex_t g_espMu = PTHREAD_MUTEX_INITIALIZER;

// Drop cached discovery so the background thread re-discovers (match ended).
static void esp_reset(void) {
    pthread_mutex_lock(&g_espMu);
    g_espReady  = 0;
    g_espInst   = 0;
    g_espNLists = 0;
    pthread_mutex_unlock(&g_espMu);
}

static int esp_is_ready(void) {
    pthread_mutex_lock(&g_espMu);
    int r = g_espReady;
    pthread_mutex_unlock(&g_espMu);
    return r;
}

// Full discovery into the globals above. Returns 0 on success. Locks only
// when publishing results so frame reads are never blocked by scanning.
// Heavy layout scans run once per game process; re-discovery after a match
// only re-finds the instance (one pass).
static int esp_resolve_layout(void) {
    if (g_espLayoutValid && g_espLayoutPid == g_pid) { g_espLayoutFromCache = 0; return 0; }
    if (!g_skipLayoutCache && load_layout()) { g_espLayoutFromCache = 1; return 0; }

    uint32_t showPlayersOff = 0;
    uint64_t klass = 0;
    if (!bm_field_row(S_m_ShowPlayers(), 13, &showPlayersOff, &klass, NULL, S_BattleManager()))
        return 1;

    uint32_t lfOff = 0;
    uint64_t seKlass = 0;
    if (bm_field_row(S__logicFighter(), 13, &lfOff, &seKlass, NULL, S_ShowEntity())) {
        const char* seNames[] = { S_m_EntityCampType(), S_m_Hp(), S_m_HpMax(), S_m_acId(), S_m_ID() };
        uint32_t    seOuts[5] = { 0, 0, 0, 0, 0 };
        scan_class_fields(seKlass, seNames, seOuts, 5);
        // table offsets for these run 4 bytes low (verified against memory):
        // camp @0xd8, hp @0x1ac, hpMax @0x1b0, acId @0x70, id @0x194
        g_espCampOff  = seOuts[0] ? seOuts[0] + 4 : 0;
        g_espHpOff    = seOuts[1] ? seOuts[1] + 4 : 0;
        g_espHpMaxOff = seOuts[2] ? seOuts[2] + 4 : 0;
        g_espAcIdOff  = seOuts[3] ? seOuts[3] + 4 : 0;
        g_espIdOff    = seOuts[4] ? seOuts[4] + 4 : 0;
        g_espLfOff    = lfOff;
        fprintf(stderr, "mlrd: se fields camp=0x%x hp=0x%x hpmax=0x%x acid=0x%x id=0x%x\n",
                g_espCampOff, g_espHpOff, g_espHpMaxOff, g_espAcIdOff, g_espIdOff);
    }

    pthread_mutex_lock(&g_espMu);
    g_espKlass       = klass;
    g_espShowOff     = showPlayersOff;
    g_espLayoutPid   = g_pid;
    g_espLayoutValid = 1;
    pthread_mutex_unlock(&g_espMu);
    g_espLayoutFromCache = 0;
    g_skipLayoutCache = 0;
    save_layout();
    return 0;
}

// Find and validate the BattleManager instance among the current scan hits.
static int esp_pick_instance(uint64_t klass, uint64_t* outInst,
                             uint64_t* lists, uint32_t* foffs, int* outNLists) {
    uint64_t inst = 0;
    int nLists = 0;
    for (int j = 0; j < g_bmCount && !inst; ++j) {
        uint64_t cand = g_bmHits[j];
        if (cand & 7) continue;
        if (cand > klass - 0x100000 && cand < klass + 0x100000) continue;
        uint64_t ks = 0;
        if (!rd64(cand, &ks) || ks != klass) continue;

        nLists = 0;
        for (uint32_t fo = 0x10; fo <= 0x600 && nLists < 16; fo += 8) {
            uint64_t list = 0, items = 0;
            uint32_t count = 0;
            if (!rd64(cand + fo, &list)) continue;
            if (!bm_valid_list(list, &items, &count)) continue;
            if (count == 0 || !items) continue;
            uint32_t score = 0;
            for (uint32_t i = 0; i < count && i < 12; ++i) {
                uint64_t se = 0;
                if (!rd64(items + 0x20 + 8ull * i, &se)) continue;
                if (!ValidPtr(se)) continue;
                uint64_t probe = 0;
                if (pread64(g_memfd, &probe, 8, (off64_t)se) != 8) continue;
                if (!ValidPtr(probe)) continue;
                ++score;
            }
            if (score > 0) {
                lists[nLists] = list;
                foffs[nLists] = fo;
                ++nLists;
            }
        }
        if (nLists > 0) inst = cand;
    }
    if (!inst) return 0;
    *outInst   = inst;
    *outNLists = nLists;
    return 1;
}

static int esp_discover(void) {
    if (g_memfd < 0 && open_mem() < 0) return 1;

    // Two attempts at most: the second one runs after dropping a stale cache.
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (esp_resolve_layout() != 0) return 1;

        uint64_t klass;
        uint32_t showPlayersOff;
        pthread_mutex_lock(&g_espMu);
        klass          = g_espKlass;
        showPlayersOff = g_espShowOff;
        pthread_mutex_unlock(&g_espMu);
        if (!klass) return 1;

        uint8_t pat[8];
        memcpy(pat, &klass, 8);

        uint64_t inst = 0;
        uint64_t lists[16];
        uint32_t foffs[16];
        int      nLists = 0;

        // Fastest path: the instance and its list heads are stable for a given
        // game build, so re-validate the cached pointers instead of scanning.
        // The instance's first word is the class pointer, which makes this a
        // strong check rather than a guess.
        if (g_cachedInst && g_cachedNLists > 0) {
            uint64_t ks = 0;
            int ok = rd64(g_cachedInst, &ks) && ks == klass;
            for (int L = 0; ok && L < g_cachedNLists; ++L) {
                uint64_t items = 0;
                uint32_t count = 0;
                if (!bm_valid_list(g_cachedLists[L], &items, &count)) ok = 0;
            }
            if (ok) {
                inst = g_cachedInst;
                nLists = g_cachedNLists;
                memcpy(lists, g_cachedLists, sizeof lists);
                memcpy(foffs, g_cachedFoffs, sizeof foffs);
                fprintf(stderr, "mlrd: reused cached instance 0x%llx (%d list(s))\n",
                        (unsigned long long)inst, nLists);
            }
        }

        // Fastest path: only the small region that held the instance before
        // (~128 MB instead of ~1.4 GB).
        if (g_instLo && g_instHi > g_instLo) {
            g_bmCount = 0;
            bm_collect_region(g_instLo, g_instHi, pat, 8);
            esp_pick_instance(klass, &inst, lists, foffs, &nLists);
        }
        // Fall back to a full scan (anonymous rw first) if that missed.
        if (!inst && bm_collect_all(pat, 8) > 0)
            esp_pick_instance(klass, &inst, lists, foffs, &nLists);

        if (inst) {
            // Remember the region so the next discovery is a tiny scan.
            g_instLo = (inst > 0x4000000ull) ? inst - 0x4000000ull : 0;
            g_instHi = inst + 0x4000000ull;

            // Locate the local player: an instance field whose value equals one
            // of the entity pointers. Smallest matching offset wins.
            uint64_t localShow = 0;
            uint32_t localOff  = 0;
            for (uint32_t off = 0x10; off <= 0x2000 && !localShow; off += 8) {
                uint64_t v = 0;
                if (!rd64(inst + off, &v)) break;
                if (!ValidPtr(v)) continue;
                for (int L = 0; L < nLists && !localShow; ++L) {
                    uint64_t items = 0;
                    uint32_t count = 0;
                    if (!bm_valid_list(lists[L], &items, &count)) continue;
                    for (uint32_t i = 0; i < count; ++i) {
                        uint64_t se = 0;
                        if (!rd64(items + 0x20 + 8ull * i, &se)) break;
                        if (se == v) { localShow = v; localOff = off; break; }
                    }
                }
            }

            pthread_mutex_lock(&g_espMu);
            g_espInst   = inst;
            g_espKlass  = klass;
            g_espShowOff = showPlayersOff;
            memcpy(g_espLists, lists, sizeof lists);
            memcpy(g_espFoffs, foffs, sizeof foffs);
            g_espNLists = nLists;
            g_espLocalOff  = localOff;
            g_espLocalShow = localShow;
            g_espReady  = 1;
            pthread_mutex_unlock(&g_espMu);
            save_layout();
            return 0;
        }

        // Miss with a disk-cached layout: the game build probably changed.
        // Drop the cache, skip reloading it, and re-resolve once.
        if (g_espLayoutFromCache) {
            pthread_mutex_lock(&g_espMu);
            g_espLayoutValid = 0;
            pthread_mutex_unlock(&g_espMu);
            g_espLayoutFromCache = 0;
            g_skipLayoutCache = 1;
            continue;
        }
        return 1;
    }
    return 1;
}

// Collect one frame of entity entries into out (capacity cap). Pure read of
// cached state - never triggers discovery. Returns:
//   >= 0 : number of entries
//   -1   : cached instance is stale (caller should esp_reset())
static int esp_collect(MlrdEspEntry* out, int cap) {
    pthread_mutex_lock(&g_espMu);
    if (!g_espReady) {
        pthread_mutex_unlock(&g_espMu);
        return 0;   // still discovering
    }
    // instance still alive?
    uint64_t ks = 0;
    if (pread64(g_memfd, &ks, 8, (off64_t)g_espInst) != 8 || ks != g_espKlass) {
        pthread_mutex_unlock(&g_espMu);
        return -1;  // match ended
    }

    int n = 0;
    if (g_espLocalOff) rd64(g_espInst + g_espLocalOff, &g_espLocalShow);

    // world->clip matrix for this frame (view changes, projection constant)
    float VP[16];
    int haveVP = 0;
    if (g_espHaveCam) {
        float V[16];
        if (pread64(g_memfd, V, 64, (off64_t)g_espViewAddr) == 64) {
            mat_mul4(g_espProj, V, VP);
            haveVP = 1;
        }
    }

    for (int L = 0; L < g_espNLists && n < cap; ++L) {
        uint64_t items = 0;
        uint32_t count = 0;
        if (!bm_valid_list(g_espLists[L], &items, &count)) continue;
        if (count > 20) continue;
        uint32_t tag = 0;
        if (g_espFoffs[L] == g_espShowOff)          tag = 1;
        else if (g_espFoffs[L] == g_espShowOff + 8) tag = 2;
        for (uint32_t i = 0; i < count && n < cap; ++i) {
            uint64_t se = 0;
            if (!rd64(items + 0x20 + 8ull * i, &se)) continue;
            if (!ValidPtr(se)) continue;
            float xyz[3] = {0, 0, 0};
            if (pread64(g_memfd, xyz, 12, (off64_t)(se + ESP_POS_OFF)) != 12) continue;
            if (xyz[0] < -200.0f || xyz[0] > 200.0f) continue;
            if (xyz[1] < -200.0f || xyz[1] > 200.0f) continue;
            if (xyz[2] < -200.0f || xyz[2] > 200.0f) continue;
            out[n].tag        = tag;
            out[n].index      = i;
            out[n].showEntity = se;
            out[n].x          = xyz[0];
            out[n].y          = xyz[1];
            out[n].z          = xyz[2];
            out[n].camp       = 0;
            out[n].hp         = 0;
            out[n].hpMax      = 0;
            out[n].actorId    = 0;
            out[n].heroId     = 0;
            out[n].ndc_x      = 0;
            out[n].ndc_y      = 0;
            out[n].onscreen   = 0;
            out[n].depth      = 0;
            if (g_espCampOff)  pread64(g_memfd, &out[n].camp,  4, (off64_t)(se + g_espCampOff));
            if (g_espHpOff)    pread64(g_memfd, &out[n].hp,    4, (off64_t)(se + g_espHpOff));
            if (g_espHpMaxOff) pread64(g_memfd, &out[n].hpMax, 4, (off64_t)(se + g_espHpMaxOff));
            if (g_espAcIdOff)  pread64(g_memfd, &out[n].actorId, 4, (off64_t)(se + g_espAcIdOff));
            if (g_espIdOff)    pread64(g_memfd, &out[n].heroId,  4, (off64_t)(se + g_espIdOff));
            out[n].flags = (g_espLocalShow && se == g_espLocalShow) ? 1u : 0u;
            if (haveVP) {
                float nx, ny;
                if (proj_ndc(VP, xyz[0], xyz[1], xyz[2], &nx, &ny)) {
                    out[n].ndc_x    = nx;
                    out[n].ndc_y    = ny;
                    out[n].onscreen = (nx > -1.3f && nx < 1.3f &&
                                       ny > -1.3f && ny < 1.3f) ? 1u : 2u;
                    out[n].depth    = VP[3]*xyz[0] + VP[7]*xyz[1] + VP[11]*xyz[2] + VP[15];
                } else {
                    out[n].onscreen = 0;
                }
                // local player must project near screen center; only after
                // many consecutive bad frames is the camera deemed stale
                // (looser than the solver's accept test, to avoid flapping)
                if (out[n].flags & 1) {
                    int bad = (out[n].onscreen == 0) ||
                              fabsf(out[n].ndc_x) > 1.3f || fabsf(out[n].ndc_y) > 1.3f;
                    if (bad) { if (++g_espCamBad >= 60) g_espCamStale = 1; }
                    else g_espCamBad = 0;
                }
            }
            ++n;
        }
    }
    pthread_mutex_unlock(&g_espMu);
    return n;
}

// Switching target process invalidates every address we cached: the instance,
// the layout, the camera and the region windows all belong to the old mapping.
// Without this a relaunched game leaves the daemon reading a dead pid forever.
static void esp_switch_pid(pid_t p) {
    if (p == g_pid) return;
    g_pid = p;
    open_mem();
    esp_reset();
    g_espLayoutValid = 0;
    g_espLayoutFromCache = 0;
    g_skipLayoutCache = 0;
    g_espHaveCam = 0;
    g_espCamStale = 0;
    g_espCamBad = 0;
    g_instLo = g_instHi = 0;
    g_cachedInst = 0;
    g_cachedNLists = 0;
    g_camLo = g_camHi = 0;
    g_camLastP = 0;
    fprintf(stderr, "mlrd: target pid -> %d (caches cleared)\n", (int)g_pid);
}

// Poll for a relaunch of --name. Returns 1 when the target changed.
static int esp_reattach(void) {
    if (!g_procName[0]) return 0;
    if (g_pid) {
        char p[64];
        snprintf(p, sizeof p, "/proc/%d", (int)g_pid);
        if (access(p, F_OK) == 0) return 0;   // still alive
    }
    pid_t fresh = find_pid(g_procName);
    if (!fresh || fresh == g_pid) return 0;
    fprintf(stderr, "mlrd: target gone, waiting for '%s'\n", g_procName);
    esp_switch_pid(fresh);
    return 1;
}

// Background discovery thread: retry every 10s until a live match instance
// is found; after a match ends (esp_reset) it re-discovers automatically.
static void* esp_discovery_thread(void* arg) {
    (void)arg;
    for (;;) {
        esp_reattach();
        if (g_pid && !g_espReady) {
            if (esp_discover() == 0)
                fprintf(stderr, "mlrd: esp discovery ok (inst 0x%llx, %d list(s))\n",
                        (unsigned long long)g_espInst, g_espNLists);
        }
        if (g_pid && g_espReady) {
            if (g_espCamStale && g_espHaveCam) {
                fprintf(stderr, "mlrd: camera stale, re-solving\n");
                g_espHaveCam = 0;
            }
            g_espCamStale = 0;
            if (!g_espHaveCam) {
                if (cam_solve() == 0) {
                    fprintf(stderr, "mlrd: camera solved proj=0x%llx view=0x%llx\n",
                            (unsigned long long)g_espProjAddr,
                            (unsigned long long)g_espViewAddr);
                    save_layout();
                }
            }
        }
        sleep(10);
    }
    return NULL;
}

// --esp : discovery + live position stream. Prints CSV lines:
//   POS <ms> <list P|M> <idx> <x> <y> <z>
// Walks both m_ShowPlayers (+0x70) and m_ShowMonsters (+0x78) style lists,
// resolved live via slot-scan. Position = Vector3 at ShowEntity+ESP_POS_OFF.
static int esp_loop(int intervalMs, int iterations) {
    if (!g_pid) {
        fprintf(stderr, "mlrd: --esp requires --name <process> first\n");
        return 1;
    }
    if (g_memfd < 0 && open_mem() < 0) {
        fprintf(stderr, "mlrd: cannot open /proc/%d/mem: %s\n", g_pid, strerror(errno));
        return 1;
    }

    if (esp_discover() != 0) {
        fprintf(stderr, "esp: discovery failed (in a match? game loaded?)\n");
        return 1;
    }
    fprintf(stderr, "esp: instance 0x%llx, %d list(s):",
            (unsigned long long)g_espInst, g_espNLists);
    for (int L = 0; L < g_espNLists; ++L)
        fprintf(stderr, " +0x%x", g_espFoffs[L]);
    fprintf(stderr, "\n");

    uint64_t ts0ms = 0;
    {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        ts0ms = (uint64_t)t.tv_sec * 1000ull + (uint64_t)t.tv_nsec / 1000000ull;
    }

    MlrdEspEntry ents[64];
    for (int it = 0; iterations <= 0 || it < iterations; ++it) {
        uint64_t ms = 0;
        {
            struct timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            ms = (uint64_t)t.tv_sec * 1000ull + (uint64_t)t.tv_nsec / 1000000ull - ts0ms;
        }

        int n = esp_collect(ents, 64);
        if (n < 0) {
            esp_reset();
            continue;
        }
        for (int i = 0; i < n; ++i) {
            char tag[8];
            if (ents[i].tag == 1)      snprintf(tag, sizeof tag, "P");
            else if (ents[i].tag == 2) snprintf(tag, sizeof tag, "M");
            else                       snprintf(tag, sizeof tag, "L");
            printf("POS %llu %s %u %.2f %.2f %.2f\n",
                   (unsigned long long)ms, tag, ents[i].index,
                   ents[i].x, ents[i].y, ents[i].z);
        }
        fflush(stdout);
        usleep((useconds_t)intervalMs * 1000);
    }
    return 0;
}

// --cam : resolve the active Camera instance + matrix field offsets for
// world->screen projection. Prints:
//   CAM instance=0x... wtcmat=0x... projmat=0x... width=0x... height=0x...
// Uses the field-table row resolver: "main" is a static on UnityEngine.Camera,
// but static-field storage is layout-dependent, so instead we find Camera
// instances by klass-name and locate matrices by their distinctive float
// patterns (unity matrices contain known constants after normalization).
static int cam_find(void) {
    if (!g_pid) {
        fprintf(stderr, "cam: --cam requires --name <process> first\n");
        return 1;
    }
    if (g_memfd < 0 && open_mem() < 0) {
        fprintf(stderr, "cam: cannot open /proc/%d/mem: %s\n", g_pid, strerror(errno));
        return 1;
    }

    // Camera instances: klass named "Camera" with namespace "UnityEngine".
    // Reuse the string-scan machinery.
    if (bm_collect_all("UnityEngine.Camera", 18) <= 0) {
        // fallback: scan for the class name alone
        if (bm_collect_all("Camera", 6) <= 0) {
            fprintf(stderr, "cam: no Camera strings\n");
            return 1;
        }
    }
    uint64_t camStrs[64];
    int      nCam = 0;
    size_t   slen = 18;
    for (int i = 0; i < g_bmCount && nCam < 64; ++i) {
        uint8_t nb = 1;
        if (pread64(g_memfd, &nb, 1, (off64_t)(g_bmHits[i] + slen)) == 1 && nb == 0)
            camStrs[nCam++] = g_bmHits[i];
    }
    if (!nCam) {  // retry with plain "Camera" length
        bm_collect_all("Camera", 6);
        slen = 6;
        for (int i = 0; i < g_bmCount && nCam < 64; ++i) {
            uint8_t nb = 1;
            if (pread64(g_memfd, &nb, 1, (off64_t)(g_bmHits[i] + slen)) == 1 && nb == 0)
                camStrs[nCam++] = g_bmHits[i];
        }
    }
    fprintf(stderr, "cam: %d 'Camera' name string(s)\n", nCam);
    if (!nCam) return 1;

    // For each string, find structs pointing at it (klass candidates), then
    // for each klass find instances, then probe instances for matrix-shaped
    // 4x4 float blocks (identity-ish after normalization, or with the
    // telltale [3][3]=1.0 last element and translation row).
    for (int i = 0; i < nCam; ++i) {
        uint8_t pat[8];
        memcpy(pat, &camStrs[i], 8);
        if (bm_collect_all(pat, 8) <= 0) continue;
        for (int j = 0; j < g_bmCount; ++j) {
            uint64_t kptrSlot = g_bmHits[j];
            uint64_t klass = (kptrSlot >= 0x10) ? kptrSlot - 0x10 : 0;
            if (!ValidPtr(klass)) continue;

            // instances of this klass
            uint8_t kpat[8];
            memcpy(kpat, &klass, 8);
            if (bm_collect_all(kpat, 8) <= 0) continue;
            for (int k = 0; k < g_bmCount; ++k) {
                uint64_t inst = g_bmHits[k];
                if (inst & 7) continue;
                if (inst > klass - 0x10000 && inst < klass + 0x10000) continue;

                // probe for a 4x4 float block that looks like a projection
                // matrix: element [3][3] in (0.2..1.0) range and [0][0] in
                // (0.5..3.0) - perspective matrices always satisfy this.
                float blk[16];
                for (uint32_t off = 0x18; off <= 0x100; off += 4) {
                    if (pread64(g_memfd, blk, 64, (off64_t)(inst + off)) != 64) break;
                    if (blk[0]  < 0.5f || blk[0]  > 3.0f) continue;   // [0][0]
                    if (blk[5]  < 0.5f || blk[5]  > 3.0f) continue;   // [1][1]
                    if (blk[10] < -1.5f || blk[10] > 1.5f) continue;  // [2][2]
                    if (blk[15] < 0.0f || blk[15] > 1.0f) continue;   // [3][3]
                    printf("CAM instance=0x%llx projat=0x%x\n",
                           (unsigned long long)inst, off);
                    fflush(stdout);
                    return 0;
                }
            }
        }
    }
    fprintf(stderr, "cam: no camera instance with matrix found\n");
    return 1;
}

// --vp : locate a world->clip projection matrix using known entity world
// positions. For a candidate float[16] M (Unity layout m[row+col*4]):
//   clip = (m0..3).p, (m4..7).p, (m8..11).p, (m12..15).p
//   ndc  = clip.xy / clip.w
// A real VP matrix maps several known ground points into a bounded screen
// box with positive w. Random float blocks almost never do this for 2+ points.
static int vp_hunt(void) {
    if (!g_pid) { fprintf(stderr, "vp: --vp requires --name <process> first\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) {
        fprintf(stderr, "vp: cannot open /proc/%d/mem: %s\n", g_pid, strerror(errno));
        return 1;
    }
    if (esp_discover() != 0) { fprintf(stderr, "vp: esp discovery failed\n"); return 1; }

    MlrdEspEntry ents[64];
    int n = esp_collect(ents, 64);
    if (n < 2) { fprintf(stderr, "vp: need >=2 entities (in a match?)\n"); return 1; }

    float pts[16][3];
    int   np = 0;
    for (int i = 0; i < n && np < 16; ++i) {
        if (ents[i].x == 0.0f && ents[i].z == 0.0f) continue;
        int dup = 0;
        for (int k = 0; k < np; ++k) {
            float dx = pts[k][0] - ents[i].x, dz = pts[k][2] - ents[i].z;
            if (dx*dx + dz*dz < 4.0f) { dup = 1; break; }   // >= 2 units apart
        }
        if (dup) continue;
        pts[np][0] = ents[i].x; pts[np][1] = ents[i].y; pts[np][2] = ents[i].z;
        ++np;
    }
    if (np < 3) {
        fprintf(stderr, "vp: only %d spread point(s) - need >=3. Move around so\n", np);
        fprintf(stderr, "    more units (hero + minions/creeps) are on the map, then retry.\n");
        for (int i = 0; i < np; ++i)
            fprintf(stderr, "vp:   (%.2f, %.2f, %.2f)\n", pts[i][0], pts[i][1], pts[i][2]);
        return 1;
    }
    fprintf(stderr, "vp: using %d known world point(s):\n", np);
    for (int i = 0; i < np; ++i)
        fprintf(stderr, "vp:   (%.2f, %.2f, %.2f)\n", pts[i][0], pts[i][1], pts[i][2]);

    // Self anchor: the camera follows us, so our hero projects near the
    // screen center. A genuine VP matrix must satisfy this.
    float selfPt[3] = {0, 0, 0};
    int   haveSelf = 0;
    for (int i = 0; i < n; ++i) {
        if (ents[i].flags & 1) {
            selfPt[0] = ents[i].x; selfPt[1] = ents[i].y; selfPt[2] = ents[i].z;
            haveSelf = 1;
            break;
        }
    }
    fprintf(stderr, "vp: self anchor %s (%.2f, %.2f)\n",
            haveSelf ? "found" : "MISSING", selfPt[0], selfPt[2]);

    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* mf = fopen(path, "r");
    if (!mf) { fprintf(stderr, "vp: cannot open maps\n"); return 1; }

    const size_t CHUNK = 1u << 20;
    uint8_t* buf = (uint8_t*)malloc(CHUNK + 64);
    if (!buf) { fclose(mf); return 1; }

    char line[2048];
    int  hits = 0;
    uint64_t scanned = 0;
    while (fgets(line, sizeof line, mf) && hits < 16) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r' || perms[2] == 'x') continue;   // readable, non-exec
        if (e - s < 0x10000) continue;
        // matrices live in writable heap/anon memory, not file mappings
        if (perms[1] != 'w') continue;
        if (strstr(line, "/")) continue;

        for (uint64_t off = s; off + 64 <= e && hits < 16;) {
            size_t want = (size_t)(e - off);
            if (want > CHUNK) want = CHUNK;
            ssize_t got = pread64(g_memfd, buf, want + 60, (off64_t)off);
            if (got < 64) break;
            size_t lim = (size_t)got - 64;
            if (lim > want) lim = want;
            scanned += (uint64_t)lim;

            for (size_t p = 0; p < lim; p += 4) {
                // cheap, high-selectivity pre-filter: a camera looking down
                // at the map has a strong Y component in the w-row (m[13]).
                float c13;
                memcpy(&c13, buf + p + 52, 4);
                if (!(fabsf(c13) > 0.3f)) continue;

                float m[16];
                memcpy(m, buf + p, 64);

                int bad = 0;
                for (int k = 0; k < 16; ++k)
                    if (!isfinite(m[k]) || fabsf(m[k]) > 1e5f) { bad = 1; break; }
                if (bad) continue;

                float wl = sqrtf(m[12]*m[12] + m[13]*m[13] + m[14]*m[14]);
                if (wl < 0.6f || wl > 1.5f) continue;
                float xl = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]);
                float yl = sqrtf(m[4]*m[4] + m[5]*m[5] + m[6]*m[6]);
                if (xl < 0.2f || yl < 0.2f) continue;
                if (xl > yl*2.5f || yl > xl*2.5f) continue;

                int inside = 0, wok = 0;
                float ndcx[16], ndcy[16];
                for (int i = 0; i < np; ++i) {
                    float x = pts[i][0], y = pts[i][1], z = pts[i][2];
                    float w = m[12]*x + m[13]*y + m[14]*z + m[15];
                    if (w <= 1e-3f) { ndcx[i] = ndcy[i] = 999.0f; continue; }
                    wok++;
                    ndcx[i] = (m[0]*x + m[1]*y + m[2]*z + m[3]) / w;
                    ndcy[i] = (m[4]*x + m[5]*y + m[6]*z + m[7]) / w;
                    if (fabsf(ndcx[i]) <= 1.0f && fabsf(ndcy[i]) <= 1.0f) inside++;
                }
                int need = np >= 3 ? np - 1 : 2;
                if (inside < need || wok < need) continue;

                // self must project near the screen center
                if (haveSelf) {
                    float w = m[12]*selfPt[0] + m[13]*selfPt[1] + m[14]*selfPt[2] + m[15];
                    if (w <= 1e-3f) continue;
                    float sx = (m[0]*selfPt[0] + m[1]*selfPt[1] + m[2]*selfPt[2] + m[3]) / w;
                    float sy = (m[4]*selfPt[0] + m[5]*selfPt[1] + m[6]*selfPt[2] + m[7]) / w;
                    if (fabsf(sx) > 0.55f || fabsf(sy) > 0.55f) continue;
                }

                float maxsep = 0.0f;
                for (int a = 0; a < np; ++a) {
                    if (ndcx[a] > 900.0f) continue;
                    for (int b = a + 1; b < np; ++b) {
                        if (ndcx[b] > 900.0f) continue;
                        float dx = ndcx[a]-ndcx[b], dy = ndcy[a]-ndcy[b];
                        float d = dx*dx + dy*dy;
                        if (d > maxsep) maxsep = d;
                    }
                }
                if (maxsep < 0.0025f) continue;

                fprintf(stderr, "vp: cand 0x%" PRIx64 " inside=%d/%d wrow=%.3f sep=%.3f m15=%.2f\n",
                        off + p, inside, np, wl, sqrtf(maxsep), m[15]);
                if (hits < 8) {
                    fprintf(stderr, "vp:   [");
                    for (int k = 0; k < 16; ++k) fprintf(stderr, " %.3f", m[k]);
                    fprintf(stderr, " ]\n");
                }
                ++hits;
            }
            off += lim ? lim : want;   // always make progress (lim can be 0 on fault)
        }
        fprintf(stderr, "vp: scanned %" PRIu64 " MB, %d cand\r", scanned >> 20, hits);
        fflush(stderr);
    }
    fclose(mf);
    free(buf);
    fprintf(stderr, "vp: %d candidate(s)\n", hits);
    return 0;
}

// --lists : dump every list-shaped field on the BattleManager instance, with
// counts and a few sample entity positions. Diagnoses where entities live
// (m_ShowPlayers vs m_ShowMonsters vs dictionaries).
static int list_dump(void) {
    if (!g_pid) { fprintf(stderr, "lists: --lists requires --name <process>\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) { fprintf(stderr, "lists: no mem access\n"); return 1; }
    if (esp_discover() != 0) { fprintf(stderr, "lists: discovery failed (match?)\n"); return 1; }

    fprintf(stderr, "lists: instance=0x%llx klass=0x%llx\n",
            (unsigned long long)g_espInst, (unsigned long long)g_espKlass);

    for (uint32_t fo = 0x10; fo <= 0x1000; fo += 8) {
        uint64_t list = 0, items = 0;
        uint32_t count = 0;
        if (!rd64(g_espInst + fo, &list)) break;
        if (!ValidPtr(list)) continue;
        if (!bm_valid_list(list, &items, &count)) continue;

        // element class name (first qword of items array data = klass of array?
        // actually the array's elements are object pointers; read [0])
        fprintf(stderr, "lists: +0x%x count=%u items=0x%llx\n",
                fo, count, (unsigned long long)items);
        for (uint32_t i = 0; i < count && i < 6; ++i) {
            uint64_t se = 0;
            if (!rd64(items + 0x20 + 8ull * i, &se)) continue;
            if (!ValidPtr(se)) { fprintf(stderr, "        [%u] bad ptr\n", i); continue; }
            float xyz[3] = {999,999,999};
            pread64(g_memfd, xyz, 12, (off64_t)(se + ESP_POS_OFF));
            fprintf(stderr, "        [%u] se=0x%llx pos=(%.2f, %.2f, %.2f)\n",
                    i, (unsigned long long)se, xyz[0], xyz[1], xyz[2]);
        }
    }
    return 0;
}

// --fields <seedField> : dump every field of the class that owns <seedField>.
// Field rows are 32 bytes {u32 off, u32 token, char* name, type*, klass*};
// scanning for the klass pointer enumerates all rows belonging to that class.
static int field_dump(const char* seed) {
    if (!g_pid) { fprintf(stderr, "fields: requires --name <process>\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) { fprintf(stderr, "fields: no mem access\n"); return 1; }

    uint32_t seedOff = 0;
    uint64_t klass = 0;
    if (!bm_field_row(seed, strlen(seed), &seedOff, &klass, NULL, NULL)) {
        fprintf(stderr, "fields: seed '%s' not found\n", seed);
        return 1;
    }
    fprintf(stderr, "fields: seed '%s' off=0x%x klass=0x%llx\n",
            seed, seedOff, (unsigned long long)klass);

    uint8_t pat[8];
    memcpy(pat, &klass, 8);
    if (bm_collect_all(pat, 8) <= 0) { fprintf(stderr, "fields: no klass refs\n"); return 1; }
    fprintf(stderr, "fields: %d klass ref(s), extracting rows...\n", g_bmCount);

    uint64_t seenName[512];
    int      nseen = 0;
    int      printed = 0;
    for (int j = 0; j < g_bmCount; ++j) {
        uint64_t H = g_bmHits[j];
        if (H < 0x18) continue;
        uint64_t row = H - 0x18;
        uint32_t off = 0;
        uint64_t namep = 0;
        if (!rd32(row, &off)) continue;
        if (off > 0x2000) continue;                 // sane field offset
        if (!rd64(row + 8, &namep)) continue;
        if (!ValidPtr(namep)) continue;

        int dup = 0;
        for (int k = 0; k < nseen; ++k) if (seenName[k] == namep) { dup = 1; break; }
        if (dup) continue;
        if (nseen < 512) seenName[nseen++] = namep;

        char nm[80];
        ssize_t n = pread64(g_memfd, nm, sizeof nm - 1, (off64_t)namep);
        if (n <= 0) continue;
        nm[n] = '\0';
        int printable = 1;
        for (ssize_t k = 0; k < n; ++k) {
            unsigned char c = (unsigned char)nm[k];
            if (c == 0) break;
            if (c < 0x20 || c > 0x7E) { printable = 0; break; }
        }
        if (!printable) continue;

        fprintf(stderr, "  +0x%-4x %s\n", off, nm);
        ++printed;
    }
    fprintf(stderr, "fields: %d unique field(s)\n", printed);
    return 0;
}

// --local : find the BattleManager field that points at the local player's
// ShowEntity. We already have the 10 entity addresses, so any instance field
// whose value equals one of them identifies the local player.
static int local_probe(void) {
    if (!g_pid) { fprintf(stderr, "local: requires --name <process>\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) { fprintf(stderr, "local: no mem access\n"); return 1; }
    if (esp_discover() != 0) { fprintf(stderr, "local: discovery failed (match?)\n"); return 1; }

    MlrdEspEntry ents[64];
    int n = esp_collect(ents, 64);
    if (n <= 0) { fprintf(stderr, "local: no entities (in a match?)\n"); return 1; }

    fprintf(stderr, "local: %d entities, instance=0x%llx\n",
            n, (unsigned long long)g_espInst);

    int found = 0;
    for (uint32_t off = 0; off <= 0x2000; off += 8) {
        uint64_t v = 0;
        if (!rd64(g_espInst + off, &v)) break;
        if (!ValidPtr(v)) continue;
        for (int i = 0; i < n; ++i) {
            if (v == ents[i].showEntity) {
                printf("LOCAL +0x%x -> ents[%d] listIdx=%u pos=(%.2f,%.2f) show=0x%llx\n",
                       off, i, ents[i].index, ents[i].x, ents[i].z,
                       (unsigned long long)v);
                found = 1;
            }
        }
    }
    if (!found) fprintf(stderr, "local: no instance field matched an entity pointer\n");
    return 0;
}

// --findxy <hexaddr> <len> : scan an object for float pairs/triples that look
// like on-screen pixel coordinates (0..4000, 0..2000). Used to locate a cached
// HUD/head screen position on ShowEntity so on-screen boxes can be exact.
static int findxy(uint64_t base, size_t len) {
    if (!g_pid) { fprintf(stderr, "findxy: requires --name <process>\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) { fprintf(stderr, "findxy: no mem\n"); return 1; }
    if (len == 0 || len > (16u << 20)) len = 0x1000;

    uint8_t* buf = (uint8_t*)malloc(len);
    if (!buf) return 1;
    ssize_t got = pread64(g_memfd, buf, len, (off64_t)base);
    if (got <= 8) { free(buf); fprintf(stderr, "findxy: read failed\n"); return 1; }

    printf("findxy: base=0x%llx len=0x%zx\n", (unsigned long long)base, (size_t)got);
    for (ssize_t off = 0; off + 8 <= got; off += 4) {
        float a, b;
        memcpy(&a, buf + off, 4);
        memcpy(&b, buf + off + 4, 4);
        if (!isfinite(a) || !isfinite(b)) continue;
        if (a < 0 || a > 4000 || b < 0 || b > 2000) continue;
        if (a < 1.0f || b < 1.0f) continue;
        // print pair + a possible third float (Vector3-ish)
        float c = 0;
        if (off + 12 <= got) memcpy(&c, buf + off + 8, 4);
        printf("+0x%04zx  (%.1f, %.1f, %.2f)\n", (size_t)off, a, b, c);
    }
    free(buf);
    return 0;
}

// --projscan : find Unity perspective projection matrices by their distinct
// fingerprint. Column-major float[16]: [0]=f/aspect, [5]=f, [10]=A, [14]=B,
// [11]=-1, [15]=0, everything else ~0. Prints address + values so we can then
// look for the view matrix (and VP) stored nearby in the same camera struct.
static int proj_scan(void) {
    if (!g_pid) { fprintf(stderr, "proj: requires --name <process>\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) { fprintf(stderr, "proj: no mem\n"); return 1; }

    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* mf = fopen(path, "r");
    if (!mf) { fprintf(stderr, "proj: no maps\n"); return 1; }

    const size_t CHUNK = 1u << 20;
    uint8_t* buf = (uint8_t*)malloc(CHUNK + 64);
    if (!buf) { fclose(mf); return 1; }

    char line[2048];
    int  hits = 0;
    while (fgets(line, sizeof line, mf) && hits < 40) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r' || perms[2] == 'x') continue;
        if (e - s < 0x10000) continue;

        for (uint64_t off = s; off + 64 <= e && hits < 40;) {
            size_t want = (size_t)(e - off);
            if (want > CHUNK) want = CHUNK;
            ssize_t got = pread64(g_memfd, buf, want + 60, (off64_t)off);
            if (got < 64) break;
            size_t lim = (size_t)got - 64;
            if (lim > want) lim = want;

            for (size_t p = 0; p < lim; p += 4) {
                float m[16];
                memcpy(m, buf + p, 64);

                int bad = 0;
                for (int k = 0; k < 16; ++k) if (!isfinite(m[k])) { bad = 1; break; }
                if (bad) continue;

                if (m[11] > -0.95f || m[11] < -1.05f) continue;   // perspective -1
                if (fabsf(m[15]) > 0.05f) continue;
                if (fabsf(m[1]) > 0.02f || fabsf(m[2]) > 0.02f || fabsf(m[3]) > 0.02f) continue;
                if (fabsf(m[4]) > 0.02f || fabsf(m[6]) > 0.02f || fabsf(m[7]) > 0.02f) continue;
                if (fabsf(m[8]) > 0.02f || fabsf(m[9]) > 0.02f) continue;
                if (fabsf(m[12]) > 0.02f || fabsf(m[13]) > 0.02f) continue;
                if (m[0] < 0.3f || m[0] > 12.f) continue;
                if (m[5] < 0.3f || m[5] > 12.f) continue;
                if (m[10] < -6.f || m[10] > 1.f) continue;

                fprintf(stderr, "proj: cand 0x%" PRIx64
                        " f/aspect=%.3f f=%.3f A=%.3f B=%.2f\n",
                        off + p, m[0], m[5], m[10], m[14]);
                if (hits < 12) {
                    uint8_t nb[0xE0];
                    uint64_t start = (off + p >= 0x60) ? (off + p - 0x60) : 0;
                    if (pread64(g_memfd, nb, sizeof nb, (off64_t)start) == (ssize_t)sizeof nb) {
                        for (int r = 0; r < 0xE0; r += 16) {
                            fprintf(stderr, "proj:   %lld:",
                                    (long long)((int64_t)(start + r) - (int64_t)(off + p)));
                            for (int k = 0; k < 16; ++k) fprintf(stderr, " %02X", nb[r + k]);
                            fprintf(stderr, "\n");
                        }
                    }
                }
                ++hits;
            }
            off += lim ? lim : want;
        }
    }
    fclose(mf);
    free(buf);
    fprintf(stderr, "proj: %d candidate(s)\n", hits);
    return 0;
}

// Scan [s,e) for a projection+view pair validated by self-near-center.
// Returns 1 and fills the camera globals on success; records the region.
static int cam_try_region(uint64_t s, uint64_t e, MlrdEspEntry* ents, int n,
                          const float* selfPt, int haveSelf, int* diagHits) {
    const size_t CHUNK = 1u << 20;
    static uint8_t* buf = NULL;
    if (!buf) { buf = (uint8_t*)malloc(CHUNK + 64); if (!buf) return 0; }

    for (uint64_t off = s; off + 64 <= e;) {
        size_t want = (size_t)(e - off);
        if (want > CHUNK) want = CHUNK;
        ssize_t got = pread64(g_memfd, buf, want + 60, (off64_t)off);
        if (got < 64) break;
        size_t lim = (size_t)got - 64;
        if (lim > want) lim = want;

        for (size_t p = 0; p < lim; p += 4) {
            float P[16];
            memcpy(P, buf + p, 64);
            int bad = 0;
            for (int k = 0; k < 16; ++k) if (!isfinite(P[k])) { bad = 1; break; }
            if (bad) continue;
            if (P[11] > -0.95f || P[11] < -1.05f) continue;
            if (fabsf(P[15]) > 0.05f) continue;
            if (fabsf(P[1])>0.02f||fabsf(P[2])>0.02f||fabsf(P[3])>0.02f) continue;
            if (fabsf(P[4])>0.02f||fabsf(P[6])>0.02f||fabsf(P[7])>0.02f) continue;
            if (fabsf(P[8])>0.02f||fabsf(P[9])>0.02f||fabsf(P[12])>0.02f||fabsf(P[13])>0.02f) continue;
            if (P[0] < 0.3f || P[0] > 12.f || P[5] < 0.3f || P[5] > 12.f) continue;
            if (P[10] < -6.f || P[10] > 1.f) continue;

            uint64_t paddr = off + p;
            if (paddr < 64) continue;
            float V[16];
            if (pread64(g_memfd, V, 64, (off64_t)(paddr - 64)) != 64) continue;
            bad = 0;
            for (int k = 0; k < 16; ++k) if (!isfinite(V[k])) { bad = 1; break; }
            if (bad) continue;
            if (fabsf(V[3])>0.05f||fabsf(V[7])>0.05f||fabsf(V[11])>0.05f) continue;
            if (fabsf(V[15]-1.f)>0.05f) continue;
            float l0 = sqrtf(V[0]*V[0]+V[1]*V[1]+V[2]*V[2]);
            float l1 = sqrtf(V[4]*V[4]+V[5]*V[5]+V[6]*V[6]);
            float l2 = sqrtf(V[8]*V[8]+V[9]*V[9]+V[10]*V[10]);
            if (fabsf(l0-1)>0.25f||fabsf(l1-1)>0.25f||fabsf(l2-1)>0.25f) continue;

            float VP[16];
            mat_mul4(P, V, VP);

            if (haveSelf) {
                float nx, ny;
                if (!proj_ndc(VP, selfPt[0], selfPt[1], selfPt[2], &nx, &ny)) continue;
                if (fabsf(nx) > 0.9f || fabsf(ny) > 0.9f) continue;
                if (diagHits && *diagHits < 6) {
                    fprintf(stderr, "cam: cand P=0x%" PRIx64 " self_ndc=(%.2f,%.2f)\n",
                            paddr, nx, ny);
                    (*diagHits)++;
                }
            }
            int inside = 0;
            for (int i = 0; i < n; ++i) {
                float nx, ny;
                if (proj_ndc(VP, ents[i].x, ents[i].y, ents[i].z, &nx, &ny) &&
                    fabsf(nx) <= 1.1f && fabsf(ny) <= 1.1f) ++inside;
            }
            // Self-near-center is the real gate; requiring extra on-screen
            // entities fails when only your hero + one enemy are visible.
            if (inside < 1) continue;

            g_espProjAddr = paddr;
            g_espViewAddr = paddr - 64;
            memcpy(g_espProj, P, sizeof g_espProj);
            g_espHaveCam  = 1;
            g_espCamBad   = 0;
            g_camLo = s; g_camHi = e;
            g_camLastP = paddr;
            fprintf(stderr, "cam: SOLVED P=0x%" PRIx64 " V=0x%" PRIx64
                    " inside=%d/%d region=0x%" PRIx64 "-0x%" PRIx64 "\n",
                    paddr, paddr-64, inside, n, s, e);
            return 1;
        }
        off += lim ? lim : want;
    }
    return 0;
}

// Solve the camera: find a projection matrix (fingerprint scan), take the
// view matrix stored 64 bytes before it, build VP = P*V, and verify that the
// local player projects near screen center. Re-scans the cached region first,
// then does a full scan if that misses.
static int cam_solve(void) {
    if (!g_pid) { fprintf(stderr, "cam: requires --name\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) return 1;
    if (!esp_is_ready() && esp_discover() != 0) {
        fprintf(stderr, "cam: discovery failed\n");
        return 1;
    }

    MlrdEspEntry ents[64];
    int n = esp_collect(ents, 64);
    float selfPt[3] = {0,0,0}; int haveSelf = 0;
    for (int i = 0; i < n; ++i) if (ents[i].flags & 1) {
        selfPt[0]=ents[i].x; selfPt[1]=ents[i].y; selfPt[2]=ents[i].z; haveSelf=1; break;
    }
    fprintf(stderr, "cam: %d entities, self %s (%.1f,%.1f)\n",
            n, haveSelf?"found":"MISSING", selfPt[0], selfPt[2]);

    int diagHits = 0;

    // fastest path: large window around the last camera address
    if (g_camLastP) {
        uint64_t lo = (g_camLastP > 0x4000000ull) ? g_camLastP - 0x4000000ull : 0;
        uint64_t hi = g_camLastP + 0x4000000ull;
        if (cam_try_region(lo, hi, ents, n, selfPt, haveSelf, &diagHits))
            return 0;
    }

    // fast path: re-scan only the region that held the camera last time
    if (g_camLo && g_camHi > g_camLo) {
        if (cam_try_region(g_camLo, g_camHi, ents, n, selfPt, haveSelf, &diagHits))
            return 0;
    }

    // pass 1: anonymous writable memory (where the camera object lives)
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* mf = fopen(path, "r");
    if (!mf) return 1;
    char line[2048];
    while (fgets(line, sizeof line, mf)) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r' || perms[2] == 'x') continue;
        if (perms[1] != 'w') continue;
        if (strstr(line, "/")) continue;
        if (e - s < 0x10000) continue;
        if (cam_try_region(s, e, ents, n, selfPt, haveSelf, &diagHits)) {
            fclose(mf);
            return 0;
        }
    }

    // pass 2: everything readable (last resort)
    rewind(mf);
    while (fgets(line, sizeof line, mf)) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r' || perms[2] == 'x') continue;
        if (e - s < 0x10000) continue;
        if (cam_try_region(s, e, ents, n, selfPt, haveSelf, &diagHits)) {
            fclose(mf);
            return 0;
        }
    }
    fclose(mf);
    fprintf(stderr, "cam: no valid camera+view pair found\n");
    return 1;
}

// --camref : after solving the camera, scan memory for pointers into the
// camera's native struct. If a stable manager/static references it, we can
// dereference that instead of scanning every match.
static int camref_scan(void) {
    if (!g_pid) { fprintf(stderr, "camref: requires --name\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) return 1;
    if (!g_espHaveCam && cam_solve() != 0) {
        fprintf(stderr, "camref: no camera to reference\n");
        return 1;
    }
    uint64_t p = g_espProjAddr;
    uint64_t lo = (p > 0x100000) ? p - 0x100000 : 0;   // struct could be below P
    uint64_t hi = p + 0x200;
    fprintf(stderr, "camref: cam proj=0x%" PRIx64 " view=0x%" PRIx64
            " scanning refs in [0x%" PRIx64 ", 0x%" PRIx64 "]\n",
            p, g_espViewAddr, lo, hi);

    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* mf = fopen(path, "r");
    if (!mf) return 1;

    const size_t CHUNK = 1u << 20;
    static uint8_t* buf = NULL;
    if (!buf) buf = (uint8_t*)malloc(CHUNK + 16);
    char line[2048];
    int  hits = 0;
    while (fgets(line, sizeof line, mf) && hits < 40) {
        uint64_t s = 0, e = 0;
        char     perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (perms[0] != 'r') continue;
        if (e - s < 0x10000) continue;
        const char* pathf = strstr(line, "/");
        for (uint64_t off = s; off + 8 <= e && hits < 40;) {
            size_t want = (size_t)(e - off);
            if (want > CHUNK) want = CHUNK;
            ssize_t got = pread64(g_memfd, buf, want, (off64_t)off);
            if (got < 8) break;
            for (ssize_t i = 0; i + 8 <= got; i += 8) {
                uint64_t v;
                memcpy(&v, buf + i, 8);
                if (v >= lo && v <= hi) {
                    fprintf(stderr, "camref: ref at 0x%" PRIx64 " -> 0x%" PRIx64
                            " (delta=%lld) %s\n",
                            off + i, v, (long long)((int64_t)v - (int64_t)p),
                            pathf ? "file" : "anon");
                    ++hits;
                }
            }
            off += (uint64_t)got;
        }
    }
    fclose(mf);
    fprintf(stderr, "camref: %d reference(s)\n", hits);
    return 0;
}

// --camre : reverse-engineer a stable handle to the camera. Locates the
// UnityEngine.Camera Il2CppClass, its managed instances, and the instance
// field that points at the native matrix struct (near paddr). If that field
// (or a static) is stable, we can read the camera without scanning.
static int camre(void) {
    if (!g_pid) { fprintf(stderr, "camre: requires --name\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) return 1;
    if (!g_espHaveCam && cam_solve() != 0) {
        fprintf(stderr, "camre: no camera to anchor\n");
        return 1;
    }
    uint64_t paddr = g_espProjAddr;
    fprintf(stderr, "camre: paddr=0x%" PRIx64 " vaddr=0x%" PRIx64 "\n", paddr, g_espViewAddr);

    if (bm_collect_all("Camera", 6) <= 0) { fprintf(stderr, "camre: no 'Camera' strings\n"); return 1; }
    uint64_t names[64];
    int      nn = 0;
    for (int i = 0; i < g_bmCount && nn < 64; ++i) {
        uint8_t nb = 1;
        if (pread64(g_memfd, &nb, 1, (off64_t)(g_bmHits[i] + 6)) == 1 && nb == 0)
            names[nn++] = g_bmHits[i];
    }
    fprintf(stderr, "camre: %d exact 'Camera' string(s)\n", nn);

    for (int i = 0; i < nn; ++i) {
        uint8_t pat[8];
        memcpy(pat, &names[i], 8);
        if (bm_collect_all(pat, 8) <= 0) continue;
        uint64_t klassHits[16];
        int      nh = 0;
        for (int j = 0; j < g_bmCount && nh < 16; ++j) {
            uint64_t klass = g_bmHits[j] - 0x10;
            uint64_t namep = 0;
            if (!rd64(klass + 0x10, &namep) || namep != names[i]) continue;
            klassHits[nh++] = klass;
        }
        for (int c = 0; c < nh; ++c) {
            uint64_t klass = klassHits[c];
            fprintf(stderr, "camre: klass candidate 0x%" PRIx64 "\n", klass);
            uint8_t kpat[8];
            memcpy(kpat, &klass, 8);
            if (bm_collect_all(kpat, 8) <= 0) continue;
            int nInst = g_bmCount;
            fprintf(stderr, "camre:    %d instance ref(s)\n", nInst);
            for (int k = 0; k < nInst; ++k) {
                uint64_t inst = g_bmHits[k];
                if (inst & 7) continue;
                for (uint32_t off = 0; off <= 0x400; off += 8) {
                    uint64_t v = 0;
                    if (!rd64(inst + off, &v)) break;
                    if (!ValidPtr(v)) continue;
                    if (v <= paddr && (paddr - v) < 0x8000) {
                        fprintf(stderr,
                            "camre:    inst 0x%" PRIx64 " +0x%x -> 0x%" PRIx64
                            " (matrixoff +0x%" PRIx64 ")\n",
                            inst, off, v, (uint64_t)(paddr - v));
                    }
                }
            }
        }
    }
    return 0;
}

// Return the maps region containing addr.
static int region_of(uint64_t addr, uint64_t* lo, uint64_t* hi, char* path, size_t plen) {
    char mp[64];
    snprintf(mp, sizeof mp, "/proc/%d/maps", g_pid);
    FILE* f = fopen(mp, "r");
    if (!f) return -1;
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        uint64_t s = 0, e = 0;
        char perms[8] = {0};
        if (sscanf(line, "%" SCNx64 "-%" SCNx64 " %7s", &s, &e, perms) != 3) continue;
        if (addr >= s && addr < e) {
            *lo = s; *hi = e;
            const char* pf = strstr(line, "/");
            if (pf) { strncpy(path, pf, plen - 1); path[plen - 1] = 0; }
            else path[0] = 0;
            return 0;
        }
    }
    return -1;
}

// Scan [lo,hi) for a byte pattern; collect hit addresses.
static int scan_range_for(uint64_t lo, uint64_t hi, const void* pat, size_t patlen,
                          uint64_t* hits, int maxHits) {
    const size_t CHUNK = 1u << 20;
    static uint8_t* buf = NULL;
    if (!buf) buf = (uint8_t*)malloc(CHUNK + 64);
    int n = 0;
    for (uint64_t off = lo; off + patlen <= hi;) {
        size_t want = (size_t)(hi - off);
        if (want > CHUNK) want = CHUNK;
        ssize_t got = pread64(g_memfd, buf, want + patlen - 1, (off64_t)off);
        if (got < (ssize_t)patlen) break;
        size_t lim = (size_t)got + 1 - patlen;
        if (lim > want) lim = want;
        for (size_t p = 0; p < lim && n < maxHits; ++p) {
            if (memcmp(buf + p, pat, patlen) == 0) hits[n++] = off + p;
        }
        off += want;
    }
    return n;
}

// --camre2 : region-restricted Camera class hunt. Uses the known metadata
// region (that of g_espKlass) so each step is fast.
static int camre2(void) {
    if (!g_pid) { fprintf(stderr, "camre2: requires --name\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) return 1;
    if (!g_espHaveCam && cam_solve() != 0) {
        fprintf(stderr, "camre2: no camera anchor\n");
        return 1;
    }
    uint64_t paddr = g_espProjAddr;

    uint64_t klo = 0, khi = 0;
    char     kpath[256] = {0};
    if (region_of(g_espKlass, &klo, &khi, kpath, sizeof kpath) != 0) {
        fprintf(stderr, "camre2: no region for klass 0x%llx\n",
                (unsigned long long)g_espKlass);
        return 1;
    }

    // string-pool region: locate via a known field-name string
    uint64_t slo = 0, shi = 0;
    if (bm_collect_all(S_m_ShowPlayers(), 13) > 0) {
        for (int i = 0; i < g_bmCount; ++i) {
            uint8_t nb = 1;
            if (pread64(g_memfd, &nb, 1, (off64_t)(g_bmHits[i] + 13)) == 1 && nb == 0) {
                char sp[256] = {0};
                if (region_of(g_bmHits[i], &slo, &shi, sp, sizeof sp) == 0) {
                    fprintf(stderr, "camre2: string-pool region 0x%" PRIx64 "-0x%" PRIx64
                            " [%s]\n", slo, shi, sp[0] ? sp : "anon");
                }
                break;
            }
        }
    }
    if (!slo) { slo = klo; shi = khi; }

    fprintf(stderr, "camre2: paddr=0x%" PRIx64 "\n", paddr);
    fprintf(stderr, "camre2: klass 0x%" PRIx64 " region 0x%" PRIx64 "-0x%" PRIx64 " [%s]\n",
            (unsigned long long)g_espKlass, klo, khi, kpath[0] ? kpath : "anon");

    uint64_t names[256];
    int nn = scan_range_for(slo, shi, "Camera", 7, names, 256);  // incl NUL
    fprintf(stderr, "camre2: %d 'Camera\\0' string(s) in string pool\n", nn);

    int klassFound = 0;
    for (int i = 0; i < nn && klassFound < 12; ++i) {
        uint64_t nameAddr = names[i];
        uint64_t hitb[512];
        uint8_t  pat[8];
        memcpy(pat, &nameAddr, 8);
        int nh = scan_range_for(klo, khi, pat, 8, hitb, 512);   // klass structs region
        if (nh == 0) nh = scan_range_for(slo, shi, pat, 8, hitb, 512);
        for (int j = 0; j < nh; ++j) {
            uint64_t klass = hitb[j] - 0x10;
            uint64_t namep = 0;
            if (!rd64(klass + 0x10, &namep) || namep != nameAddr) continue;
            uint64_t nsp = 0;
            char ns[32] = {0};
            if (rd64(klass + 0x18, &nsp) && ValidPtr(nsp))
                pread64(g_memfd, ns, 31, (off64_t)nsp);
            fprintf(stderr, "camre2: klass 0x%" PRIx64 " name='Camera' ns='%s'\n",
                    (unsigned long long)klass, ns);
            ++klassFound;
            for (uint32_t off = 0; off <= 0x400; off += 8) {
                uint64_t p = 0;
                if (!rd64(klass + off, &p)) break;
                if (!ValidPtr(p)) continue;
                uint64_t k0 = 0;
                if (!rd64(p, &k0) || k0 != klass) continue;
                fprintf(stderr, "camre2:   klass+0x%x -> instance 0x%" PRIx64 "\n",
                        off, (unsigned long long)p);
                for (uint32_t io = 0; io <= 0x400; io += 8) {
                    uint64_t v = 0;
                    if (!rd64(p + io, &v)) break;
                    if (!ValidPtr(v)) continue;
                    if (v <= paddr && (paddr - v) < 0x10000) {
                        fprintf(stderr,
                            "camre2:     instance+0x%x -> 0x%" PRIx64 " (paddroff +0x%" PRIx64 ")\n",
                            io, (unsigned long long)v, (uint64_t)(paddr - v));
                    }
                }
            }
        }
    }
    if (!klassFound) fprintf(stderr, "camre2: no Camera klass found\n");
    return 0;
}

static float pearson(const float* a, const float* b, int m) {
    float ma = 0, mb = 0;
    for (int i = 0; i < m; ++i) { ma += a[i]; mb += b[i]; }
    ma /= m; mb /= m;
    float num = 0, da = 0, db = 0;
    for (int i = 0; i < m; ++i) {
        float xa = a[i] - ma, xb = b[i] - mb;
        num += xa * xb; da += xa * xa; db += xb * xb;
    }
    if (da < 1e-9f || db < 1e-9f) return 0.0f;
    return num / sqrtf(da * db);
}

// --mappos : locate the game's cached minimap-coordinate fields on ShowEntity
// by correlating each 4-byte slot across entities with their world X/Z. The
// minimap is an affine (top-down) map of the world, so mapPosX correlates
// ~1.0 with worldX and mapPosZ with worldZ.
static int mappos(void) {
    if (!g_pid) { fprintf(stderr, "mappos: requires --name\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) return 1;
    if (!esp_is_ready() && esp_discover() != 0) {
        fprintf(stderr, "mappos: discovery failed\n");
        return 1;
    }
    MlrdEspEntry ents[64];
    int n = esp_collect(ents, 64);
    if (n < 4) { fprintf(stderr, "mappos: need >=4 entities\n"); return 1; }

    const int BLEN = 0x1000;
    int      m = 0;
    uint64_t se[64];
    float    wx[64], wz[64];
    uint8_t* buf = (uint8_t*)malloc((size_t)n * BLEN);
    if (!buf) return 1;

    for (int i = 0; i < n; ++i) {
        if (!ValidPtr(ents[i].showEntity)) continue;
        if (pread64(g_memfd, buf + (size_t)m * BLEN, BLEN, (off64_t)ents[i].showEntity) != BLEN)
            continue;
        se[m] = ents[i].showEntity;
        wx[m] = ents[i].x;
        wz[m] = ents[i].z;
        ++m;
    }
    fprintf(stderr, "mappos: %d entities with full object read\n", m);
    if (m < 4) { free(buf); return 1; }

    // correlation helper
    float mf, mw;
    for (int off = 0; off + 12 <= BLEN; off += 4) {
        // gather f = float at off, and g = float at off+8 (candidate Z)
        float f[64], g[64];
        int ok = 1;
        for (int i = 0; i < m; ++i) {
            memcpy(&f[i], buf + (size_t)i * BLEN + off, 4);
            memcpy(&g[i], buf + (size_t)i * BLEN + off + 8, 4);
            if (!isfinite(f[i]) || !isfinite(g[i])) { ok = 0; break; }
        }
        if (!ok) continue;

        // Pearson correlation of f vs wx and g vs wz
        float cX = pearson(f, wx, m);
        float cZ = pearson(g, wz, m);
        if (cX > 0.99f && cZ > 0.99f) {
            fprintf(stderr, "mappos: off=0x%x corrX=%.4f corrZ=%.4f  "
                    "sample f=%.3f g=%.3f\n", off, cX, cZ, f[0], g[0]);
        }
    }
    free(buf);
    return 0;
}

// ---------------------------------------------------------------------------
// il2cpp anchor layer.
//
// libil2cpp.so is a small (~380 KB) shim that exports every il2cpp_* API plus
// m_il2cpp_*_ptr function-pointer globals. Those are *named* anchors, so we can
// resolve them from the ELF symbol table at runtime instead of brute-force
// scanning ~1.4 GB. Because we look things up by name every launch, a game
// update that shifts offsets resolves automatically.
// ---------------------------------------------------------------------------

// Find a mapped module's load base and its on-disk path.
static int module_path_base(const char* name, char* out, size_t outsz, uint64_t* base) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", g_pid);
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    char line[2048];
    uint64_t lo = 0;
    int got = 0;
    while (fgets(line, sizeof line, f)) {
        if (!strstr(line, name)) continue;
        uint64_t s = 0, e = 0;
        if (sscanf(line, "%" SCNx64 "-%" SCNx64, &s, &e) != 2) continue;
        if (got) continue;                 // maps are ascending: first = load base
        char* p = strchr(line, '/');
        if (!p) continue;
        size_t n = strlen(p);
        while (n && (p[n - 1] == '\n' || p[n - 1] == '\r' || p[n - 1] == ' ')) --n;
        if (n >= outsz) n = outsz - 1;
        memcpy(out, p, n);
        out[n] = 0;
        lo = s;
        got = 1;
    }
    if (!got) return -1;
    *base = lo;
    return 0;
}

// Look up several symbols in one pass over the ELF's symbol tables.
// offs[] must be zeroed; each entry receives st_value (module-relative).
static int elf_find_syms(const char* soPath, const char* const* names,
                        uint64_t* offs, int count) {
    int found = 0;
    FILE* f = fopen(soPath, "rb");
    if (!f) return 0;

    Elf64_Ehdr eh;
    if (fread(&eh, sizeof eh, 1, f) != 1 ||
        memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
        eh.e_ident[EI_CLASS] != ELFCLASS64 ||
        eh.e_shoff == 0 || eh.e_shnum == 0) {
        return 0;
    }

    Elf64_Shdr* sh = (Elf64_Shdr*)malloc(sizeof(Elf64_Shdr) * eh.e_shnum);
    if (!sh) { fclose(f); return 0; }
    if (fseek(f, (long)eh.e_shoff, SEEK_SET) != 0 ||
        fread(sh, sizeof(Elf64_Shdr), eh.e_shnum, f) != (size_t)eh.e_shnum) {
        free(sh); fclose(f); return 0;
    }

    for (int i = 0; i < eh.e_shnum; ++i) {
        if (sh[i].sh_type != SHT_DYNSYM && sh[i].sh_type != SHT_SYMTAB) continue;
        if (sh[i].sh_link >= eh.e_shnum || sh[i].sh_entsize == 0) continue;
        Elf64_Shdr* st = &sh[sh[i].sh_link];
        if (st->sh_size == 0 || sh[i].sh_size == 0) continue;

        char* strtab = (char*)malloc(st->sh_size);
        Elf64_Sym* syms = (Elf64_Sym*)malloc(sh[i].sh_size);
        if (!strtab || !syms) { free(strtab); free(syms); continue; }

        if (fseek(f, (long)st->sh_offset, SEEK_SET) != 0 ||
            fread(strtab, 1, st->sh_size, f) != st->sh_size ||
            fseek(f, (long)sh[i].sh_offset, SEEK_SET) != 0 ||
            fread(syms, 1, sh[i].sh_size, f) != sh[i].sh_size) {
            free(strtab); free(syms); continue;
        }

        size_t n = sh[i].sh_size / sizeof(Elf64_Sym);
        for (size_t s = 0; s < n; ++s) {
            if (syms[s].st_value == 0) continue;
            if (syms[s].st_name >= st->sh_size) continue;
            const char* nm = strtab + syms[s].st_name;
            for (int k = 0; k < count; ++k) {
                if (offs[k]) continue;
                if (strcmp(nm, names[k]) == 0) { offs[k] = syms[s].st_value; ++found; }
            }
        }
        free(syms);
        free(strtab);
    }
    free(sh);
    return found;
}

// --il2 : dump the il2cpp anchors (symbol offsets, live addresses, and the
// current value of each m_il2cpp_*_ptr global).
static int il2_probe(void) {
    if (!g_pid) { fprintf(stderr, "il2: requires --name <process>\n"); return 1; }
    if (g_memfd < 0 && open_mem() < 0) return 1;

    char so[512] = {0};
    uint64_t base = 0;
    if (module_path_base("libil2cpp.so", so, sizeof so, &base) != 0) {
        fprintf(stderr, "il2: libil2cpp.so is not mapped in pid %d\n", g_pid);
        return 1;
    }
    fprintf(stderr, "il2: base=0x%llx\nil2: path=%s\n",
            (unsigned long long)base, so);

    static const char* const names[] = {
        "il2cpp_domain_get",
        "il2cpp_domain_get_assemblies",
        "il2cpp_assembly_get_image",
        "il2cpp_image_get_class_count",
        "il2cpp_image_get_class",
        "il2cpp_class_from_name",
        "il2cpp_class_get_name",
        "il2cpp_class_get_field_from_name",
        "il2cpp_field_get_offset",
        "il2cpp_class_get_fields",
        "m_il2cpp_domain_get_ptr",
        "m_il2cpp_domain_get_assemblies_ptr",
        "m_il2cpp_assembly_get_image_ptr",
        "m_il2cpp_image_get_class_count_ptr",
        "m_il2cpp_image_get_class_ptr",
        "m_il2cpp_class_from_name_ptr",
        "m_il2cpp_class_get_name_ptr",
        "m_il2cpp_class_get_field_from_name_ptr",
        "m_il2cpp_field_get_offset_ptr",
        "m_il2cpp_class_get_fields_ptr",
    };
    const int count = (int)(sizeof names / sizeof names[0]);
    uint64_t offs[sizeof names / sizeof names[0]];
    memset(offs, 0, sizeof offs);

    int found = elf_find_syms(so, names, offs, count);
    fprintf(stderr, "il2: resolved %d/%d symbols\n", found, count);

    for (int i = 0; i < count; ++i) {
        if (!offs[i]) { fprintf(stderr, "il2:   %-40s  <missing>\n", names[i]); continue; }
        uint64_t addr = base + offs[i];
        if (strncmp(names[i], "m_il2cpp", 8) == 0) {
            uint64_t val = 0;
            int ok = rd64(addr, &val);
            fprintf(stderr, "il2:   %-40s off=0x%06llx addr=0x%llx -> %s0x%llx\n",
                    names[i], (unsigned long long)offs[i],
                    (unsigned long long)addr, ok ? "" : "(unreadable) ",
                    (unsigned long long)val);
        } else {
            fprintf(stderr, "il2:   %-40s off=0x%06llx addr=0x%llx\n",
                    names[i], (unsigned long long)offs[i],
                    (unsigned long long)addr);
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    const char* sockname = MLRD_SOCKET_NAME;
    int         tcpport  = 0;   // 0 = use abstract unix socket (no on-device TCP port)
    static int  verbose  = 0;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--tcp") && i + 1 < argc)
            tcpport = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sock") && i + 1 < argc)
            sockname = argv[++i];
        else if (!strcmp(argv[i], "--name") && i + 1 < argc) {
            snprintf(g_procName, sizeof g_procName, "%s", argv[++i]);
            g_pid = find_pid(g_procName);
            if (g_pid) open_mem();
        }
        else if (!strcmp(argv[i], "--dumpmeta") && i + 1 < argc) {
            return dump_meta(argv[++i]);
        }
        else if (!strcmp(argv[i], "--migrate") && i + 1 < argc) {
            return migrate_layout(argv[++i]);
        }
        else if (!strcmp(argv[i], "--scanmeta")) {
            return scan_meta_loose();
        }
        else if (!strcmp(argv[i], "--bm")) {
            return bm_find();
        }
        else if (!strcmp(argv[i], "--esp") && i + 2 < argc) {
            int iv = atoi(argv[++i]);
            int it = atoi(argv[++i]);
            return esp_loop(iv, it);
        }
        else if (!strcmp(argv[i], "--cam")) {
            return cam_find();
        }
        else if (!strcmp(argv[i], "--vp")) {
            return vp_hunt();
        }
        else if (!strcmp(argv[i], "--lists")) {
            return list_dump();
        }
        else if (!strcmp(argv[i], "--fields") && i + 1 < argc) {
            return field_dump(argv[++i]);
        }
        else if (!strcmp(argv[i], "--local")) {
            return local_probe();
        }
        else if (!strcmp(argv[i], "--findxy") && i + 2 < argc) {
            uint64_t a = strtoull(argv[++i], NULL, 16);
            size_t   l = (size_t)strtoull(argv[++i], NULL, 16);
            return findxy(a, l);
        }
        else if (!strcmp(argv[i], "--projscan")) {
            return proj_scan();
        }
        else if (!strcmp(argv[i], "--camsolve")) {
            return cam_solve();
        }
        else if (!strcmp(argv[i], "--camref")) {
            return camref_scan();
        }
        else if (!strcmp(argv[i], "--camre")) {
            return camre();
        }
        else if (!strcmp(argv[i], "--camre2")) {
            return camre2();
        }
        else if (!strcmp(argv[i], "--mappos")) {
            return mappos();
        }
        else if (!strcmp(argv[i], "--il2")) {
            return il2_probe();
        }
        else if (!strcmp(argv[i], "--find") && i + 1 < argc) {
            const char* pat = argv[++i];
            return scan_all(pat, 0, 0);
        }
        else if (!strcmp(argv[i], "--findptr") && i + 1 < argc) {
            const char* hex = argv[++i];
            return scan_all(NULL, 1, strtoull(hex, NULL, 16));
        }
        else if (!strcmp(argv[i], "--read") && i + 2 < argc) {
            uint64_t a = strtoull(argv[++i], NULL, 16);
            size_t   l = (size_t)strtoull(argv[++i], NULL, 16);
            return read_dump(a, l);
        }
        else if (!strcmp(argv[i], "--v") || !strcmp(argv[i], "--verbose"))
            verbose = 1;
    }

    // Server mode: stay silent on disk unless explicitly asked to be verbose.
    if (!verbose) freopen("/dev/null", "w", stderr);

    signal(SIGPIPE, SIG_IGN);

    int srv = tcpport ? listen_tcp(tcpport) : listen_abstract(sockname);
    if (srv < 0) {
        fprintf(stderr, "mlrd: listen failed: %s\n", strerror(errno));
        return 1;
    }

    fprintf(stderr, "mlrd: v%u listening on %s%s (uid=%d)\n", MLRD_VERSION,
            tcpport ? "tcp:" : "localabstract:", tcpport ? "" : sockname, (int)getuid());
    fflush(stderr);

    // ESP discovery runs in the background so frame requests never block.
    {
        pthread_t t;
        pthread_create(&t, NULL, esp_discovery_thread, NULL);
        pthread_detach(t);
    }

    for (;;) {
        struct sockaddr_storage client;
        socklen_t clientlen = sizeof client;
        int c = accept(srv, (struct sockaddr*)&client, &clientlen);
        if (c < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (tcpport) {
            int one = 1;
            setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        }
        serve(c);
        close(c);
    }

    close(srv);
    if (g_memfd >= 0) close(g_memfd);
    return 0;
}
