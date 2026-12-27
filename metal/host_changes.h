// SPDX-License-Identifier: MIT
/* Whether anything wrote to a piece of this process's memory since the last look, without reading it.
 *
 * host_watch_begin() makes a copy-on-write copy of the piece. macOS then gives the original a VM object of its own at the
 * first write, by the CPU or by a system call such as read(), and the object's number changes. One VM map entry has one
 * object, and large allocations have an entry per 128 MiB, so a write can also show up in the pieces beside it. The
 * other way around, an unchanged number means no write: memory for which that isn't certain is refused. */
#pragma once
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <stdint.h>

struct host_watch {
    mach_vm_address_t copy; /* 0: not watched */
    uint32_t object;
};

/* The object behind all of [p, p + n) if that is one entry of ordinary memory, else 0. */
static uint32_t host_watch_object(mach_vm_address_t p, uint64_t n) {
    mach_vm_address_t start = p;
    mach_vm_size_t size = 0;
    natural_t depth = 0;
    vm_region_submap_short_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_SUBMAP_SHORT_INFO_COUNT_64;
    if (mach_vm_region_recurse(mach_task_self(), &start, &size, &depth, (vm_region_recurse_info_t)&info, &count) != KERN_SUCCESS ||
        start > p || start + size < p + n || info.is_submap || info.external_pager || info.user_wired_count || info.share_mode != SM_COW)
        return 0;
    return info.object_id;
}

static inline void host_watch_end(struct host_watch *w, uint64_t n) {
    if (w->copy) mach_vm_deallocate(mach_task_self(), w->copy, (n + vm_page_mask) & ~(uint64_t)vm_page_mask);
    w->copy = 0;
}

/* Before the caller reads the piece, so that a write in between isn't missed. */
static inline int host_watch_begin(struct host_watch *w, const void *p, uint64_t n) {
    const mach_vm_address_t at = (mach_vm_address_t)(uintptr_t)p;
    host_watch_end(w, n);
    if (at & vm_page_mask) return 0;
    const uint64_t pages = (n + vm_page_mask) & ~(uint64_t)vm_page_mask;
    vm_prot_t now, most;
    if (mach_vm_remap(mach_task_self(), &w->copy, pages, 0, VM_FLAGS_ANYWHERE, mach_task_self(), at, TRUE, &now, &most,
                      VM_INHERIT_NONE) != KERN_SUCCESS) {
        w->copy = 0;
        return 0;
    }
    /* Shared or wired memory is copied at once or has its copy in another object: the original's number says nothing */
    w->object = host_watch_object(at, pages);
    if (w->object && w->object == host_watch_object(w->copy, pages)) return 1;
    host_watch_end(w, n);
    return 0;
}

static inline int host_watch_unchanged(const struct host_watch *w, const void *p, uint64_t n) {
    return w->copy && host_watch_object((mach_vm_address_t)(uintptr_t)p, (n + vm_page_mask) & ~(uint64_t)vm_page_mask) == w->object;
}
