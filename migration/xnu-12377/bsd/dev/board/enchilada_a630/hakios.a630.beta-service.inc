/* SPDX-License-Identifier: MIT
 * Beta 1: Enchilada's existing SID0/CB0, ring and GMU stay in place.
 * Shared HakiosGPU serializes all address/map/submission calls with gGPULock.
 * Synchronous, bounded submissions deliberately trade throughput for an
 * observable first iOS interface. No speculative reset or PAS shutdown.
 */
#include "hakios.a630.beta-memory.h"
extern void HakiosGPUStart(void);
static struct a630_beta_allocator a630_beta_allocator;
/* Multi-root table declarations below. */
static bool a630_beta_service, a630_beta_faulted, a630_beta_stopped;
static uint32_t a630_beta_issued, a630_beta_completed;
static uint64_t a630_beta_elapsed;
static uint32_t a630_beta_submissions;
uint32_t gpu_log;

/* HAKIOS_A630_VA_V2: CB0 uses 39-bit input, 4 KiB granules. Keep existing
 * root[0], and own only previously empty root descriptors below 4 GiB. */
#define A630_BETA_ROOTS 4u
#define A630_BETA_L3_COUNT (A630_BETA_ROOTS * 512u)
static uint64_t *a630_beta_l2[A630_BETA_ROOTS];
static uint64_t *a630_beta_l3[A630_BETA_L3_COUNT];
static uint16_t a630_beta_dirty_first[A630_BETA_L3_COUNT];
static uint16_t a630_beta_dirty_last[A630_BETA_L3_COUNT]; /* exclusive, 0=clean */
static uint16_t a630_beta_dirty_list[A630_BETA_L3_COUNT];
static unsigned a630_beta_dirty_count;

static bool a630_beta_init_aperture(void)
{
    if (a630_beta_allocator.limit) return true;
    if (!a630_a097_smmu_ready || !a630_a072_root_va || !a630_a072_l2_va) return false;
    uint64_t *root=(uint64_t *)(uintptr_t)a630_a072_root_va;
    uint64_t pa=kvtophys(a630_a072_l2_va);
    if (!pa || (pa&4095) || pa>=A630_A097_GPU_PHYS_LIMIT ||
        root[0]!=(pa|A630_A097_GPU_PTE_TABLE)) return false;
    a630_beta_l2[0]=(uint64_t *)(uintptr_t)a630_a072_l2_va;
    unsigned n=1;
    while (n<A630_BETA_ROOTS && !root[n]) n++;
    a630_beta_allocator.limit=(uint64_t)n<<30;
    a630_note("a630: beta VA V2: aperture [%#llx,%#llx), %u MiB; %u slots\n",
        (unsigned long long)A630_BETA_VA_START,
        (unsigned long long)a630_beta_allocator.limit,
        (unsigned)((a630_beta_allocator.limit-A630_BETA_VA_START)>>20), A630_BETA_ALLOCS);
    return true;
}

static uint64_t *a630_beta_get_l2(unsigned n)
{
    if (n>=A630_BETA_ROOTS || ((uint64_t)n<<30)>=a630_beta_allocator.limit) return NULL;
    if (a630_beta_l2[n]) return a630_beta_l2[n];
    uint64_t *root=(uint64_t *)(uintptr_t)a630_a072_root_va;
    if (root[n]) return NULL; /* never replace a mapping not owned by beta */
    uint64_t pa=0;
    uint64_t *table=a630_a072_new_table(&pa);
    if (!table || !pa || (pa&4095) || pa>=A630_A097_GPU_PHYS_LIMIT) return NULL;
    a630_a072_clean_to_memory((vm_offset_t)table,4096);
    root[n]=pa|A630_A097_GPU_PTE_TABLE;
    a630_a072_clean_to_memory((vm_offset_t)&root[n],8);
    a630_beta_l2[n]=table;
    return table;
}

static void a630_beta_dirty(unsigned i, unsigned slot)
{
    if (!a630_beta_dirty_last[i]) {
        a630_beta_dirty_list[a630_beta_dirty_count++]=(uint16_t)i;
        a630_beta_dirty_first[i]=(uint16_t)slot;
        a630_beta_dirty_last[i]=(uint16_t)(slot+1);
    } else {
        if (slot<a630_beta_dirty_first[i]) a630_beta_dirty_first[i]=(uint16_t)slot;
        if (slot+1>a630_beta_dirty_last[i]) a630_beta_dirty_last[i]=(uint16_t)(slot+1);
    }
}

static void a630_beta_publish_leaves(void)
{
    for (unsigned j=0;j<a630_beta_dirty_count;j++) {
        unsigned i=a630_beta_dirty_list[j];
        unsigned lo=a630_beta_dirty_first[i], hi=a630_beta_dirty_last[i];
        a630_a072_clean_to_memory((vm_offset_t)&a630_beta_l3[i][lo],(hi-lo)*8);
        a630_beta_dirty_last[i]=0;
    }
    a630_beta_dirty_count=0;
}


static bool
a630_beta_tlb_sync(void)
{
    uint32_t cb0=A630_A093_SMMU_CB_BASE;
    a630_a093_barrier();
    a630_a072_smmu_write(cb0+A630_A072_SMMU_CB_TLBIASID,0);
    a630_a072_smmu_write(cb0+A630_A072_SMMU_CB_TLBSYNC,1);
    for (unsigned us=0;us<100000;us+=10) {
        if (!(a630_a072_cb_read(cb0,A630_A07_SMMU_CB_TLBSTATUS)&1)) return true;
        delay_for_interval(10,NSEC_PER_USEC);
    }
    a630_beta_faulted=true;
    a630_note("a630: beta: CB0 TLB sync timed out; further GPU work disabled\n");
    return false;
}

static bool
a630_beta_map_page(uint64_t address, uint64_t phys, bool read_only)
{
    const bool diagnostic = !a630_beta_service;
    if (a630_beta_faulted || !a630_a097_smmu_ready ||
        ((address|phys)&4095) || !phys ||
        phys>=A630_A097_GPU_PHYS_LIMIT) return false;

    if (diagnostic) {
        if (address<0x03000000ull ||
            address>=0x03200000ull) return false;
    } else {
        if (address<A630_BETA_VA_START ||
            address>=a630_beta_allocator.limit) return false;
    }
    unsigned l2_index=(unsigned)(address>>21), slot=(unsigned)((address>>12)&511);
    uint64_t *l2=diagnostic
        ? (uint64_t *)(uintptr_t)a630_a072_l2_va
        : a630_beta_get_l2((unsigned)(address>>30));
    if (!l2 || l2_index>=A630_BETA_L3_COUNT) return false;
    unsigned local=l2_index&511u;
    if (!a630_beta_l3[l2_index]) {
        // Never overwrite the ring, firmware, scratch or alpha render target.
        if (l2[local]) return false;
        uint64_t pa=0;
        uint64_t *table=a630_a072_new_table(&pa);
        if (!table || !pa || (pa&4095) || pa>=A630_A097_GPU_PHYS_LIMIT) return false;
        a630_a072_clean_to_memory((vm_offset_t)table,4096);
        a630_beta_l3[l2_index]=table;
        l2[local]=pa|A630_A097_GPU_PTE_TABLE;
        if (diagnostic)
            a630_a072_clean_to_memory(a630_a072_l2_va,4096);
        else
            a630_a072_clean_to_memory((vm_offset_t)&l2[local],8);
    }
    uint64_t *entry=&a630_beta_l3[l2_index][slot];
    if (*entry) return false;
    *entry=phys|A630_A097_GPU_PTE_ATTR|(read_only?A630_A097_GPU_PTE_READ_ONLY:0);
    if (diagnostic)
        a630_a072_clean_to_memory((vm_offset_t)entry,sizeof(*entry));
    else
        a630_beta_dirty(l2_index,slot);
    return true;
}

static bool
a630_beta_mapped_range(uint64_t address, uint64_t bytes)
{
    if (!a630_beta_address_find(&a630_beta_allocator,address,bytes)) return false;
    uint64_t end=address+bytes;
    for (uint64_t p=address&~4095ull;p<end;p+=4096) {
        unsigned i=(unsigned)(p>>21);
        if (!a630_beta_l3[i] || !a630_beta_l3[i][(p>>12)&511]) return false;
    }
    return true;
}

bool hakios_gpu_ready(void) { return a630_beta_service; }
bool
hakios_gpu_parameter(uint32_t which, uint64_t *value)
{
    if (!value) return false;
    switch (which) {
    case 1: *value=630; break;
    case 2: *value=1024*1024; break;
    case 3: *value=0x06030001; break; // Enchilada raw DT ID, not GMU's packed ID
    case 4: *value=414000000; break; // beta fixed bring-up clock, no DVFS claim
    case 5: *value=mach_absolute_time(); break;
    case 6: *value=0x100000; break;
    case 7: *value=1; break;
    case 8: case 9: case 10: case 0x11: *value=0; break; // no reset recovery
    case 0x10: *value=15; break;
    case 0x12: *value=6; break;
    case 0x13: *value=0; break;
    default: return false;
    }
    return true;
}
uint64_t hakios_gpu_address(uint64_t size) {
    if (!a630_beta_service || a630_beta_faulted || a630_beta_stopped) return 0;
    if (!a630_beta_init_aperture()) return 0;
    return a630_beta_address_alloc(&a630_beta_allocator,size);
}
void hakios_gpu_address_free(uint64_t address,uint64_t size) {
    // On a timeout an IB may still be fetching. Never recycle its IOVA.
    if (a630_beta_faulted) return;
    (void)a630_beta_address_release(&a630_beta_allocator,address,size);
}
bool hakios_gpu_map(uint64_t address,uint64_t phys,bool read_only) {
    return !a630_beta_stopped && a630_beta_address_find(&a630_beta_allocator,address,4096) &&
        a630_beta_map_page(address,phys,read_only);
}
void hakios_gpu_mapped(void) { a630_beta_publish_leaves(); (void)a630_beta_tlb_sync(); }
void hakios_gpu_unmap(uint64_t address,uint64_t size) {
    if (a630_beta_faulted || (address&4095) || (size&4095) ||
        !a630_beta_address_find(&a630_beta_allocator,address,size)) return;
    for (uint64_t p=address;p<address+size;p+=4096) {
        uint64_t *table=a630_beta_l3[p>>21];
        if (!table) continue;
        table[(p>>12)&511]=0;
        a630_beta_dirty((unsigned)(p>>21),(unsigned)((p>>12)&511));
    }
    a630_beta_publish_leaves();
    (void)a630_beta_tlb_sync();
}
void hakios_gpu_to_memory(void *start,uint64_t size) {
    uintptr_t at=(uintptr_t)start;
    if (start && size && size<=UINTPTR_MAX-at) {
        uintptr_t end=at+size;
        for (at&=~(uintptr_t)63;at<end;at+=64) __asm__ volatile("dc civac, %0"::"r"(at):"memory");
    }
    a630_a093_barrier();
}

void hakios_gpu_report(const char *why) {
    a630_note("a630: beta: %s issued=%u completed=%u latched_fault=%u\n",
        why?why:"snapshot",a630_beta_issued,a630_beta_completed,a630_beta_faulted);
    a630_note("a630: beta: RPTR=%u WPTR=%u RBBM=%#x CPFAULT=%#x\n",
        a630_a097_gpu_rd(A630_A097_CP_RB_RPTR),a630_a097_gpu_rd(A630_A097_CP_RB_WPTR),
        a630_a097_gpu_rd(A630_A097_CP_RBBM_STATUS),a630_a097_gpu_rd(A630_A097_CP_HW_FAULT));
}
static uint64_t a630_beta_pending_began;
uint32_t
hakios_gpu_submit(const uint64_t *addresses,const uint32_t *words,uint32_t count)
{
    if (!a630_beta_service || a630_beta_faulted || a630_beta_stopped || !addresses || !words || !count || count>128) return 0;
    for (unsigned i=0;i<count;i++) {
        if ((addresses[i]&3) || !words[i] || words[i]>0xfffff ||
            !a630_beta_mapped_range(addresses[i],4ull*words[i])) return 0;
    }
    // Submissions are asynchronous now: earlier ones may still be on the ring, so
    // reserve room against the read pointer; a wrap must never overwrite unread
    // commands.
    uint32_t room=(a630_a097_gpu_rd(A630_A097_CP_RB_RPTR)+A630_A097_GPU_RING_WORDS-a630_a097_ring_write-1)%A630_A097_GPU_RING_WORDS;
    if (room<4*count+16) return 0;
    // Do not wrap fence numbers in this first beta. Completed means successful
    // cache flush, never a reset or a submission that timed out.
    if (a630_beta_issued==0x7fffffffu) return 0;
    uint32_t fence=++a630_beta_issued;
    uint32_t first=a630_a097_ring_write;
    for (unsigned i=0;i<count;i++) {
        a630_a097_ring_command(0x3f,3); // CP_INDIRECT_BUFFER
        a630_a097_ring_word((uint32_t)addresses[i]);
        a630_a097_ring_word((uint32_t)(addresses[i]>>32));
        a630_a097_ring_word(words[i]);
    }
    a630_a097_ring_command(0x26,0); // WFI before completing the submission
    a630_a097_ring_command(0x46,4); // CACHE_FLUSH_TS, with an explicit fence value
    a630_a097_ring_word(0x04);
    a630_a097_ring_word((uint32_t)(A630_A097_GPU_SCRATCH_IOVA+64));
    a630_a097_ring_word(0); a630_a097_ring_word(fence);
    uint32_t end=a630_a097_ring_write;
    if (end>=first) {
        a630_a093_cache_clean(a630_a097_ring.va+4u*first,4u*(end-first));
    } else {
        a630_a093_cache_clean(a630_a097_ring.va+4u*first,4u*(A630_A097_GPU_RING_WORDS-first));
        a630_a093_cache_clean(a630_a097_ring.va,4u*end);
    }
    a630_a097_ring_sent=end;
    a630_a093_barrier();
    a630_a097_gpu_wr(A630_A097_CP_RB_WPTR,end);
    if (a630_beta_completed+1u==fence) a630_beta_pending_began=mach_absolute_time();
    return fence;
}
// The GPU's CACHE_FLUSH_TS leaves the last completed fence in scratch+64.
static void
a630_beta_reap(void)
{
    if (a630_beta_completed>=a630_beta_issued || !a630_a072_scratch_va) return;
    a630_a094_cache_invalidate(a630_a072_scratch_va+64u,64u);
    uint32_t seen=*(volatile uint32_t *)(a630_a072_scratch_va+64u);
    if (seen>a630_beta_completed && seen<=a630_beta_issued) {
        uint64_t ns=0;
        if (a630_beta_pending_began) absolutetime_to_nanoseconds(mach_absolute_time()-a630_beta_pending_began,&ns);
        a630_beta_elapsed+=ns/1000; a630_beta_submissions+=seen-a630_beta_completed;
        a630_beta_completed=seen;
        a630_beta_pending_began=seen<a630_beta_issued?mach_absolute_time():0;
        return;
    }
    if (a630_beta_faulted) return;
    if (a630_a097_gpu_rd(A630_A097_CP_HW_FAULT)!=0u) {
        a630_beta_faulted=true; hakios_gpu_report("CP fault while waiting; reboot required"); return;
    }
    uint64_t ns=0;
    if (a630_beta_pending_began) absolutetime_to_nanoseconds(mach_absolute_time()-a630_beta_pending_began,&ns);
    if (ns/1000>=A630_A097_CP_IDLE_TIMEOUT_US) {
        a630_beta_faulted=true; hakios_gpu_report("submission timeout; reboot required");
    }
}
bool hakios_gpu_done(uint32_t fence) {
    if (!fence) return false;
    if (fence>a630_beta_completed) a630_beta_reap();
    return fence<=a630_beta_completed;
}
uint32_t hakios_gpu_last(void) { return a630_beta_issued; }
void hakios_gpu_worked(uint64_t *us,uint32_t *count,uint32_t by[7]) {
    if (us) *us=a630_beta_elapsed;
    if (count) *count=a630_beta_submissions;
    if (by) { bzero(by,7*sizeof(*by)); by[6]=a630_beta_submissions; }
    a630_beta_elapsed=0; a630_beta_submissions=0;
}
void hakios_adreno_quiesce(void) { a630_beta_stopped=true; }
void hakios_adreno_stop(void) { a630_beta_stopped=true; }
void hakios_adreno_minute(void) {}
void hakios_gpu_stop(void) { a630_beta_stopped=true; }
