/*
 * Enchilada Adreno 630 Alpha 0.9.1, Stage 12: TrustZone/PAS preflight.
 *
 * This follows the next diagnostic step in the OnePlus 6T (fajita) A630
 * reference driver. It probes the Qualcomm Secure Monitor's PAS interface
 * without passing a memory buffer, loading firmware, changing GPU power, or
 * touching the SMMU contexts established by Alpha 0.9.
 *
 * This is a capability query only. A successful result does not authenticate
 * the ZAP image, start the GMU, unlock the 3D core, or prove that GPU execution
 * will work. Those are later stages.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define A630_A091_SCM_FAST                 (1ull << 31)
#define A630_A091_SCM_64                   (1ull << 30)
#define A630_A091_SCM_SIP                  (2ull << 24)
#define A630_A091_SCM_CALL(service, command) (((uint64_t)(service) << 8) | (uint64_t)(command))

#define A630_A091_SCM_IS_CALL_AVAILABLE    A630_A091_SCM_CALL(6u, 1u)
#define A630_A091_SCM_PAS_INIT_IMAGE       A630_A091_SCM_CALL(2u, 1u)
#define A630_A091_SCM_PAS_AUTH_AND_RESET   A630_A091_SCM_CALL(2u, 5u)
#define A630_A091_SCM_PAS_IS_SUPPORTED     A630_A091_SCM_CALL(2u, 7u)

#define A630_A091_SCM_ONE_VALUE            1ull
#define A630_A091_SCM_INTERRUPTED          1ull

#define A630_A091_PAS_AUDIO                1u
#define A630_A091_PAS_MODEM                4u
#define A630_A091_PAS_VIDEO                9u
#define A630_A091_PAS_GPU                  13u
#define A630_A091_SCM_RETRY_LIMIT           100u

/* Selected by Stage 12; later PAS operations must use the same SCM ABI. */
static uint64_t a630_a091_scm_how =
    A630_A091_SCM_FAST | A630_A091_SCM_64 | A630_A091_SCM_SIP;

#if defined(A630_ALPHA091_HOST_TEST)
extern int32_t a630_alpha091_host_smc(uint64_t function, uint64_t arguments,
    uint64_t arg0, uint64_t arg1, uint64_t arg2, uint64_t arg3,
    uint64_t *answer, uint64_t *session);
#endif

/*
 * Qualcomm SCM SMC convention, matching the SDM845 Linux driver and the
 * tested fajita A630 reference. Interrupted calls are resumed with X0=1 and
 * the returned X6 session cookie. These Stage 12 calls pass only scalar
 * arguments; X3/X4 are zero and no caller memory is exposed to TrustZone.
 */
static int32_t
a630_a091_scm_call(const char *what, uint64_t function, uint64_t arguments,
    uint64_t arg0, uint64_t arg1, uint64_t arg2, uint64_t *answer)
{
    uint64_t session = 0;
    uint32_t attempt;

    if (answer != NULL) {
        *answer = 0;
    }

    a630_note("a630: Alpha 0.9.1: TrustZone query '%s': SMC=%#llx args=%#llx x2=%#llx x3=%#llx x4=%#llx\n",
        what, (unsigned long long)function, (unsigned long long)arguments,
        (unsigned long long)arg0, (unsigned long long)arg1, (unsigned long long)arg2);

    for (attempt = 0; attempt < A630_A091_SCM_RETRY_LIMIT; attempt++) {
#if defined(A630_ALPHA091_HOST_TEST)
        uint64_t call = (attempt == 0u) ? function : A630_A091_SCM_INTERRUPTED;
        int32_t status = a630_alpha091_host_smc(call, arguments, arg0, arg1, arg2,
            0, answer, &session);
        if ((uint64_t)(uint32_t)status != A630_A091_SCM_INTERRUPTED) {
            a630_note("a630: Alpha 0.9.1: TrustZone returned status=%d answer=%#llx\n",
                status, (unsigned long long)(answer != NULL ? *answer : 0));
            return status;
        }
#else
        register uint64_t x0 __asm__("x0") = (attempt == 0u) ? function : A630_A091_SCM_INTERRUPTED;
        register uint64_t x1 __asm__("x1") = arguments;
        register uint64_t x2 __asm__("x2") = arg0;
        register uint64_t x3 __asm__("x3") = arg1;
        register uint64_t x4 __asm__("x4") = arg2;
        register uint64_t x5 __asm__("x5") = 0;
        register uint64_t x6 __asm__("x6") = session;
        register uint64_t x7 __asm__("x7") = 0;

        __asm__ volatile("smc #0"
            : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3),
              "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
            :
            : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
              "x16", "x17", "memory");

        session = x6;
        if (x0 != A630_A091_SCM_INTERRUPTED) {
            if (answer != NULL) {
                *answer = x1;
            }
            a630_note("a630: Alpha 0.9.1: TrustZone returned status=%d answer=%#llx\n",
                (int32_t)x0, (unsigned long long)x1);
            return (int32_t)x0;
        }
#endif
    }

    a630_note("a630: Alpha 0.9.1: TrustZone query '%s' stayed interrupted after %u attempts\n",
        what, A630_A091_SCM_RETRY_LIMIT);
    return -1;
}

static bool
a630_a091_call_available(uint64_t how, uint64_t target_call, bool *available)
{
    uint64_t answer = 0;
    int32_t status;

    status = a630_a091_scm_call("is_call_available",
        how | A630_A091_SCM_IS_CALL_AVAILABLE,
        A630_A091_SCM_ONE_VALUE,
        A630_A091_SCM_SIP | target_call, 0, 0, &answer);

    if (status != 0) {
        a630_note("a630: Alpha 0.9.1: availability query for SMC %#llx failed, status=%d\n",
            (unsigned long long)target_call, status);
        *available = false;
        return false;
    }

    *available = (answer != 0);
    a630_note("a630: Alpha 0.9.1: SMC %#llx available=%u\n",
        (unsigned long long)target_call, *available ? 1u : 0u);
    return true;
}

static void
a630_a091_pas_supported(uint64_t how, const char *name, uint32_t pas_id,
    bool *fast_supported, bool *slow_supported)
{
    uint64_t answer = 0;
    int32_t fast_status, slow_status;
    uint64_t fast_how = how | A630_A091_SCM_FAST | A630_A091_SCM_PAS_IS_SUPPORTED;
    uint64_t slow_how = (how & ~A630_A091_SCM_FAST) | A630_A091_SCM_PAS_IS_SUPPORTED;

    fast_status = a630_a091_scm_call(name, fast_how, A630_A091_SCM_ONE_VALUE,
        pas_id, 0, 0, &answer);
    *fast_supported = (fast_status == 0 && answer != 0);
    if (fast_status != 0) {
        a630_note("a630: Alpha 0.9.1: PAS %s fast query failed, status=%d\n", name, fast_status);
    }

    answer = 0;
    slow_status = a630_a091_scm_call(name, slow_how, A630_A091_SCM_ONE_VALUE,
        pas_id, 0, 0, &answer);
    *slow_supported = (slow_status == 0 && answer != 0);
    if (slow_status != 0) {
        a630_note("a630: Alpha 0.9.1: PAS %s yielding query failed, status=%d\n", name, slow_status);
    }
}

static bool
a630_alpha091_trustzone_probe(void)
{
    static const struct {
        const char *name;
        uint32_t pas_id;
    } images[] = {
        { "audio", A630_A091_PAS_AUDIO },
        { "modem", A630_A091_PAS_MODEM },
        { "video", A630_A091_PAS_VIDEO },
        { "GPU", A630_A091_PAS_GPU }
    };
    uint64_t how = A630_A091_SCM_FAST | A630_A091_SCM_64 | A630_A091_SCM_SIP;
    bool available = false;
    bool init_available = false;
    bool auth_available = false;
    bool support_available = false;
    bool fast_supported[sizeof(images) / sizeof(images[0])] = { false };
    bool slow_supported[sizeof(images) / sizeof(images[0])] = { false };
    unsigned i;

    a630_note("a630: Alpha 0.9.1: Stage 12, read-only Qualcomm TrustZone/PAS capability probe\n");
    a630_note("a630: Alpha 0.9.1: scalar SMC queries only; no buffers, firmware, GMU reset, GX power or SMMU writes\n");

    /* Linux first asks whether the 64-bit fast-call form is supported. */
    if (!a630_a091_call_available(how, A630_A091_SCM_IS_CALL_AVAILABLE, &available) || !available) {
        uint64_t how32 = A630_A091_SCM_FAST | A630_A091_SCM_SIP;
        a630_note("a630: Alpha 0.9.1: 64-bit SCM availability probe was not accepted; trying the 32-bit argument convention\n");
        if (!a630_a091_call_available(how32, A630_A091_SCM_IS_CALL_AVAILABLE, &available) || !available) {
            a630_note("a630: Alpha 0.9.1: TrustZone does not expose a working is_call_available query\n");
            return false;
        }
        how = how32;
        a630_note("a630: Alpha 0.9.1: selected 32-bit SCM argument convention\n");
    } else {
        a630_note("a630: Alpha 0.9.1: selected 64-bit SCM argument convention\n");
    }

    a630_a091_scm_how = how;
    (void)a630_a091_call_available(how, A630_A091_SCM_PAS_INIT_IMAGE, &init_available);
    (void)a630_a091_call_available(how, A630_A091_SCM_PAS_AUTH_AND_RESET, &auth_available);
    (void)a630_a091_call_available(how, A630_A091_SCM_PAS_IS_SUPPORTED, &support_available);

    a630_note("a630: Alpha 0.9.1: PAS calls: INIT_IMAGE=%u AUTH_AND_RESET=%u IS_SUPPORTED=%u\n",
        init_available ? 1u : 0u, auth_available ? 1u : 0u, support_available ? 1u : 0u);

    if (support_available) {
        for (i = 0; i < (unsigned)(sizeof(images) / sizeof(images[0])); i++) {
            a630_a091_pas_supported(how, images[i].name, images[i].pas_id,
                &fast_supported[i], &slow_supported[i]);
        }
        a630_note("a630: Alpha 0.9.1: PAS_IS_SUPPORTED fast/yielding: audio=%u/%u modem=%u/%u video=%u/%u GPU(PAS 13)=%u/%u\n",
            fast_supported[0] ? 1u : 0u, slow_supported[0] ? 1u : 0u,
            fast_supported[1] ? 1u : 0u, slow_supported[1] ? 1u : 0u,
            fast_supported[2] ? 1u : 0u, slow_supported[2] ? 1u : 0u,
            fast_supported[3] ? 1u : 0u, slow_supported[3] ? 1u : 0u);
    } else {
        a630_note("a630: Alpha 0.9.1: PAS_IS_SUPPORTED queries skipped because TrustZone did not advertise that call\n");
    }

    /* The support answer for PAS 13 is diagnostic, not a verdict at this stage. */
    a630_note("a630: Stage 12 complete; TrustZone capability probe responded; ZAP authentication and GMU firmware remain unattempted\n");
    return true;
}
