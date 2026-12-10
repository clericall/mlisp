// ios/daemon/mach_proc.c
//
// Mach replacements for the Android daemon's platform primitives.
//
//   /proc scan + cmdline        -> sysctl(KERN_PROC_ALL) + proc_pidpath
//   open("/proc/<pid>/mem")     -> task_for_pid
//   pread64                     -> vm_read_overwrite
//   /proc/<pid>/maps            -> vm_region_recurse_64
//   /proc/<pid>/maps + offset   -> TASK_DYLD_INFO + Mach-O LC_SEGMENT_64,
//                                  with a libproc proc_regionfilename fallback

#define _DARWIN_C_SOURCE 1

#include "mach_proc.h"

#include <dlfcn.h>
#include <errno.h>
#include <mach-o/dyld_images.h>
#include <mach-o/loader.h>
#include <mach/task_info.h>
#include <mach/vm_map.h>
#include <mach/vm_prot.h>
#include <mach/vm_region.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/sysctl.h>
#include <unistd.h>

const char* mlesp_kern_str(kern_return_t kr) {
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

static int ci_equal(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (lower_c((unsigned char)*a) != lower_c((unsigned char)*b)) return 0;
        ++a;
        ++b;
    }
    return *a == 0 && *b == 0;
}

// ---------------------------------------------------------------------------
// process listing / resolution
// ---------------------------------------------------------------------------

int mlesp_list_procs(mlesp_proc** out) {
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
    mlesp_proc* v = (mlesp_proc*)calloc((size_t)n, sizeof(*v));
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
    if (!cap) return 0;
    out[0] = 0;

    proc_pidpath_fn fn = load_pidpath();
    if (fn) {
        int rc = fn(pid, out, (uint32_t)cap);
        if (rc > 0) {
            out[cap - 1] = 0;
            return 1;
        }
        out[0] = 0;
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
        if (n >= cap) n = cap - 1;
        if (n) {
            memcpy(out, p, n);
            out[n] = 0;
        }
    }
    free(buf);
    return out[0] != 0;
}

static const char* base_name(const char* path) {
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}

// Score one candidate name against one process. 2 = exact, 1 = substring.
static int match_one(const char* comm, const char* path, const char* needle) {
    if (!needle || !*needle) return 0;
    if (comm && ci_equal(comm, needle)) return 2;
    if (path && *path) {
        if (ci_equal(base_name(path), needle)) return 2;
        if (ci_contains(path, needle)) return 1;
        if (ci_contains(base_name(path), needle)) return 2;
    }
    if (comm && ci_contains(comm, needle)) return 1;
    return 0;
}

pid_t mlesp_find_pid(const char* name) {
    if (!name || !*name) return 0;

    // Android passes "com.mobile.legends:UnityKillsMe"; the iOS executable is
    // "MobileLegends". Try the literal name, the part before ':', and a mapped
    // iOS name for the known bundle id.
    char n1[192];
    snprintf(n1, sizeof n1, "%s", name);
    char* colon = strchr(n1, ':');
    if (colon) *colon = 0;

    const char* aliases[3];
    int         nalias = 0;
    aliases[nalias++] = name;
    if (strcmp(n1, name) != 0) aliases[nalias++] = n1;
    if (ci_contains(name, "mobile.legends") || ci_contains(name, "mobilelegends"))
        aliases[nalias++] = "MobileLegends";

    mlesp_proc* v = NULL;
    int n = mlesp_list_procs(&v);
    if (n < 0) return 0;

    pid_t best_pid   = 0;
    int   best_score = 0;
    pid_t self       = getpid();

    for (int i = 0; i < n; ++i) {
        if (v[i].pid <= 0 || v[i].pid == self) continue;

        char path[1024];
        pid_path(v[i].pid, path, sizeof path);

        for (int a = 0; a < nalias; ++a) {
            int score = match_one(v[i].comm, path, aliases[a]);
            if (score > best_score) {
                best_score = score;
                best_pid   = v[i].pid;
            }
            if (score == 2) break;
        }
        if (best_score == 2) break;
    }

    free(v);
    return best_pid;
}

// ---------------------------------------------------------------------------
// task port + reads
// ---------------------------------------------------------------------------

kern_return_t mlesp_task_open(pid_t pid, mach_port_t* task_out) {
    // Resolve task_for_pid at runtime: the public iOS SDK treats it as a
    // private/unauthorised symbol, but the kernel export exists on every
    // jailbroken device and this keeps the source SDK-version agnostic.
    typedef kern_return_t (*task_for_pid_fn)(mach_port_t, int, mach_port_t*);
    static task_for_pid_fn fn;
    static int tried;

    if (!tried) {
        tried = 1;
        fn = (task_for_pid_fn)dlsym(RTLD_DEFAULT, "task_for_pid");
    }
    if (!fn) return KERN_FAILURE;

    mach_port_t t = MACH_PORT_NULL;
    kern_return_t kr = fn(mach_task_self(), pid, &t);
    if (kr == KERN_SUCCESS) *task_out = t;
    return kr;
}

void mlesp_task_close(mach_port_t task) {
    if (task != MACH_PORT_NULL && task != mach_task_self())
        mach_port_deallocate(mach_task_self(), task);
}

int mlesp_read(mach_port_t task, uint64_t addr, void* out, size_t len) {
    if (!len) return 1;
    if (!out) return 0;

    // The iOS SDK hides mach_vm_read(); vm_read_overwrite is the public,
    // 64-bit-safe equivalent on arm64 and copies straight into our buffer.
    vm_size_t     got = 0;
    kern_return_t kr  = vm_read_overwrite(task, (vm_address_t)addr, (vm_size_t)len,
                                          (vm_address_t)(uintptr_t)out, &got);
    return kr == KERN_SUCCESS && got == (vm_size_t)len;
}

// ---------------------------------------------------------------------------
// region walk
// ---------------------------------------------------------------------------

int mlesp_regions(mach_port_t task, mlesp_region_cb cb, void* ctx) {
    vm_address_t addr     = 0;
    natural_t    depth    = 0;
    int          n        = 0;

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

        uint32_t prot = 0;
        if (info.protection & VM_PROT_READ)    prot |= MLESP_PROT_R;
        if (info.protection & VM_PROT_WRITE)   prot |= MLESP_PROT_W;
        if (info.protection & VM_PROT_EXECUTE) prot |= MLESP_PROT_X;

        cb((uint64_t)addr, (uint64_t)size, prot, ctx);
        ++n;
        addr += size;
    }
    return n;
}

// ---------------------------------------------------------------------------
// module range
// ---------------------------------------------------------------------------

static int read_cstr(mach_port_t task, uint64_t addr, char* out, size_t cap) {
    if (!cap) return 0;
    size_t off = 0;
    out[0] = 0;

    while (off + 1 < cap) {
        unsigned char chunk[64];
        size_t want = cap - 1 - off;
        if (want > sizeof chunk) want = sizeof chunk;

        if (!mlesp_read(task, addr + off, chunk, want)) {
            out[off] = 0;
            return off > 0;
        }
        for (size_t i = 0; i < want; ++i) {
            if (chunk[i] == 0) {
                out[off + i] = 0;
                return 1;
            }
            out[off + i] = (char)chunk[i];
        }
        off += want;
    }
    out[off] = 0;
    return 1;
}

// Read the Mach-O header of a loaded image and return the span of all
// non-__PAGEZERO segments, sliding vmaddr to the actual load address.
static int image_span(mach_port_t task, uint64_t load_addr,
                      uint64_t* out_base, uint64_t* out_size) {
    struct mach_header_64 mh;
    if (!mlesp_read(task, load_addr, &mh, sizeof mh)) return 0;
    if (mh.magic != MH_MAGIC_64) return 0;
    if (mh.ncmds == 0 || mh.sizeofcmds == 0 || mh.sizeofcmds > (1u << 20)) return 0;

    uint64_t lo = UINT64_MAX, hi = 0;
    uint64_t text_vmaddr = 0;
    int      have_text   = 0;

    uint64_t off = load_addr + sizeof mh;
    uint64_t end = off + mh.sizeofcmds;

    for (uint32_t i = 0; i < mh.ncmds && off + sizeof(struct load_command) <= end; ++i) {
        struct load_command lc;
        if (!mlesp_read(task, off, &lc, sizeof lc)) return 0;
        if (lc.cmdsize < sizeof lc || off + lc.cmdsize > end) return 0;

        if (lc.cmd == LC_SEGMENT_64 && lc.cmdsize >= sizeof(struct segment_command_64)) {
            struct segment_command_64 sc;
            if (mlesp_read(task, off, &sc, sizeof sc)) {
                if (strncmp(sc.segname, "__PAGEZERO", sizeof sc.segname) != 0 && sc.vmsize) {
                    if (sc.vmaddr < lo) lo = sc.vmaddr;
                    if (sc.vmaddr + sc.vmsize > hi) hi = sc.vmaddr + sc.vmsize;
                    if (strncmp(sc.segname, "__TEXT", sizeof sc.segname) == 0) {
                        text_vmaddr = sc.vmaddr;
                        have_text   = 1;
                    }
                }
            }
        }
        off += lc.cmdsize;
    }

    if (!have_text || lo == UINT64_MAX || hi <= lo) return 0;

    int64_t slide = (int64_t)load_addr - (int64_t)text_vmaddr;
    uint64_t base = (uint64_t)((int64_t)lo + slide);
    uint64_t size = hi - lo;
    if (!base || size < 0x1000 || size > 0x40000000ull) return 0;

    *out_base = base;
    *out_size = size;
    return 1;
}

static int image_match_score(const char* path, const char* name) {
    if (!path || !name || !*name) return 0;
    if (ci_equal(base_name(path), name)) return 2;   // exact executable name
    if (strstr(path, name)) return 1;
    if (ci_contains(path, name)) return 1;
    return 0;
}

// Primary: walk dyld's image list via TASK_DYLD_INFO. Works for every image
// dyld knows about, including embedded frameworks. Prefers an exact basename
// match so asking for "MobileLegends" does not return a framework that merely
// lives inside MobileLegends.app.
static int module_range_dyld(mach_port_t task, const char* name,
                             uint64_t* base, uint64_t* size) {
    task_dyld_info_data_t tdi;
    mach_msg_type_number_t count = TASK_DYLD_INFO_COUNT;
    kern_return_t kr = task_info(task, TASK_DYLD_INFO, (task_info_t)&tdi, &count);
    if (kr != KERN_SUCCESS) return 0;

    uint64_t info_addr = tdi.all_image_info_addr;
    uint64_t info_size = tdi.all_image_info_size;
    if (!info_addr) return 0;

    struct dyld_all_image_infos ai;
    memset(&ai, 0, sizeof ai);
    size_t want = sizeof ai;
    if (info_size && want > info_size) want = info_size;
    if (want < offsetof(struct dyld_all_image_infos, infoArray) + sizeof(void*)) return 0;
    if (!mlesp_read(task, info_addr, &ai, want)) return 0;
    if (!ai.infoArray || ai.infoArrayCount == 0 || ai.infoArrayCount > 100000) return 0;

    uint64_t arr = (uint64_t)(uintptr_t)ai.infoArray;

    int      best_score = 0;
    uint64_t best_base  = 0, best_size = 0;

    for (uint32_t i = 0; i < ai.infoArrayCount; ++i) {
        struct dyld_image_info di;
        if (!mlesp_read(task, arr + (uint64_t)i * sizeof di, &di, sizeof di)) continue;
        if (!di.imageLoadAddress || !di.imageFilePath) continue;

        char path[1024];
        if (!read_cstr(task, (uint64_t)(uintptr_t)di.imageFilePath, path, sizeof path))
            continue;

        int score = image_match_score(path, name);
        if (score <= best_score) continue;

        uint64_t b = 0, s = 0;
        if (!image_span(task, (uint64_t)(uintptr_t)di.imageLoadAddress, &b, &s)) continue;

        best_score = score;
        best_base  = b;
        best_size  = s;
        if (score == 2) break;
    }

    if (!best_score) return 0;
    *base = best_base;
    *size = best_size;
    return 1;
}

// Fallback: libproc's proc_regionfilename gives the file backing each region,
// which is the direct analogue of matching a path in /proc/<pid>/maps.
typedef int (*proc_regionfilename_fn)(int, uint64_t, void*, uint32_t);

static proc_regionfilename_fn g_prf;
static int                    g_prf_tried;

static proc_regionfilename_fn load_prf(void) {
    if (g_prf_tried) return g_prf;
    g_prf_tried = 1;

    void* h = dlopen("/usr/lib/libproc.dylib", RTLD_LAZY);
    if (!h) h = dlopen("libproc.dylib", RTLD_LAZY);
    if (h) g_prf = (proc_regionfilename_fn)dlsym(h, "proc_regionfilename");
    if (!g_prf) g_prf = (proc_regionfilename_fn)dlsym(RTLD_DEFAULT, "proc_regionfilename");
    return g_prf;
}

struct span_ctx {
    uint64_t lo[3];   // indexed by match score: 2 exact name, 1 substring
    uint64_t hi[3];
};

static int module_range_libproc(mach_port_t task, pid_t pid, const char* name,
                                uint64_t* base, uint64_t* size) {
    proc_regionfilename_fn fn = load_prf();
    if (!fn) return 0;

    // Enumerate regions once, querying each address with the target pid.
    struct span_ctx c;
    memset(&c, 0, sizeof c);

    vm_address_t addr  = 0;
    natural_t    depth = 0;

    for (int guard = 0; guard < 1000000; ++guard) {
        vm_region_submap_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
        vm_size_t              rsize = 0;

        kern_return_t kr = vm_region_recurse_64(task, &addr, &rsize, &depth,
                                                (vm_region_recurse_info_t)&info,
                                                &count);
        if (kr != KERN_SUCCESS) {
            if (depth > 0) { depth--; continue; }
            break;
        }
        if (info.is_submap) { depth++; continue; }
        if (rsize == 0) break;

        char path[1024];
        path[0] = 0;
        if (fn((int)pid, (uint64_t)addr, path, sizeof path) > 0 && path[0]) {
            int score = image_match_score(path, name);
            if (score) {
                if (!c.lo[score] || (uint64_t)addr < c.lo[score])
                    c.lo[score] = (uint64_t)addr;
                if ((uint64_t)addr + (uint64_t)rsize > c.hi[score])
                    c.hi[score] = (uint64_t)addr + (uint64_t)rsize;
            }
        }

        addr += rsize;
    }

    int score = c.lo[2] ? 2 : (c.lo[1] ? 1 : 0);
    if (!score || c.hi[score] <= c.lo[score]) return 0;
    *base = c.lo[score];
    *size = c.hi[score] - c.lo[score];
    return 1;
}

int mlesp_module_range(mach_port_t task, pid_t pid, const char* name,
                       uint64_t* base, uint64_t* size) {
    if (!name || !*name || !base || !size) return -1;

    if (module_range_dyld(task, name, base, size) == 0 &&
        module_range_libproc(task, pid, name, base, size) == 0)
        return -1;
    return 0;
}
