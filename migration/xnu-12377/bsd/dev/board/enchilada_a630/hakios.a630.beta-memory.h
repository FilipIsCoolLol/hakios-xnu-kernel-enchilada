/* SPDX-License-Identifier: MIT
 * Pure address bookkeeping, shared by the kernel and host boundary tests.
 * One lower L1 entry (1 GiB) is already owned by the validated CB0 context.
 */
#ifndef HAKIOS_A630_BETA_MEMORY_H
#define HAKIOS_A630_BETA_MEMORY_H
#include <stdint.h>
#include <stdbool.h>
#define A630_BETA_VA_START 0x10000000ull
#define A630_BETA_VA_END   0x100000000ull
#define A630_BETA_VA_OLD_END 0x40000000ull
/* HAKIOS_A630_VA_V2 */
#define A630_BETA_ALLOCS 16384u
struct a630_beta_allocation { uint64_t address, bytes, span; };
struct a630_beta_allocator {
    struct a630_beta_allocation entries[A630_BETA_ALLOCS];
    unsigned count;
    uint64_t limit; /* exclusive runtime aperture; zero = default in host tests */
};
static inline uint64_t
a630_beta_address_alloc(struct a630_beta_allocator *a, uint64_t bytes)
{
    const uint64_t end=a->limit ? a->limit : A630_BETA_VA_END;
    if (end>A630_BETA_VA_END || end<=A630_BETA_VA_START ||
        !bytes || (bytes & 4095) || bytes>end-A630_BETA_VA_START ||
        a->count>=A630_BETA_ALLOCS) return 0;
    const uint64_t span=(bytes+65535)&~65535ull;
    uint64_t at=A630_BETA_VA_START, best=0, best_gap=UINT64_MAX;
    unsigned slot=0;
    /* Best-fit: preserve the large tail for large BOs, reuse small holes first. */
    for (unsigned i=0;i<=a->count;i++) {
        uint64_t next=i<a->count?a->entries[i].address:end;
        if (next<at || next>end) return 0;
        uint64_t gap=next-at;
        if (span<=gap && gap<best_gap) {
            best=at; best_gap=gap; slot=i;
            if (gap==span) break;
        }
        if (i<a->count) {
            if (a->entries[i].span>end-next) return 0;
            at=next+a->entries[i].span;
        }
    }
    if (!best) return 0;
    for (unsigned i=a->count;i>slot;i--) a->entries[i]=a->entries[i-1];
    a->entries[slot]=(struct a630_beta_allocation){best,bytes,span};
    a->count++;
    return best;
}
static inline const struct a630_beta_allocation *
a630_beta_address_find(const struct a630_beta_allocator *a, uint64_t address, uint64_t bytes)
{
    if (!bytes) return 0;
    unsigned first=0, last=a->count;
    while (first<last) {
        unsigned mid=first+(last-first)/2;
        if (a->entries[mid].address<=address) {
            first=mid+1;
        } else {
            last=mid;
        }
    }
    if (first==0) return 0;
    const struct a630_beta_allocation *b=&a->entries[first-1];
    return bytes<=b->bytes && address-b->address<=b->bytes-bytes ? b : 0;
}
static inline bool
a630_beta_address_release(struct a630_beta_allocator *a, uint64_t address, uint64_t bytes)
{
    const struct a630_beta_allocation *b=a630_beta_address_find(a,address,bytes);
    if (!b || b->address!=address || b->bytes!=bytes) return false;
    unsigned slot=(unsigned)(b-a->entries);
    for (unsigned i=slot+1;i<a->count;i++) a->entries[i-1]=a->entries[i];
    a->count--;
    return true;
}
#endif
