/* SPDX-License-Identifier: MIT
 * Pure address bookkeeping, shared by the kernel and host boundary tests.
 * One lower L1 entry (1 GiB) is already owned by the validated CB0 context.
 */
#ifndef HAKIOS_A630_BETA_MEMORY_H
#define HAKIOS_A630_BETA_MEMORY_H
#include <stdint.h>
#include <stdbool.h>
#define A630_BETA_VA_START 0x10000000ull
#define A630_BETA_VA_END   0x40000000ull
#define A630_BETA_ALLOCS 1024u
struct a630_beta_allocation { uint64_t address, bytes, span; };
struct a630_beta_allocator {
    struct a630_beta_allocation entries[A630_BETA_ALLOCS];
    unsigned count;
};
static inline uint64_t
a630_beta_address_alloc(struct a630_beta_allocator *a, uint64_t bytes)
{
    if (!bytes || (bytes & 4095) || bytes > A630_BETA_VA_END-A630_BETA_VA_START || a->count>=A630_BETA_ALLOCS) return 0;
    uint64_t span=(bytes+65535)&~65535ull, at=A630_BETA_VA_START;
    unsigned slot=0;
    for (;slot<a->count;slot++) {
        if (span<=a->entries[slot].address-at) break;
        at=a->entries[slot].address+a->entries[slot].span;
    }
    if (span>A630_BETA_VA_END-at) return 0;
    for (unsigned i=a->count;i>slot;i--) a->entries[i]=a->entries[i-1];
    a->entries[slot]=(struct a630_beta_allocation){at,bytes,span};
    a->count++;
    return at;
}
static inline const struct a630_beta_allocation *
a630_beta_address_find(const struct a630_beta_allocator *a, uint64_t address, uint64_t bytes)
{
    if (!bytes) return 0;
    for (unsigned i=0;i<a->count;i++) {
        const struct a630_beta_allocation *b=&a->entries[i];
        if (address>=b->address && bytes<=b->bytes && address-b->address<=b->bytes-bytes) return b;
    }
    return 0;
}
static inline bool
a630_beta_address_release(struct a630_beta_allocator *a, uint64_t address, uint64_t bytes)
{
    for (unsigned i=0;i<a->count;i++) if (a->entries[i].address==address && a->entries[i].bytes==bytes) {
        for (unsigned j=i+1;j<a->count;j++) a->entries[j-1]=a->entries[j];
        a->count--; return true;
    }
    return false;
}
#endif
