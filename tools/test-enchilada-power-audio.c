/* Host fault-injection tests for the real policies, without MMIO or a phone.
 * cc -std=c11 -Wall -Wextra -Werror tools/test-enchilada-power-audio.c -o /tmp/hakios-hw-test
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../drivers/power/hakios.enchilada_charger.h"
#include "../drivers/audio/hakios.max98927.h"

struct mock {
    uint8_t reg[0x1800];
    unsigned writes, fail_write, reads;
    uint16_t fail_read;
    bool saw_enable;
};
static bool read_reg(void *ctx, uint16_t reg, uint8_t *value)
{
    struct mock *m = ctx;
    assert(reg < sizeof(m->reg));
    m->reads++;
    if (reg == m->fail_read) return false;
    *value = m->reg[reg];
    return true;
}
static bool charge_update(void *ctx, uint16_t reg, uint8_t mask, uint8_t bits)
{
    struct mock *m = ctx;
    /* No float-voltage, thermal threshold or unrelated PMIC write is allowed. */
    assert(reg == 0x1042 || reg == 0x1061 || reg == 0x1370 || reg == 0x1366 ||
           reg == 0x1090 || reg == 0x1051 || reg == 0x1340 || reg == 0x1643);
    if (++m->writes == m->fail_write) return false;
    if (reg == 0x1042 && (bits & mask & 1)) {
        /* Software control, current limits and temperature protection precede enable. */
        assert(m->reg[0x1061] == 40);
        assert(m->reg[0x1370] == 20 || m->reg[0x1370] == 60);
        assert(m->reg[0x1090] & 0x10);
        assert(!(m->reg[0x1051] & 0xc0));
        assert(!(m->reg[0x1340] & 1));
        m->saw_enable = true;
    }
    m->reg[reg] = (m->reg[reg] & ~mask) | (bits & mask);
    return true;
}
static void fresh(struct mock *m)
{
    memset(m, 0, sizeof(*m));
    m->reg[0x1310] = 0x10;
    m->reg[0x1051] = 0xc2;
    m->reg[0x1366] = 0xfc;
    m->reg[0x1090] = 0x0f;
    m->reg[0x1340] = 0x81;
    m->fail_read = 0xffff;
}
static int charge(struct mock *m, int temp, int volts, int *limit)
{
    struct enchilada_smb2_io io = {m, read_reg, charge_update};
    return smb2_enchilada_apply(&io, temp, volts, limit);
}
static void test_charging(void)
{
    struct mock m;
    int ma;
    fresh(&m);
    assert(charge(&m, 25000, 3800, &ma) == SMB2_POLICY_ENABLED && ma == 500);
    unsigned count = m.writes;
    assert(m.saw_enable && (m.reg[0x1042] & 1));
    assert(m.reg[0x1051] == 2 && m.reg[0x1366] == 0xfe && m.reg[0x1090] == 0x1f);
    assert(m.reg[0x1340] == 0x80); /* unrelated bits preserved */
    for (unsigned type = 0; type < 128; type++) {
        fresh(&m); m.reg[0x1307] = 1; m.reg[0x1308] = type;
        assert(charge(&m, 25000, 3800, &ma) == SMB2_POLICY_ENABLED);
        assert(ma == ((type & 0x0c) ? 1500 : 500));
    }
    fresh(&m); m.reg[0x1308] = 8; /* stale DCP result without APSD done */
    assert(charge(&m, 25000, 3800, &ma) == SMB2_POLICY_ENABLED && ma == 500);
    fresh(&m); m.fail_read = 0x1307;
    assert(charge(&m, 25000, 3800, &ma) == SMB2_POLICY_ENABLED && ma == 500);
    fresh(&m); m.reg[0x1310] = 0; m.reg[0x1042] = 1;
    assert(charge(&m, 25000, 3800, &ma) == SMB2_POLICY_OFF && ma == 0);
    assert(m.reg[0x1042] == 0 && !m.saw_enable && m.writes == 1);
    const int temperatures[] = {-1, -10000, 42000, 60000};
    for (unsigned i = 0; i < sizeof(temperatures)/sizeof(*temperatures); i++) {
        fresh(&m); m.reg[0x1042] = 1;
        assert(charge(&m, temperatures[i], 3800, &ma) == SMB2_POLICY_THERMAL);
        assert(!m.saw_enable && m.reg[0x1042] == 0);
    }
    for (int v = 0; v <= 4500; v += 4500) {
        fresh(&m);
        assert(charge(&m, 25000, v, &ma) == SMB2_POLICY_THERMAL);
    }
    for (unsigned bit = 1; bit < 128; bit <<= 1) {
        if (!(bit & 0x73)) continue;
        fresh(&m); m.reg[0x1007] = bit; m.reg[0x1042] = 1;
        assert(charge(&m, 25000, 3800, &ma) == SMB2_POLICY_FAULT);
        assert(!m.saw_enable && m.reg[0x1042] == 0);
    }
    /* A failed setup write cannot leave charging enabled; cleanup is attempted. */
    for (unsigned fail = 1; fail <= count; fail++) {
        fresh(&m); m.fail_write = fail; m.reg[0x1042] = 1;
        assert(charge(&m, 25000, 3800, &ma) == SMB2_POLICY_IO);
        assert(!m.saw_enable && m.reg[0x1042] == 0);
    }
    fresh(&m); m.fail_read = 0x1007; m.reg[0x1042] = 1;
    assert(charge(&m, 25000, 3800, &ma) == SMB2_POLICY_IO && m.reg[0x1042] == 0);
}
static bool amp_write(void *ctx, uint16_t reg, uint8_t value)
{
    struct mock *m = ctx;
    assert(reg <= 0x00ff); /* no NXP register/value protocol or reset writes */
    if (++m->writes == m->fail_write) return false;
    if (reg == 0x00ff && value) {
        assert(m->reg[0x003a] == 1);
        assert(m->reg[0x0020] == 0x40 && m->reg[0x0023] == 8);
        assert(m->reg[0x0025] == 0x80 && m->reg[0x0026] == 0);
        assert(m->reg[0x0036] == 0x20 && m->reg[0x0037] == 3);
        assert(m->reg[0x003c] == 1); /* zero is mute, not minimum audible gain */
        assert(m->reg[0x0040] == 0 && m->reg[0x0042] == 0);
        assert(m->reg[0x001a] == 0 && m->reg[0x001b] == 0);
        assert(m->reg[0x0035] == 0 && m->reg[0x003b] == 0);
        assert(m->reg[0x0039] == 1 && m->reg[0x003e] == 3);
        assert(m->reg[0x003f] == 0xf7 && m->reg[0x0043] == 7);
        assert(m->reg[0x001c] == 0xff && m->reg[0x001d] == 0xff);
        assert(m->reg[0x001e] == 1 && m->reg[0x001f] == 0);
        assert(m->reg[0x0086] == 0 && m->reg[0x007f] == 6);
        m->saw_enable = true;
    }
    m->reg[reg] = value;
    return true;
}
static void test_amplifier(void)
{
    struct mock m;
    fresh(&m);
    struct enchilada_max98927_io io = {&m, amp_write};
    assert(enchilada_max98927_on(&io));
    unsigned count = m.writes;
    assert(m.saw_enable);
    enchilada_max98927_off(&io);
    assert(m.reg[0x00ff] == 0 && m.reg[0x003a] == 0);
    assert(m.reg[0x003e] == 0 && m.reg[0x0043] == 0);
    printf("MAX98927 setup: %u writes, testing failure at each write\n", count);
    for (unsigned fail = 1; fail <= count; fail++) {
        fresh(&m); m.fail_write = fail;
        m.reg[0x00ff] = m.reg[0x003a] = 1;
        assert(!enchilada_max98927_on(&io));
        assert(!m.saw_enable && m.reg[0x00ff] == 0 && m.reg[0x003a] == 0);
        assert(m.reg[0x003e] == 0 && m.reg[0x0043] == 0);
    }
}
int main(void)
{
    test_charging();
    test_amplifier();
    puts("PASS: charger limits, unplugged/thermal/fault handling, all setup-write failures, MAX98927 mute/gain/format and shutdown");
}
