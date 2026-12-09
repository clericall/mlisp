// ios/daemon/main.c
//
// mlespd - iOS port of the MLESP memory server.
//
// Same wire protocol as daemon/mlrd.c (shared/Protocol.h): 28-byte request,
// 28-byte response, optional payload. The Android /proc/<pid>/mem reads are
// replaced by Mach task ports in mach_proc.c; everything above that line
// (framing, attach, batch, regions, ESP frame shape) is deliberately identical
// so the existing client logic works unchanged against a loopback socket.
//
// Discovery (OP_ESP_FRAME) is not wired yet: it answers an empty frame with
// state=1 ("still discovering") until the iOS bm_* pipeline lands. That is the
// correct protocol shape for a daemon that has not found offsets yet.
//
// Build: ios/daemon/build.sh

#define _DARWIN_C_SOURCE 1

#include "Protocol.h"

#include "mach_proc.h"

#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define MLESP_DEFAULT_TCP_PORT  MLRD_HOST_PORT
#define MLESP_DEFAULT_SOCK      "/tmp/mlesp.sock"
#define MLESP_MAX_CLIENTS       4

static mach_port_t g_task = MACH_PORT_NULL;
static pid_t       g_pid  = 0;
static char        g_proc_name[192] = {0};
static int         g_verbose = 0;

// ---------------------------------------------------------------------------
// framing
// ---------------------------------------------------------------------------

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

// ---------------------------------------------------------------------------
// process attach
// ---------------------------------------------------------------------------

static pid_t attach_name(const char* name, mach_port_t* task_out) {
    pid_t p = mlesp_find_pid(name);
    if (!p) {
        if (g_verbose)
            fprintf(stderr, "mlespd: no process matched '%s'\n", name);
        return 0;
    }

    mach_port_t t = MACH_PORT_NULL;
    kern_return_t kr = mlesp_task_open(p, &t);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr,
                "mlespd: task_for_pid(%d) failed: kr=%d (%s)\n"
                "mlespd: check uid=%d, entitlements (platform-application,\n"
                "mlespd: com.apple.system-task-ports) and the jailbreak's\n"
                "mlespd: taskgated/AMFI bypass\n",
                (int)p, kr, mlesp_kern_str(kr), (int)getuid());
        return 0;
    }

    if (g_task != MACH_PORT_NULL) mlesp_task_close(g_task);
    g_task = t;
    g_pid  = p;
    snprintf(g_proc_name, sizeof g_proc_name, "%s", name);
    *task_out = t;

    fprintf(stderr, "mlespd: attached pid=%d name=%s task=0x%x\n",
            (int)p, name, (unsigned)t);
    return p;
}

// ---------------------------------------------------------------------------
// operations
// ---------------------------------------------------------------------------

static int do_batch(int fd, const MlrdReq* req, const uint8_t* inbuf) {
    uint32_t count = (uint32_t)req->a;
    if (count == 0 || count > MLRD_MAX_BATCH)
        return reply(fd, ST_BADREQ, 0, 0, NULL, 0);
    if (req->payload_len != count * sizeof(MlrdDesc))
        return reply(fd, ST_BADREQ, 0, 0, NULL, 0);

    const MlrdDesc* desc  = (const MlrdDesc*)inbuf;
    uint64_t        total = 0;
    for (uint32_t i = 0; i < count; ++i) total += desc[i].len;
    if (total + count > MLRD_MAX_PAYLOAD)
        return reply(fd, ST_TOOBIG, 0, 0, NULL, 0);

    uint8_t* out = (uint8_t*)malloc((size_t)total + count);
    if (!out) return reply(fd, ST_TOOBIG, 0, 0, NULL, 0);

    uint8_t* status = out;
    uint8_t* data   = out + count;
    memset(status, 0, count);

    uint64_t off = 0;
    for (uint32_t i = 0; i < count; ++i) {
        status[i] = (uint8_t)mlesp_read(g_task, desc[i].addr, data + off, desc[i].len);
        if (!status[i]) memset(data + off, 0, desc[i].len);
        off += desc[i].len;
    }

    int ok = reply(fd, ST_OK, count, total, out, (uint32_t)(total + count));
    free(out);
    return ok;
}

struct region_vec {
    MlrdRegion* v;
    size_t      n;
    size_t      cap;
};

static void region_push(uint64_t base, uint64_t size, uint32_t prot, void* vctx) {
    if (!(prot & MLESP_PROT_R)) return;

    struct region_vec* rv = (struct region_vec*)vctx;

    if (rv->n == rv->cap) {
        size_t cap = rv->cap ? rv->cap * 2 : 512;
        MlrdRegion* nv = (MlrdRegion*)realloc(rv->v, cap * sizeof(MlrdRegion));
        if (!nv) return;
        rv->v   = nv;
        rv->cap = cap;
    }

    MlrdRegion* r = &rv->v[rv->n++];
    r->base = base;
    r->size = size;
    r->prot = prot;
    r->pad  = 0;
}

static int do_regions(int fd) {
    struct region_vec rv;
    memset(&rv, 0, sizeof rv);

    int n = mlesp_regions(g_task, region_push, &rv);
    if (n <= 0) {
        free(rv.v);
        return reply(fd, ST_NOPROC, 0, 0, NULL, 0);
    }

    int ok = reply(fd, ST_OK, rv.n, 0, rv.v,
                   (uint32_t)(rv.n * sizeof(MlrdRegion)));
    free(rv.v);
    return ok;
}

static void serve(int fd) {
    MlrdReq  req;
    uint8_t* inbuf  = (uint8_t*)malloc(MLRD_MAX_PAYLOAD + 1);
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
            const char* name = (const char*)inbuf;
            if (!name[0]) name = g_proc_name;

            mach_port_t t = MACH_PORT_NULL;
            pid_t p = name[0] ? attach_name(name, &t) : 0;
            if (!p) {
                if (!reply(fd, ST_NOPROC, 0, 0, NULL, 0)) break;
                continue;
            }
            if (!reply(fd, ST_OK, (uint64_t)p, t != MACH_PORT_NULL, NULL, 0)) break;
            continue;
        }

        if (!g_pid || g_task == MACH_PORT_NULL) {
            if (!reply(fd, ST_NOTATTACHED, 0, 0, NULL, 0)) break;
            continue;
        }

        if (req.op == OP_MODULE) {
            inbuf[req.payload_len] = '\0';
            uint64_t base = 0, size = 0;
            if (mlesp_module_range(g_task, g_pid, (const char*)inbuf, &base, &size) != 0) {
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
            if (!mlesp_read(g_task, req.a, outbuf, len)) {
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
            // Task 3 replaces this with the iOS discovery collector.
            // count = 0, state = 1 (still discovering).
            if (!reply(fd, ST_OK, 0, 1, NULL, 0)) break;
            continue;
        }

        if (!reply(fd, ST_BADREQ, 0, 0, NULL, 0)) break;
    }

    free(inbuf);
    free(outbuf);
}

// ---------------------------------------------------------------------------
// listeners
// ---------------------------------------------------------------------------

static int listen_tcp(int port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;

    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family      = AF_INET;
    a.sin_port        = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(0x7F000001u);   // loopback only

    if (bind(s, (struct sockaddr*)&a, sizeof a) < 0) {
        close(s);
        return -1;
    }
    if (listen(s, MLESP_MAX_CLIENTS) < 0) {
        close(s);
        return -1;
    }
    return s;
}

static int listen_unix(const char* path) {
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return -1;

    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;

    size_t n = strlen(path);
    if (n >= sizeof a.sun_path) {
        close(s);
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(a.sun_path, path, n + 1);

    unlink(path);

    socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n + 1);
    if (bind(s, (struct sockaddr*)&a, len) < 0) {
        close(s);
        return -1;
    }
    chmod(path, 0666);

    if (listen(s, MLESP_MAX_CLIENTS) < 0) {
        close(s);
        return -1;
    }
    return s;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

static void usage(const char* argv0) {
    printf(
        "usage: %s [options]\n"
        "  --tcp PORT       listen on 127.0.0.1:PORT (default %d, 0 disables)\n"
        "  --no-tcp         disable the TCP listener\n"
        "  --sock PATH      unix socket path (default %s; \"none\" disables)\n"
        "  --name NAME      attach at startup (e.g. MobileLegends)\n"
        "  -v, --verbose    log discovery/attach details\n"
        "  -h, --help       this text\n",
        argv0, MLESP_DEFAULT_TCP_PORT, MLESP_DEFAULT_SOCK);
}

int main(int argc, char** argv) {
    int         tcp_port = MLESP_DEFAULT_TCP_PORT;
    const char* sockpath = MLESP_DEFAULT_SOCK;
    int         no_tcp   = 0;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "--tcp") && i + 1 < argc) {
            tcp_port = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--no-tcp")) {
            no_tcp = 1;
        } else if (!strcmp(argv[i], "--sock") && i + 1 < argc) {
            sockpath = argv[++i];
            if (!strcmp(sockpath, "none")) sockpath = NULL;
        } else if (!strcmp(argv[i], "--name") && i + 1 < argc) {
            snprintf(g_proc_name, sizeof g_proc_name, "%s", argv[++i]);
        } else if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--verbose")) {
            g_verbose = 1;
        } else {
            fprintf(stderr, "mlespd: unknown option %s\n", argv[i]);
            usage(argv[0]);
            return 1;
        }
    }

    signal(SIGPIPE, SIG_IGN);

    if (g_proc_name[0]) {
        // Pre-attach is best-effort; a later OP_ATTACH re-resolves the name,
        // which also recovers from a target relaunch (same as Android).
        mach_port_t t = MACH_PORT_NULL;
        if (!attach_name(g_proc_name, &t))
            fprintf(stderr, "mlespd: startup attach failed, will retry on OP_ATTACH\n");
    }

    int         lfd[2] = { -1, -1 };
    const char* lname[2] = { NULL, NULL };
    int         nfd    = 0;

    if (sockpath) {
        lfd[nfd] = listen_unix(sockpath);
        if (lfd[nfd] < 0) {
            fprintf(stderr, "mlespd: unix socket %s failed: %s\n",
                    sockpath, strerror(errno));
            if (strcmp(sockpath, MLESP_DEFAULT_SOCK) == 0) {
                sockpath = "/var/jb/tmp/mlesp.sock";
                lfd[nfd] = listen_unix(sockpath);
                if (lfd[nfd] < 0)
                    fprintf(stderr, "mlespd: unix socket %s failed: %s\n",
                            sockpath, strerror(errno));
            }
        }
        if (lfd[nfd] >= 0) {
            lname[nfd] = sockpath;
            ++nfd;
        }
    }

    if (!no_tcp && tcp_port > 0) {
        lfd[nfd] = listen_tcp(tcp_port);
        if (lfd[nfd] < 0)
            fprintf(stderr, "mlespd: tcp 127.0.0.1:%d failed: %s\n",
                    tcp_port, strerror(errno));
        else {
            lname[nfd] = "tcp";
            ++nfd;
        }
    }

    if (nfd == 0) {
        fprintf(stderr, "mlespd: no listener could be created\n");
        return 1;
    }

    fprintf(stderr, "mlespd: v%u uid=%d listening on", MLRD_VERSION, (int)getuid());
    for (int i = 0; i < nfd; ++i) {
        if (!strcmp(lname[i], "tcp"))
            fprintf(stderr, " tcp:127.0.0.1:%d", tcp_port);
        else
            fprintf(stderr, " unix:%s", lname[i]);
    }
    fprintf(stderr, "\n");
    fflush(stderr);

    for (;;) {
        struct pollfd pfd[2];
        for (int i = 0; i < nfd; ++i) {
            pfd[i].fd      = lfd[i];
            pfd[i].events  = POLLIN;
            pfd[i].revents = 0;
        }

        int pr = poll(pfd, (nfds_t)nfd, -1);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }

        for (int i = 0; i < nfd; ++i) {
            if (!(pfd[i].revents & POLLIN)) continue;

            int c = accept(lfd[i], NULL, NULL);
            if (c < 0) {
                if (errno == EINTR) continue;
                continue;
            }

            int one = 1;
            setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);

            serve(c);
            close(c);
        }
    }

    for (int i = 0; i < nfd; ++i) close(lfd[i]);
    if (g_task != MACH_PORT_NULL) mlesp_task_close(g_task);
    return 0;
}
