/*
 * HakiOS Enchilada Adreno 630, Alpha 0.9.6, Stage 16.
 *
 * Diagnostic-only ZAP preflight. It cross-checks the build-time MBN/DTB
 * manifest, confirms that the embedded MBN has the expected byte length, and
 * verifies that Stage 14 GMU startup and Stage 15 HFI remain healthy.
 *
 * No MBN segment is copied. No PAS_MEM_SETUP, PAS_AUTH_AND_RESET, or SCM call
 * is made. GX is not powered. SQE/CP are not started. No GPU work is submitted.
 * The secure ZAP load belongs after GPU hardware and CP/SQE initialization in
 * the A6xx reference sequence; Stage 16 does not attempt to jump ahead.
 */
#ifndef HAKIOS_A630_ALPHA096_INC
#define HAKIOS_A630_ALPHA096_INC

#include "hakios.a630.alpha096.manifest.inc"

static bool a630_a096_stage16_attempted;
static bool a630_a096_stage16_complete;

static void
 a630_a096_stage16(void)
{
    uint32_t requested = 0u;
    uint32_t cb1_fsr;
    uint32_t gx_gdscr;
    uint32_t cb1 = A630_A093_SMMU_CB_BASE + A630_A093_GMU_CB * A630_A093_SMMU_CB_STRIDE;

    if (!a630_a099a_stage_requested(16u))
        return;
    requested = a630_a099a_stage17_request;
    if (a630_a096_stage16_attempted) {
        printf("a630: Alpha 0.9.6: Stage 16 already attempted this boot; refusing to repeat\n");
        return;
    }
    a630_a096_stage16_attempted = true;

    printf("a630: Enchilada Adreno 630 Alpha 0.9.6, requested stage=%u\n", requested);
    printf("a630: Alpha 0.9.6: Stage 16A, verify GMU/HFI prerequisites\n");
    if (!a630_a093_gmu_running || !a630_a093_space_ready ||
        !a630_a094_hfi_handshake_complete || a630_a093_gmu == 0u ||
        a630_a093_gpucc == 0u || a630_a093_smmu == 0u) {
        printf("a630: Alpha 0.9.6: Stage 16A failed; Stage 14 and Stage 15 must both complete first\n");
        return;
    }
    if ((a630_a093_read(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET) & 1u) != 0u ||
        (a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_STATUS) & 1u) == 0u) {
        printf("a630: Alpha 0.9.6: Stage 16A failed; GMU reset/HFI state is not healthy\n");
        return;
    }
    cb1_fsr = a630_a093_read(a630_a093_smmu, cb1 + A630_A093_SMMU_CB_FSR);
    if ((cb1_fsr & ~0x600u) != 0u) {
        printf("a630: Alpha 0.9.6: Stage 16A failed; CB1 FSR=%#x\n", cb1_fsr);
        return;
    }
    gx_gdscr = a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_GX_GDSCR);
    if ((gx_gdscr & A630_A093_POWER_ON) != 0u) {
        printf("a630: Alpha 0.9.6: Stage 16A failed; expected GX OFF, GDSCR=%#x\n", gx_gdscr);
        return;
    }
    if (sizeof(a630_a092_zap_mbn) != A630_A096_MBN_SIZE ||
        sizeof(a630_a092_zap_mdt) != A630_A096_METADATA_BYTES) {
        printf("a630: Alpha 0.9.6: embedded firmware size mismatch: MBN=%llu/%u MDT=%llu/%u\n",
            (unsigned long long)sizeof(a630_a092_zap_mbn), A630_A096_MBN_SIZE,
            (unsigned long long)sizeof(a630_a092_zap_mdt), A630_A096_METADATA_BYTES);
        return;
    }
    printf("a630: Alpha 0.9.6: Stage 16A complete; GMU running, HFI ACKed, CB1 clean, GX OFF\n");

    printf("a630: Alpha 0.9.6: Stage 16B, embedded ZAP MBN manifest\n");
    printf("a630: Alpha 0.9.6: MBN bytes=%u SHA-256=%s ELF machine=%u entry=%#x PHDRs=%u\n",
        A630_A096_MBN_SIZE, A630_A096_MBN_SHA256, A630_A096_ELF_MACHINE,
        A630_A096_ELF_ENTRY, A630_A096_PHNUM);
    printf("a630: Alpha 0.9.6: Stage 16C, Qualcomm metadata layout\n");
    printf("a630: Alpha 0.9.6: header=%u HASH PHDR[%u] offset=%#x paddr=%#x file=%#x\n",
        A630_A096_METADATA_HEADER_BYTES, A630_A096_HASH_PHDR_INDEX,
        A630_A096_HASH_OFFSET, A630_A096_HASH_PADDR, A630_A096_HASH_FILE_BYTES);
    printf("a630: Alpha 0.9.6: HASH mem=%#x flags=%#x align=%#x metadata=%u\n",
        A630_A096_HASH_MEMORY_BYTES, A630_A096_HASH_FLAGS,
        A630_A096_HASH_ALIGNMENT, A630_A096_METADATA_BYTES);
    printf("a630: Alpha 0.9.6: HASH PHDR is metadata, not a PT_LOAD segment\n");

    printf("a630: Alpha 0.9.6: Stage 16D, loadable ELF segments\n");
    printf("a630: Alpha 0.9.6: PT_LOAD count=%u PHDR[%u] file=%#x+%#x\n",
        A630_A096_LOAD_COUNT, A630_A096_LOAD_PHDR_INDEX, A630_A096_LOAD_OFFSET,
        A630_A096_LOAD_FILE_BYTES);
    printf("a630: Alpha 0.9.6: PT_LOAD mem=%#x paddr=%#x flags=%#x align=%#x\n",
        A630_A096_LOAD_MEMORY_BYTES, A630_A096_LOAD_PADDR, A630_A096_LOAD_FLAGS,
        A630_A096_LOAD_ALIGNMENT);
    printf("a630: Alpha 0.9.6: Stage 16E, Qualcomm 4 KiB load-span calculation\n");
    printf("a630: Alpha 0.9.6: min=%#x max_aligned=%#x required=%#x bytes\n",
        A630_A096_LOAD_MIN_ADDRESS, A630_A096_LOAD_MAX_ALIGNED, A630_A096_LOAD_SPAN);

    printf("a630: Alpha 0.9.6: Stage 16F, Enchilada GPU reserved-memory bounds\n");
    printf("a630: Alpha 0.9.6: reserved PA=%#llx size=%#llx required=%#x\n",
        (unsigned long long)A630_A096_RESERVED_PA,
        (unsigned long long)A630_A096_RESERVED_SIZE, A630_A096_LOAD_SPAN);
    if ((uint64_t)A630_A096_LOAD_SPAN > A630_A096_RESERVED_SIZE) {
        printf("a630: Alpha 0.9.6: reserved region is too small; secure load remains disabled\n");
        return;
    }

    printf("a630: Alpha 0.9.6: Stage 16G, relocation policy\n");
    if (A630_A096_LOAD_RELOCATABLE != 1u) {
        printf("a630: Alpha 0.9.6: non-relocatable image rejected for this reserved-memory placement\n");
        return;
    }
    printf("a630: Alpha 0.9.6: relocatable image; future PAS_MEM_SETUP span=%#x at reserved PA=%#llx\n",
        A630_A096_LOAD_SPAN, (unsigned long long)A630_A096_RESERVED_PA);
    printf("a630: Alpha 0.9.6: PAS_MEM_SETUP requirement identified only; no SCM call issued\n");

    /* Final read-only invariant: this diagnostic stage must leave GX off. */
    gx_gdscr = a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_GX_GDSCR);
    if ((gx_gdscr & A630_A093_POWER_ON) != 0u) {
        printf("a630: Alpha 0.9.6: GX invariant changed unexpectedly, GDSCR=%#x\n", gx_gdscr);
        return;
    }
    a630_a096_stage16_complete = true;
    printf("a630: Alpha 0.9.6: Stage 16 complete; ZAP layout and PAS relocation preflight passed\n");
    printf("a630: Alpha 0.9.6: no segment writes, PAS calls, GX changes, SQE/CP startup, or GPU work performed\n");
}

#endif /* HAKIOS_A630_ALPHA096_INC */
