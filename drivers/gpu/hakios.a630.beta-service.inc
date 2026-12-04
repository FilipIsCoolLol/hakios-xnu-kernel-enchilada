/* SPDX-License-Identifier: MIT
 * Beta 1: Enchilada's existing SID0/CB0, ring and GMU stay in place.
 * Shared HakiosGPU serializes all address/map/submission calls with gGPULock.
 * Synchronous, bounded submissions deliberately trade throughput for an
 * observable first iOS interface. No speculative reset or PAS shutdown.
 */
#include "hakios.a630.beta-memory.h"
extern void HakiosGPUStart(void);
static struct a630_beta_allocator a630_beta_allocator;
static uint64_t *a630_beta_l3[512];
static bool a630_beta_service, a630_beta_faulted, a630_beta_stopped;
static uint32_t a630_beta_issued, a630_beta_completed;
static uint64_t a630_beta_elapsed;
static uint32_t a630_beta_submissions;
uint32_t gpu_log;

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
    if (a630_beta_faulted || !a630_a097_smmu_ready || address>=A630_BETA_VA_END ||
        ((address|phys)&4095) || !phys || phys>=A630_A097_GPU_PHYS_LIMIT) return false;
    unsigned l2_index=(unsigned)(address>>21), slot=(unsigned)((address>>12)&511);
    uint64_t *l2=(uint64_t *)(uintptr_t)a630_a072_l2_va;
    if (!a630_beta_l3[l2_index]) {
        // Never overwrite the ring, firmware, scratch or alpha render target.
        if (l2[l2_index]) return false;
        uint64_t pa=0;
        uint64_t *table=a630_a072_new_table(&pa);
        if (!table || !pa || pa>=A630_A097_GPU_PHYS_LIMIT) return false;
        a630_a072_clean_to_memory((vm_offset_t)table,4096);
        a630_beta_l3[l2_index]=table;
        l2[l2_index]=pa|A630_A097_GPU_PTE_TABLE;
        a630_a072_clean_to_memory(a630_a072_l2_va,4096);
    }
    uint64_t *entry=&a630_beta_l3[l2_index][slot];
    if (*entry) return false;
    *entry=phys|A630_A097_GPU_PTE_ATTR|(read_only?A630_A097_GPU_PTE_READ_ONLY:0);
    a630_a072_clean_to_memory((vm_offset_t)entry,sizeof(*entry));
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
void hakios_gpu_mapped(void) { (void)a630_beta_tlb_sync(); }
void hakios_gpu_unmap(uint64_t address,uint64_t size) {
    if (a630_beta_faulted || (address&4095) || (size&4095) ||
        !a630_beta_address_find(&a630_beta_allocator,address,size)) return;
    for (uint64_t p=address;p<address+size;p+=4096) {
        uint64_t *table=a630_beta_l3[p>>21];
        if (!table) continue;
        table[(p>>12)&511]=0;
        a630_a072_clean_to_memory((vm_offset_t)&table[(p>>12)&511],8);
    }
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
    a630_note("a630: beta: %s issued=%u completed=%u latched_fault=%u RPTR=%u WPTR=%u RBBM=%#x CPFAULT=%#x\n",
        why?why:"snapshot",a630_beta_issued,a630_beta_completed,a630_beta_faulted,
        a630_a097_gpu_rd(A630_A097_CP_RB_RPTR),a630_a097_gpu_rd(A630_A097_CP_RB_WPTR),
        a630_a097_gpu_rd(A630_A097_CP_RBBM_STATUS),a630_a097_gpu_rd(A630_A097_CP_HW_FAULT));
}
uint32_t
hakios_gpu_submit(const uint64_t *addresses,const uint32_t *words,uint32_t count)
{
    if (!a630_beta_service || a630_beta_faulted || a630_beta_stopped || !addresses || !words || !count || count>128) return 0;
    for (unsigned i=0;i<count;i++) {
        if ((addresses[i]&3) || !words[i] || words[i]>0xfffff ||
            !a630_beta_mapped_range(addresses[i],4ull*words[i])) return 0;
    }
    // Previous calls are synchronous, so the ring must be empty. Reserve room
    // before writing any packet; a wrap must never overwrite unread commands.
    uint32_t room=(a630_a097_gpu_rd(A630_A097_CP_RB_RPTR)+A630_A097_GPU_RING_WORDS-a630_a097_ring_write-1)%A630_A097_GPU_RING_WORDS;
    if (room<4*count+16) return 0;
    // Do not wrap fence numbers in this first beta. Completed means successful
    // cache flush, never a reset or a submission that timed out.
    if (a630_beta_issued==0x7fffffffu) return 0;
    uint32_t fence=++a630_beta_issued;
    uint64_t began=mach_absolute_time();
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
    if (!a630_a097_ring_run("beta iOS submission")) {
        a630_beta_faulted=true;
        hakios_gpu_report("submission timeout/fault; reboot required");
        // Return its real fence so HakiosGPU keeps the submitted memory pinned.
        return fence;
    }
    a630_a094_cache_invalidate(a630_a072_scratch_va,4096);
    if (*(volatile uint32_t *)(a630_a072_scratch_va+64)!=fence) {
        a630_beta_faulted=true; hakios_gpu_report("missing fence write"); return fence;
    }
    uint64_t ns=0; absolutetime_to_nanoseconds(mach_absolute_time()-began,&ns);
    a630_beta_elapsed+=ns/1000; a630_beta_submissions++;
    a630_beta_completed=fence;
    return fence;
}
bool hakios_gpu_done(uint32_t fence) { return fence && fence<=a630_beta_completed; }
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
