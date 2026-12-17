/* Host-only baseline tests for the existing Enchilada SMB2 policy.
 * All operations are simulated. No device, SPMI, USB or battery access.
 * These tests characterize software behavior, not electrical safety.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include "../drivers/power/hakios.enchilada_charger.h"

struct mock {
    uint8_t plugin, fault, detection_status, detection_result;
    unsigned reads, updates, fail_read, fail_update;
    bool fail_all_updates, enabled;
    unsigned disable_attempts, enable_attempts;
};

static bool mock_read(void *ctx, uint16_t address, uint8_t *value)
{
    struct mock *m = ctx;
    if (++m->reads == m->fail_read)
        return false;
    switch (address) {
    case 0x1310: *value = m->plugin; return true;
    case 0x1007: *value = m->fault; return true;
    case 0x1307: *value = m->detection_status; return true;
    case 0x1308: *value = m->detection_result; return true;
    default: return false;
    }
}

static bool mock_update(void *ctx, uint16_t address, uint8_t mask, uint8_t bits)
{
    struct mock *m = ctx;
    ++m->updates;
    /* Observe only the existing policy's enable/disable requests. */
    const bool charge_command = address == 0x1042 && (mask & 1);
    if (charge_command) {
        if (bits & 1) ++m->enable_attempts;
        else ++m->disable_attempts;
    }
    if (m->fail_all_updates || m->updates == m->fail_update)
        return false;
    if (charge_command)
        m->enabled = (bits & 1) != 0;
    return true;
}

static struct mock baseline(void)
{
    return (struct mock){ .plugin = 0x10, .detection_status = 1,
                          .detection_result = 0x02, .enabled = true };
}

static int apply(struct mock *m, int temp, int voltage, int *requested)
{
    struct enchilada_smb2_io io = { .ctx = m, .read = mock_read,
                                   .update = mock_update };
    *requested = -999;
    return smb2_enchilada_apply(&io, temp, voltage, requested);
}

static unsigned passed, failed;
static void check(const char *label, bool ok)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (ok) ++passed;
    else ++failed;
}

static void expect_block(const char *label, struct mock m, int temp,
                         int voltage, int expected)
{
    int requested;
    int result = apply(&m, temp, voltage, &requested);
    check(label, result == expected && requested == 0 && !m.enabled &&
                 m.disable_attempts == 1 && m.enable_attempts == 0 &&
                 m.updates == 1);
}

int main(void)
{
    struct mock m = baseline();
    int requested;
    int result = apply(&m, 28950, 3739, &requested);
    const unsigned baseline_updates = m.updates;
    check("observed OCP reproduces existing fallback (baseline, NOT a fix)",
          result == SMB2_POLICY_ENABLED && requested == 500 && m.enabled);
    printf("INFO baseline requests %d mA; simulated enabled=%d\n",
           requested, (int)m.enabled);

    m = baseline(); m.detection_status = 0;
    result = apply(&m, 28950, 3739, &requested);
    check("pending classification retains existing fallback",
          result == SMB2_POLICY_ENABLED && requested == 500);
    m = baseline(); m.detection_result = 0;
    result = apply(&m, 28950, 3739, &requested);
    check("unknown classification retains existing fallback",
          result == SMB2_POLICY_ENABLED && requested == 500);

    m = baseline(); m.plugin = 0;
    expect_block("disconnected source", m, 28950, 3739, SMB2_POLICY_OFF);
    expect_block("negative temperature", baseline(), -1, 3739, SMB2_POLICY_THERMAL);
    expect_block("temperature at upper cutoff", baseline(), 42000, 3739, SMB2_POLICY_THERMAL);
    expect_block("temperature above upper cutoff", baseline(), 50000, 3739, SMB2_POLICY_THERMAL);
    expect_block("voltage below accepted range", baseline(), 28950, 2499, SMB2_POLICY_THERMAL);
    expect_block("voltage above accepted range", baseline(), 28950, 4401, SMB2_POLICY_THERMAL);
    expect_block("invalid negative gauge readings", baseline(), -1, -1, SMB2_POLICY_THERMAL);

    /* Fault bits already checked by the supplied header. */
    for (unsigned bit = 0; bit < 8; ++bit) {
        if (!(0x73u & (1u << bit))) continue;
        char label[80];
        snprintf(label, sizeof label, "existing hardware-fault bit %u blocks charge", bit);
        m = baseline(); m.fault = (uint8_t)(1u << bit);
        expect_block(label, m, 28950, 3739, SMB2_POLICY_FAULT);
    }

    for (unsigned n = 1; n <= 2; ++n) {
        char label[80];
        snprintf(label, sizeof label, "critical read failure %u requests shutdown", n);
        m = baseline(); m.fail_read = n;
        expect_block(label, m, 28950, 3739, SMB2_POLICY_IO);
    }
    for (unsigned n = 3; n <= 4; ++n) {
        char label[80];
        snprintf(label, sizeof label, "classification read failure %u retains fallback", n);
        m = baseline(); m.fail_read = n;
        result = apply(&m, 28950, 3739, &requested);
        check(label, result == SMB2_POLICY_ENABLED && requested == 500);
    }

    for (unsigned n = 1; n <= baseline_updates; ++n) {
        char label[80];
        snprintf(label, sizeof label, "single update failure %u requests shutdown", n);
        m = baseline(); m.fail_update = n;
        result = apply(&m, 28950, 3739, &requested);
        check(label, result == SMB2_POLICY_IO && m.disable_attempts == 1 && !m.enabled);
    }

    m = baseline(); m.fail_all_updates = true;
    result = apply(&m, 28950, 3739, &requested);
    check("persistent update failure returns IO error and attempts shutdown",
          result == SMB2_POLICY_IO && m.disable_attempts == 1);
    if (m.enabled)
        puts("LIMITATION: simulated shutdown failed; charging-off state is NOT confirmed.");

    puts("LIMITATION: no physical current, voltage, temperature, timing or PMIC behavior tested.");
    puts("LIMITATION: SPMI read-back, watchdog behavior and live thermal management are outside this mock.");
    printf("SUMMARY: %u passed, %u failed (software baseline only)\n", passed, failed);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
