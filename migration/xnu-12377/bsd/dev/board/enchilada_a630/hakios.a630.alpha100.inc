/*
 * HakiOS Enchilada Adreno 630, Alpha 0.10.0, Stage 19A.
 *
 * Gated preparation for the first real A630 3D triangle.  This stage is
 * intentionally *not* a draw submission.  A6xx needs a coherent pair of
 * executable IR3 shaders, shader-state groups, vertex-fetch state, render
 * target state, and a matching completion sequence.  Sending CP_DRAW_AUTO
 * alone, or guessed register values, can leave the command processor hung.
 *
 * The values recorded here are derived from Mesa's upstream GPU-ID-630
 * `fd-clouds` reference trace (Mesa commit d6231a08ba3a) and are retained as
 * an audit trail for the next stage.  No capture address, shader bytes, or
 * hardware-specific allocation from that trace is reused on Enchilada.
 *
 * Stage 19A proves that this boot has the already-validated Stage 17 CP/SMMU
 * context, an idle ring, Enchilada's private linear target mapping, and the
 * required 1080x2280 presentation geometry.  It performs no PM4 submission,
 * no GPU register write, no target write, and no direct scanout.
 */
#ifndef HAKIOS_A630_ALPHA100_INC
#define HAKIOS_A630_ALPHA100_INC

#define A630_A100_EXPECTED_GMU_CHIPID      0x06030100u
#define A630_A100_CAPTURE_GPU_ID           630u
#define A630_A100_CAPTURE_VERTEX_STRIDE    12u
#define A630_A100_CAPTURE_VERTEX_FORMAT    0xc7400000u /* FMT6_32_32_32_FLOAT */
#define A630_A100_CAPTURE_DRAW_OPCODE      0x38u      /* CP_DRAW_INDX_OFFSET */
#define A630_A100_CAPTURE_STATE_OPCODE     0x43u      /* CP_SET_DRAW_STATE */

static bool a630_a100_attempted;

static bool
a630_a100_stage19a(void)
{
    uint32_t rptr, wptr, status, fault, chipid;

    if (a630_a100_attempted) {
        printf("a630: Alpha 0.10.0: Stage 19A is one-shot per boot; refusing a second preflight\n");
        return false;
    }
    a630_a100_attempted = true;

    printf("a630: Enchilada Adreno 630 Alpha 0.10.0, Stage 19A real-3D triangle preflight\n");
    if (!a630_a097_complete || !a630_a072_smmu_active || !a630_a097_smmu_ready) {
        printf("a630: Alpha 0.10.0: Stage 17 CP/SMMU prerequisites are incomplete; no target mapping or draw attempted\n");
        return false;
    }

    chipid = a630_a093_gmu_chipid();
    (void)PE_parse_boot_argn("adreno_14_chipid", &chipid, sizeof(chipid));
    if (chipid != A630_A100_EXPECTED_GMU_CHIPID) {
        printf("a630: Alpha 0.10.0: GMU chip-id %#x is not the verified Enchilada value %#x; no 3D work attempted\n",
            chipid, A630_A100_EXPECTED_GMU_CHIPID);
        return false;
    }

    rptr = a630_a097_gpu_rd(A630_A097_CP_RB_RPTR);
    wptr = a630_a097_gpu_rd(A630_A097_CP_RB_WPTR);
    status = a630_a097_gpu_rd(A630_A097_CP_RBBM_STATUS);
    fault = a630_a097_gpu_rd(A630_A097_CP_HW_FAULT);
    if (rptr != wptr || (status & ~1u) != 0u || fault != 0u) {
        printf("a630: Alpha 0.10.0: CP is not idle (RPTR=%u WPTR=%u RBBM=%#x fault=%#x); no 3D work attempted\n",
            rptr, wptr, status, fault);
        return false;
    }

    if (!a630_a099b_console_preflight() || !a630_a099b_map_target()) {
        printf("a630: Alpha 0.10.0: private target mapping/presentation preflight failed; no 3D work attempted\n");
        return false;
    }
    if (!a630_a099b_target_mapped || a630_a099b_target.va == 0u ||
        a630_a099b_target.iova != A630_A099B_TARGET_IOVA ||
        a630_a099b_target.mapped_bytes != A630_A099B_TARGET_MAPPED_BYTES) {
        printf("a630: Alpha 0.10.0: private target invariant failed; no 3D work attempted\n");
        return false;
    }

    printf("a630: Alpha 0.10.0: preflight passed: CP idle, GMU chip-id=%#x, target IOVA=%#llx bytes=%u\n",
        chipid, (unsigned long long)a630_a099b_target.iova,
        a630_a099b_target.mapped_bytes);
    printf("a630: Alpha 0.10.0: Mesa A630 capture contract: GPU=%u, CP_SET_DRAW_STATE=%#x, CP_DRAW_INDX_OFFSET=%#x, vertex=%u-byte FMT=%#x\n",
        A630_A100_CAPTURE_GPU_ID, A630_A100_CAPTURE_STATE_OPCODE,
        A630_A100_CAPTURE_DRAW_OPCODE, A630_A100_CAPTURE_VERTEX_STRIDE,
        A630_A100_CAPTURE_VERTEX_FORMAT);
    printf("a630: Alpha 0.10.0: no triangle submitted: a verified Enchilada-local IR3 VS/FS pair and complete state groups are still required\n");
    return true;
}

#endif /* HAKIOS_A630_ALPHA100_INC */
