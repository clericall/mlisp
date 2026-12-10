// ios/memprobe/main.c
//
// Feasibility probe for the iOS port of the MLESP daemon.
//
// It answers, in order, the five questions the port depends on:
//   1. can we enumerate processes?          sysctl(KERN_PROC_ALL)
//   2. can we map pid -> name/path?         proc_pidpath, else KERN_PROCARGS2
//   3. can we get the target's task port?   task_for_pid
//   4. can we enumerate its VM regions?     vm_region_recurse_64
//   5. can we read its memory?              vm_read_overwrite
//
// Plus the two things the daemon actually needs:
//   --find <ascii>    scan readable regions for a byte string (the offset-scan
//                     primitive, same trick as daemon/mlrd.c scan_all/bm_*)
//   --read <hex> <n>  hexdump n bytes at an address
//
// Build (macOS + Xcode):  ./build.sh
// Run on the device over SSH:
//   /var/jb/usr/bin/memprobe legends
//   /var/jb/usr/bin/memprobe --list
//   /var/jb/usr/bin/memprobe --find m_ShowPlayers
//   /var/jb/usr/bin/memprobe --read 0x10a3c0000 64
//
// Everything here is Mach; there is no /proc on iOS.

#define _DARWIN_C_SOURCE 1

#include <mach/mach.h>
#include <mach/task.h>
#include <mach/vm_map.h>
#include <mach/vm_region.h>
#include <mach/vm_prot.h>

#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>

// ---------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------

static const char* kern_str(kern_return_t kr) {
    switch (kr) {
        case KERN_SUCCESS:            return "SUCCESS";
        case KERN_INVALID_ADDRESS:    return "INVALID_ADDRESS";
        case KERN_PROTECTION_FAILURE: return "PROTECTION_FAILURE";
        case KERN_NO_SPACE:           return "NO_SPACE";
        case KERN_INVALID_ARGUMENT:   return "INVALID_ARGUMENT";
        case KERN_FAILURE:            return "FAILURE";
        case KERN_RESOURCE_SHORTAGE:  return "RESOURCE_SHORTAGE";
        case KERN_NOT_RECEIVER:       return "NOT_RECEIVER";
        case KERN_NO_ACCESS:          return "NO_ACCESS";
        case KERN_MEMORY_FAILURE:     return "MEMORY_FAILURE";
        default:                      return "?";
    }
}

static int lower_c(int c) {
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static int ci_contains(const char* hay, const char* needle) {
    if (!hay || !needle || !*needle) return 0;
    for (const char* p = hay; *p; ++p) {
        const char* a = p;
        const char* b = needle;
        while (*a && *b && lower_c((unsigned char)*a) == lower_c((unsigned char)*b)) {
            ++a;
            ++b;
        }
        if (!*b) return 1;
    }
    return 0;
}

static void perms_str(vm_prot_t p, char out[4]) {
    out[0] = (p & VM_PROT_READ)    ? 'r' : '-';
    out[1] = (p & VM_PROT_WRITE)   ? 'w' : '-';
    out[2] = (p & VM_PROT_EXECUTE) ? 'x' : '-';
    out[3] = 0;
}

// Mach-O / ELF magic sniff, so a successful read is easy to believe.
static const char* magic_name(const unsigned char* b, size_t n) {
    if (n >= 4 && b[0] == 0xcf && b[1] == 0xfa && b[2] == 0xed && b[3] == 0xfe)
        return "Mach-O 64 (arm64)";
    if (n >= 4 && b[0] == 0xce && b[1] == 0xfa && b[2] == 0xed && b[3] == 0xfe)
        return "Mach-O 32";
    if (n >= 4 && b[0] == 0xca && b[1] == 0xfe && b[2] == 0xba && b[3] == 0xbe)
        return "Mach-O fat";
    if (n >= 4 && b[0] == 0x7f && b[1] == 'E' && b[2] == 'L' && b[3] == 'F')
        return "ELF";
    return "unknown";
}

// ---------------------------------------------------------------------------
// 1. process listing
// ---------------------------------------------------------------------------

struct proc_entry {
    pid_t pid;
    char  comm[32];
};

static int list_pids(struct proc_entry** out) {
    int    mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL };
    size_t len    = 0;

    if (sysctl(mib, 3, NULL, &len, NULL, 0) != 0) return -1;
    len += 64 * sizeof(struct kinfo_proc);

    struct kinfo_proc* kp = (struct kinfo_proc*)malloc(len);
    if (!kp) return -1;
    if (sysctl(mib, 3, kp, &len, NULL, 0) != 0) {
        free(kp);
        return -1;
    }

    int n = (int)(len / sizeof(struct kinfo_proc));
    struct proc_entry* v = (struct proc_entry*)calloc((size_t)n, sizeof(*v));
    if (!v) {
        free(kp);
        return -1;
    }
    for (int i = 0; i < n; ++i) {
        v[i].pid = kp[i].kp_proc.p_pid;
        snprintf(v[i].comm, sizeof v[i].comm, "%s", kp[i].kp_proc.p_comm);
    }
    free(kp);
    *out = v;
    return n;
}

// ---------------------------------------------------------------------------
// 2. pid -> executable path
// ---------------------------------------------------------------------------

typedef int (*proc_pidpath_fn)(int, void*, uint32_t);

static proc_pidpath_fn g_pidpath;
static int             g_pidpath_tried;

static proc_pidpath_fn load_pidpath(void) {
    if (g_pidpath_tried) return g_pidpath;
    g_pidpath_tried = 1;

    void* h = dlopen("/usr/lib/libproc.dylib", RTLD_LAZY);
    if (!h) h = dlopen("libproc.dylib", RTLD_LAZY);
    if (h) g_pidpath = (proc_pidpath_fn)dlsym(h, "proc_pidpath");
    if (!g_pidpath) g_pidpath = (proc_pidpath_fn)dlsym(RTLD_DEFAULT, "proc_pidpath");
    return g_pidpath;
}

static int pid_path(pid_t pid, char* out, size_t cap) {
    if (cap) out[0] = 0;

    proc_pidpath_fn fn = load_pidpath();
    if (fn) {
        int rc = fn(pid, out, (uint32_t)cap);
        if (rc > 0) {
            out[cap - 1] = 0;
            return 1;
        }
        if (cap) out[0] = 0;
    }

    // Fallback: KERN_PROCARGS2 = int argc, exec path, then padding/args.
    int    mib[3] = { CTL_KERN, KERN_PROCARGS2, (int)pid };
    size_t len    = 4096;
    char*  buf    = (char*)malloc(len);
    if (!buf) return 0;

    if (sysctl(mib, 3, buf, &len, NULL, 0) == 0 && len > 4) {
        char* p   = buf + 4;
        char* end = buf + len;
        while (p < end && *p == '\0') ++p;
        char* q = p;
        while (q < end && *q != '\0') ++q;
        size_t n = (size_t)(q - p);
        if (n >= cap) n = cap ? cap - 1 : 0;
        if (n) {
            memcpy(out, p, n);
            out[n] = 0;
        }
    }
    free(buf);
    return out[0] != 0;
}

// ---------------------------------------------------------------------------
// 3/4. task port + VM regions
// ---------------------------------------------------------------------------

typedef void (*region_cb)(mach_port_t task, mach_vm_address_t addr, mach_vm_size_t size,
                          vm_prot_t prot, int depth, void* ctx);

// Walk every mapped region, descending into submaps. The (addr,size) progress
// guard stops a submap unwind from looping forever.
static int walk_regions(mach_port_t task, region_cb cb, void* ctx) {
    vm_address_t addr      = 0;
    natural_t    depth     = 0;
    vm_address_t lastAddr  = (vm_address_t)-1;
    vm_size_t    lastSize  = 0;
    int          n         = 0;

    for (int guard = 0; guard < 1000000; ++guard) {
        vm_region_submap_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
        vm_size_t              size  = 0;

        kern_return_t kr = vm_region_recurse_64(task, &addr, &size, &depth,
                                                (vm_region_recurse_info_t)&info,
                                                &count);
        if (kr != KERN_SUCCESS) {
            if (depth > 0) { depth--; continue; }  // back out of a submap
            break;
        }

        if (info.is_submap) { depth++; continue; }
        if (size == 0) break;
        if (addr == lastAddr && size == lastSize) break;  // no forward progress
        lastAddr = addr;
        lastSize = size;

        cb(task, addr, size, (vm_prot_t)info.protection, (int)depth, ctx);
        ++n;
        addr += size;
    }
    return n;
}

struct region_stats {
    int               count;
    uint64_t          mapped;
    uint64_t          readable;
    mach_vm_address_t firstReadable;
    mach_vm_address_t firstExec;
    int               showAll;
};

static void region_cb_stats(mach_port_t task, mach_vm_address_t addr, mach_vm_size_t size,
                            vm_prot_t prot, int depth, void* vctx) {
    (void)task;
    struct region_stats* rs = (struct region_stats*)vctx;

    ++rs->count;
    rs->mapped += size;
    if (prot & VM_PROT_READ) {
        rs->readable += size;
        if (!rs->firstReadable) rs->firstReadable = addr;
    }
    if ((prot & VM_PROT_EXECUTE) && (prot & VM_PROT_READ) && !rs->firstExec)
        rs->firstExec = addr;

    if (rs->showAll) {
        char p[4];
        perms_str(prot, p);
        printf("  %016llx-%016llx %s 0x%llx depth=%d\n",
               (unsigned long long)addr,
               (unsigned long long)(addr + size),
               p, (unsigned long long)size, depth);
    }
}

// task_for_pid is private on iOS; resolve it instead of declaring it so the
// same source builds against any iPhoneOS SDK that hides the prototype.
typedef kern_return_t (*task_for_pid_fn)(mach_port_t, int, mach_port_t*);

static task_for_pid_fn load_task_for_pid(void) {
    static task_for_pid_fn fn;
    static int tried;
    if (!tried) {
        tried = 1;
        fn = (task_for_pid_fn)dlsym(RTLD_DEFAULT, "task_for_pid");
    }
    return fn;
}

// ---------------------------------------------------------------------------
// 5. read primitive
// ---------------------------------------------------------------------------

static int read_at(mach_port_t task, mach_vm_address_t addr, void* out, size_t len) {
    // The iOS SDK hides mach_vm_read(); vm_read_overwrite is the public,
    // 64-bit-safe equivalent on arm64 and copies straight into our buffer.
    vm_size_t     got = 0;
    kern_return_t kr  = vm_read_overwrite(task, (vm_address_t)addr, (vm_size_t)len,
                                          (vm_address_t)(uintptr_t)out, &got);
    return kr == KERN_SUCCESS && got == (vm_size_t)len;
}

// ---------------------------------------------------------------------------
// --find : scan readable regions for a byte pattern
// ---------------------------------------------------------------------------

struct scan_ctx {
    const unsigned char* pat;
    size_t               patlen;
    unsigned char*       buf;      // scratch for vm_read_overwrite
    size_t               bufcap;
    uint64_t             scanned;
    uint64_t             cap;
    int                  hits;
    int                  maxhits;
};

static void scan_cb(mach_port_t task, mach_vm_address_t addr, mach_vm_size_t size,
                    vm_prot_t prot, int depth, void* vctx) {
    (void)depth;
    struct scan_ctx* c = (struct scan_ctx*)vctx;
    if (!(prot & VM_PROT_READ)) return;
    if (c->hits >= c->maxhits || c->scanned >= c->cap) return;
    if (!c->buf) return;

    const mach_vm_size_t CHUNK = 1u << 20;

    for (mach_vm_address_t off = 0; off + c->patlen <= size; ) {
        mach_vm_size_t want = size - off;
        if (want > CHUNK) want = CHUNK;

        // One extra pattern-length so a match straddling the chunk edge is not
        // lost. Clamped to the region so the read cannot fault past its end.
        mach_vm_size_t rd = want;
        if (off + want + c->patlen - 1 <= size) rd = want + c->patlen - 1;
        if (rd > c->bufcap) return;

        vm_size_t     got = 0;
        kern_return_t kr  = vm_read_overwrite(task, (vm_address_t)(addr + off),
                                              (vm_size_t)rd,
                                              (vm_address_t)(uintptr_t)c->buf, &got);
        if (kr != KERN_SUCCESS) {
            off += want;
            continue;
        }

        const unsigned char* d = c->buf;
        for (vm_size_t p = 0; p < got; ++p) {
            if (p >= want) break;
            if (p + c->patlen > got) break;
            if (memcmp(d + p, c->pat, c->patlen) == 0) {
                printf("  hit 0x%llx  (region 0x%llx + 0x%llx)\n",
                       (unsigned long long)(addr + off + p),
                       (unsigned long long)addr,
                       (unsigned long long)(off + p));
                if (++c->hits >= c->maxhits) return;
            }
        }

        c->scanned += want;
        off += want;
        if (c->scanned >= c->cap) return;
    }
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

static void usage(const char* argv0) {
    printf(
        "usage: %s [options] [needle]\n"
        "  --self              probe this process (no task_for_pid)\n"
        "  --pid N             attach to an explicit pid\n"
        "  --name NEEDLE       process name/path substring (default: legends)\n"
        "  --list              list processes and exit\n"
        "  --all               print every VM region\n"
        "  --find TEXT         scan readable regions for TEXT\n"
        "  --read HEX LEN      hexdump LEN bytes at HEX\n"
        "  --max MB            scan cap for --find (default 1024)\n"
        "  -h, --help          this text\n",
        argv0);
}

int main(int argc, char** argv) {
    const char* needle    = "legends";
    pid_t       want_pid  = 0;
    int         self      = 0;
    int         list      = 0;
    int         show_all  = 0;
    const char* find      = NULL;
    uint64_t    read_addr = 0;
    size_t      read_len  = 0;
    int         have_read = 0;
    uint64_t    max_scan  = 1024ull << 20;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "--self")) {
            self = 1;
        } else if (!strcmp(argv[i], "--list")) {
            list = 1;
        } else if (!strcmp(argv[i], "--all")) {
            show_all = 1;
        } else if (!strcmp(argv[i], "--pid") && i + 1 < argc) {
            want_pid = (pid_t)atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--name") && i + 1 < argc) {
            needle = argv[++i];
        } else if (!strcmp(argv[i], "--find") && i + 1 < argc) {
            find = argv[++i];
        } else if (!strcmp(argv[i], "--read") && i + 2 < argc) {
            read_addr = strtoull(argv[++i], NULL, 16);
            read_len  = (size_t)strtoull(argv[++i], NULL, 0);
            have_read = 1;
        } else if (!strcmp(argv[i], "--max") && i + 1 < argc) {
            max_scan = strtoull(argv[++i], NULL, 0) << 20;
        } else if (argv[i][0] != '-') {
            needle = argv[i];
        } else {
            fprintf(stderr, "memprobe: unknown option %s\n", argv[i]);
            usage(argv[0]);
            return 1;
        }
    }

    // --list: dump processes and stop.
    if (list) {
        struct proc_entry* v = NULL;
        int n = list_pids(&v);
        if (n < 0) {
            fprintf(stderr, "memprobe: cannot list processes: %s\n", strerror(errno));
            return 2;
        }
        printf("%d process(es):\n", n);
        for (int i = 0; i < n; ++i) {
            if (v[i].pid <= 0) continue;
            char path[512];
            pid_path(v[i].pid, path, sizeof path);
            printf("  %5d  %-16s  %s\n", (int)v[i].pid, v[i].comm, path);
        }
        free(v);
        return 0;
    }

    // Pick the target.
    pid_t pid = 0;
    if (self) {
        pid = getpid();
    } else if (want_pid > 0) {
        pid = want_pid;
    } else {
        struct proc_entry* v = NULL;
        int n = list_pids(&v);
        if (n < 0) {
            fprintf(stderr, "memprobe: cannot list processes: %s\n", strerror(errno));
            return 2;
        }
        for (int i = 0; i < n; ++i) {
            if (v[i].pid <= 0) continue;
            char path[512];
            pid_path(v[i].pid, path, sizeof path);
            if (ci_contains(v[i].comm, needle) || ci_contains(path, needle)) {
                if (!pid) {
                    pid = v[i].pid;
                    printf("[find] pid=%d comm=%s path=%s\n", (int)pid, v[i].comm, path);
                }
            }
        }
        free(v);
        if (!pid) {
            fprintf(stderr, "memprobe: no process matched '%s' (try --list)\n", needle);
            return 3;
        }
    }

    // Obtain the task port. This is the gate the whole port depends on.
    mach_port_t task = MACH_PORT_NULL;
    kern_return_t kr;
    if (self) {
        task = mach_task_self();
        kr   = KERN_SUCCESS;
    } else {
        task_for_pid_fn tfp = load_task_for_pid();
        kr = tfp ? tfp(mach_task_self(), pid, &task) : KERN_FAILURE;
    }
    printf("[task_for_pid] pid=%d -> kr=%d (%s)\n", (int)pid, kr, kern_str(kr));
    if (kr != KERN_SUCCESS) {
        fprintf(stderr,
                "  hint: run as root (uid=%d) and make sure the jailbreak's\n"
                "  taskgated/AMFI bypass is active (Dopamine, palera1n, ...).\n"
                "  On iOS 15+ a stock root is often not enough: the caller needs\n"
                "  the platform task-port entitlement. The probe is meant to show\n"
                "  exactly which stage fails.\n",
                (int)getuid());
        return 4;
    }

    // Regions.
    struct region_stats rs;
    memset(&rs, 0, sizeof rs);
    rs.showAll = show_all;
    int nr = walk_regions(task, region_cb_stats, &rs);
    printf("[regions] count=%d mapped=%llu MB readable=%llu MB first_read=0x%llx first_exec=0x%llx\n",
           nr, (unsigned long long)(rs.mapped >> 20), (unsigned long long)(rs.readable >> 20),
           (unsigned long long)rs.firstReadable, (unsigned long long)rs.firstExec);
    if (nr == 0) {
        fprintf(stderr, "memprobe: mach_vm_region_recurse returned no regions\n");
        return 5;
    }

    // Sample read: prefer the executable region (main image header).
    int read_ok = 0;
    mach_vm_address_t sample = rs.firstExec ? rs.firstExec : rs.firstReadable;
    if (sample) {
        unsigned char buf[64];
        if (read_at(task, sample, buf, sizeof buf)) {
            printf("[read] 0x%llx:", (unsigned long long)sample);
            for (int i = 0; i < 16; ++i) printf(" %02x", buf[i]);
            printf("  (%s)\n", magic_name(buf, 16));
            read_ok = 1;
        } else {
            fprintf(stderr, "[read] FAILED at 0x%llx\n", (unsigned long long)sample);
        }
    } else {
        fprintf(stderr, "[read] no readable region\n");
    }

    // --find: the offset-scan primitive.
    if (find && find[0]) {
        printf("[find] \"%s\" (cap %llu MB)\n", find, (unsigned long long)(max_scan >> 20));
        struct scan_ctx sc;
        memset(&sc, 0, sizeof sc);
        sc.pat     = (const unsigned char*)find;
        sc.patlen  = strlen(find);
        sc.cap     = max_scan;
        sc.maxhits = 64;

        size_t buflen = (1u << 20) + sc.patlen + 16;
        sc.buf    = (unsigned char*)malloc(buflen);
        sc.bufcap = sc.buf ? buflen : 0;
        if (!sc.buf)
            fprintf(stderr, "[find] out of memory for scan buffer\n");

        walk_regions(task, scan_cb, &sc);
        free(sc.buf);
        printf("[find] %d hit(s), scanned %llu MB\n",
               sc.hits, (unsigned long long)(sc.scanned >> 20));
        if (sc.hits) read_ok = 1;
    }

    // --read: hexdump.
    if (have_read) {
        if (read_len == 0) read_len = 64;
        unsigned char* buf = (unsigned char*)malloc(read_len);
        if (!buf) return 1;
        if (read_at(task, (mach_vm_address_t)read_addr, buf, read_len)) {
            for (size_t off = 0; off < read_len; off += 16) {
                printf("  %016llx:", (unsigned long long)(read_addr + off));
                size_t n = read_len - off < 16 ? read_len - off : 16;
                for (size_t i = 0; i < n; ++i) printf(" %02x", buf[off + i]);
                printf("\n");
            }
            read_ok = 1;
        } else {
            fprintf(stderr, "[read] FAILED at 0x%llx (%zu bytes)\n",
                    (unsigned long long)read_addr, read_len);
        }
        free(buf);
    }

    if (task != mach_task_self()) mach_port_deallocate(mach_task_self(), task);
    return read_ok ? 0 : 6;
}
