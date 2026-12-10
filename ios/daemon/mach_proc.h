// ios/daemon/mach_proc.h
//
// iOS platform layer: the Mach equivalents of the Android daemon's
// /proc + pread64/process_vm_readv code paths.

#ifndef MLESP_IOS_MACH_PROC_H
#define MLESP_IOS_MACH_PROC_H

#include <mach/mach.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

// Same bit values as MLRD_PROT_* in shared/Protocol.h.
#define MLESP_PROT_R 1u
#define MLESP_PROT_W 2u
#define MLESP_PROT_X 4u

typedef struct {
    pid_t pid;
    char  comm[32];
} mlesp_proc;

// Process enumeration (KERN_PROC_ALL). Returns a malloc'd array, or -1.
int mlesp_list_procs(mlesp_proc** out);

// Resolve a name to a pid the way the Android server resolves cmdline:
// exact match first, then case-insensitive substring over comm and path.
// Accepts Android-style names like "com.mobile.legends:UnityKillsMe" and
// maps the bundle id onto the iOS executable name.
pid_t mlesp_find_pid(const char* name);

// task_for_pid wrapper. Returns 0 on success, kern_return_t otherwise.
kern_return_t mlesp_task_open(pid_t pid, mach_port_t* task_out);
void          mlesp_task_close(mach_port_t task);

// vm_read_overwrite, exact-length semantics (same as pread64 on /proc/<pid>/mem).
// Returns 1 only when all `len` bytes were read; on partial success the
// prefix is still copied.
int mlesp_read(mach_port_t task, uint64_t addr, void* out, size_t len);

typedef void (*mlesp_region_cb)(uint64_t base, uint64_t size, uint32_t prot, void* ctx);

// Walk every mapped region, descending into submaps. prot uses MLESP_PROT_*.
int mlesp_regions(mach_port_t task, mlesp_region_cb cb, void* ctx);

// Find a loaded image by path substring and return its span:
// base = lowest mapped segment, size = highest end - base. This matches the
// meaning of `module_range` on Android (lowest..highest mapping of the file).
int mlesp_module_range(mach_port_t task, pid_t pid, const char* name,
                       uint64_t* base, uint64_t* size);

const char* mlesp_kern_str(kern_return_t kr);

#endif
