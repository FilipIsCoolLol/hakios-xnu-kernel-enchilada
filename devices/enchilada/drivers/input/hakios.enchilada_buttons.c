/*
 * OnePlus 6 (enchilada) physical buttons: power, volume up, volume down.
 *
 * Hardware, from the OnePlus SDM845 device tree:
 *   power        PM8998 PON, slave 0, peripheral 0x08, RT_STATUS bit 0
 *   volume down  PM8998 GPIO5, slave 0, peripheral 0xc4, active low
 *   volume up    PM8998 GPIO6, slave 0, peripheral 0xc5, active low
 *
 * The volume GPIOs are configured as inputs with pull-ups by the phone's
 * firmware/device-tree pin configuration. This driver only verifies and
 * reads that configuration. It does not write to PMIC registers or change
 * pin configuration. The only MMIO write is the SPMI-arbiter observer
 * command that requests a read.
 *
 * Sources:
 *   Linux arch/arm64/boot/dts/qcom/sdm845-oneplus-common.dtsi
 *   Linux arch/arm64/boot/dts/qcom/pm8998.dtsi
 *   Linux drivers/input/misc/pm8941-pwrkey.c
 *   Linux drivers/pinctrl/qcom/pinctrl-spmi-gpio.c
 *
 * Enable with: enchilada_buttons=1
 * Probe stages: enchilada_buttons_steps=1..5 (default 5)
 *   1: map/read the SPMI arbiter
 *   2: locate the three peripheral channels
 *   3: identify their types/subtypes
 *   4: verify input configuration and initial state
 *   5: poll and post button events
 *
 * Status: initial device-specific implementation; must be built and tested
 * on the physical OnePlus 6 before being considered working.
 */

#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.input.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);
extern void loader_log_putc(char c);

static int enchilada_say(const char *format, ...) __printflike(1, 2);

static int
enchilada_say(const char *format, ...)
{
    char line[400];
    va_list list;

    va_start(list, format);
    vsnprintf(line, sizeof(line), format, list);
    va_end(list);

    for (const char *c = line; *c != '\0'; c++) {
        loader_log_putc(*c);
    }
    return printf("%s", line);
}

#define printf enchilada_say

static inline uint32_t
spmi_rd(vm_offset_t address)
{
    return *(volatile uint32_t *)address;
}

static inline void
spmi_wr(vm_offset_t address, uint32_t value)
{
    *(volatile uint32_t *)address = value;
}

/* SDM845 SPMI arbiter, version 5 register layout. */
#define ARB_CORE_PHYS           0x0c440000UL
#define ARB_CORE_SIZE           0x1100UL
#define ARB_CNFG_PHYS           0x0c40a000UL
#define ARB_CNFG_SIZE           0x1000UL
#define ARB_OBSERVER_PHYS       0x0e600000UL
#define ARB_OBSERVER_SIZE       0x10000UL
#define ARB_SYSTEM              0

#define ARB_VERSION             0x000
#define ARB_VERSION_5           0x50000000u
#define ARB_VERSION_7           0x70000000u
#define ARB_FEATURES            0x004
#define ARB_CHANNEL(n)          (0x900 + 4 * (n))
#define ARB_OWNER(n)            (0x700 + 4 * (n))
#define ARB_MAX_CHANNELS        512

#define OBSERVER_COMMAND        0x00
#define OBSERVER_STATUS         0x08
#define OBSERVER_DATA0          0x18
#define OBSERVER_DATA1          0x1c
#define STATUS_DONE             0x1
#define STATUS_FAILURE          0x2
#define STATUS_DENIED           0x4
#define STATUS_DROPPED          0x8
#define COMMAND_READ            (1u << 27)
#define READ_TIMEOUT_US         2000

static vm_offset_t arb_core;
static vm_offset_t arb_cnfg;
static vm_offset_t arb_observer;

/* Peripheral IDs are (SPMI USID << 8) | (peripheral address >> 8).
 * PM8998 is USID 0 on this device. GPIO1 begins at 0xc000, so GPIO5/6
 * are peripherals 0xc4/0xc5 respectively.
 */
struct enchilada_spmi_peripheral {
    const char *name;
    uint16_t id;
    uint16_t channel;
    bool found;
};

static struct enchilada_spmi_peripheral pon = {
    .name = "PM8998 PON",
    .id = 0x008
};
static struct enchilada_spmi_peripheral gpio5 = {
    .name = "PM8998 GPIO5 (volume down)",
    .id = 0x0c4
};
static struct enchilada_spmi_peripheral gpio6 = {
    .name = "PM8998 GPIO6 (volume up)",
    .id = 0x0c5
};

static struct {
    uint64_t reads;
    uint64_t failed;
    uint64_t total_ns;
    uint64_t longest_ns;
} bus;

static const char *
spmi_read(const struct enchilada_spmi_peripheral *p, uint8_t reg,
    uint8_t *bytes, uint32_t count)
{
    vm_offset_t channel;
    uint64_t start, now, interval, taken;
    uint32_t status, data[2];
    const char *problem = NULL;

    if (p == NULL || !p->found || bytes == NULL || count == 0 || count > 8) {
        return "invalid read request or peripheral channel";
    }

    channel = arb_observer + 0x10000UL * ARB_SYSTEM + 0x80UL * p->channel;
    start = mach_absolute_time();
    nanoseconds_to_absolutetime(READ_TIMEOUT_US * (uint64_t)NSEC_PER_USEC,
        &interval);

    /* Serialize observer transfers with the other HakiOS SPMI users. */
    hakios_spmi_lock();
    spmi_wr(channel + OBSERVER_COMMAND,
        COMMAND_READ | ((uint32_t)reg << 4) | (count - 1));
    do {
        status = spmi_rd(channel + OBSERVER_STATUS);
        now = mach_absolute_time();
    } while (!(status & STATUS_DONE) && now - start < interval);

    data[0] = spmi_rd(channel + OBSERVER_DATA0);
    data[1] = count > 4 ? spmi_rd(channel + OBSERVER_DATA1) : 0;
    hakios_spmi_unlock();

    if (!(status & STATUS_DONE)) {
        problem = "SPMI observer timed out";
    } else if (status & STATUS_DENIED) {
        problem = "SPMI observer access denied";
    } else if (status & STATUS_FAILURE) {
        problem = "SPMI transfer failed";
    } else if (status & STATUS_DROPPED) {
        problem = "SPMI transfer dropped";
    } else {
        for (uint32_t i = 0; i < count; i++) {
            bytes[i] = (uint8_t)(data[i / 4] >> (8 * (i % 4)));
        }
    }

    absolutetime_to_nanoseconds(now - start, &taken);
    bus.reads++;
    bus.total_ns += taken;
    if (taken > bus.longest_ns) {
        bus.longest_ns = taken;
    }
    if (problem != NULL) {
        bus.failed++;
    }
    return problem;
}

static void
find_channel(struct enchilada_spmi_peripheral *p, uint32_t channels)
{
    for (uint32_t n = 0; n < channels; n++) {
        uint32_t map = spmi_rd(arb_core + ARB_CHANNEL(n));
        uint32_t owner;

        if (map == 0 || ((map >> 8) & 0xfff) != p->id) {
            continue;
        }

        owner = spmi_rd(arb_cnfg + ARB_OWNER(n)) & 7;
        printf("enchilada-buttons: channel %u maps to %s (%#x), owner %u%s\n",
            n, p->name, map, owner,
            (owner == ARB_SYSTEM) ? " (HLOS)" : "");

        if (!p->found || owner == ARB_SYSTEM) {
            p->found = true;
            p->channel = (uint16_t)n;
        }
    }

    if (!p->found) {
        printf("enchilada-buttons: no SPMI channel for %s (peripheral %#x)\n",
            p->name, p->id);
    } else {
        printf("enchilada-buttons: selected channel %u for %s\n",
            p->channel, p->name);
    }
}

#define REG_TYPE                0x04
#define REG_SUBTYPE             0x05
#define REG_RT_STATUS           0x10

/* PM8998's standard PON layout. The Gen3 PMK8350 layout uses bits 7/6,
 * which must not be used for the PM8998 power key.
 */
#define PON_TYPE                0x01
#define PON_KPDPWR_N_SET        0x01

/* Qualcomm SPMI GPIO peripheral layout. */
#define GPIO_TYPE               0x10
#define GPIO_REG_MODE           0x40
#define GPIO_REG_PULL           0x42
#define GPIO_REG_ENABLE         0x46
#define GPIO_RT_LEVEL           0x01
#define GPIO_ENABLE_BIT         0x80

#define GPIO_SUBTYPE_4CH        0x01
#define GPIO_SUBTYPE_4CH_C      0x05
#define GPIO_SUBTYPE_8CH        0x09
#define GPIO_SUBTYPE_8CH_C      0x0d
#define GPIO_SUBTYPE_LV         0x10
#define GPIO_SUBTYPE_MV         0x11
#define GPIO_SUBTYPE_LV_VIN2    0x12
#define GPIO_SUBTYPE_MV_VIN3    0x13
#define GPIO_SUBTYPE_LV_VIN2_CLK 0x14
#define GPIO_SUBTYPE_MV_VIN3_CLK 0x15

static bool
identify_pon(void)
{
    uint8_t id[2];
    const char *problem;

    if (!pon.found) {
        return false;
    }
    problem = spmi_read(&pon, REG_TYPE, id, sizeof(id));
    if (problem != NULL) {
        printf("enchilada-buttons: cannot identify PM8998 PON: %s\n", problem);
        return false;
    }

    printf("enchilada-buttons: PM8998 PON type %#x, subtype %#x\n",
        id[0], id[1]);
    /* The standard PM8941/PM8998 PON family uses subtypes 1..5.
     * Gen3 subtypes 8/9 use a different RT_STATUS bit layout.
     */
    if (id[0] != PON_TYPE || id[1] < 0x01 || id[1] > 0x05) {
        printf("enchilada-buttons: PON type/subtype is not the supported PM8998 layout\n");
        return false;
    }
    return true;
}

static bool
gpio_subtype_supported(uint8_t subtype)
{
    switch (subtype) {
    case GPIO_SUBTYPE_4CH:
    case GPIO_SUBTYPE_4CH_C:
    case GPIO_SUBTYPE_8CH:
    case GPIO_SUBTYPE_8CH_C:
    case GPIO_SUBTYPE_LV:
    case GPIO_SUBTYPE_MV:
    case GPIO_SUBTYPE_LV_VIN2:
    case GPIO_SUBTYPE_MV_VIN3:
    case GPIO_SUBTYPE_LV_VIN2_CLK:
    case GPIO_SUBTYPE_MV_VIN3_CLK:
        return true;
    default:
        return false;
    }
}

static bool
identify_gpio(struct enchilada_spmi_peripheral *p)
{
    uint8_t id[2];
    const char *problem;

    if (!p->found) {
        return false;
    }
    problem = spmi_read(p, REG_TYPE, id, sizeof(id));
    if (problem != NULL) {
        printf("enchilada-buttons: cannot identify %s: %s\n", p->name, problem);
        return false;
    }

    printf("enchilada-buttons: %s type %#x, subtype %#x\n",
        p->name, id[0], id[1]);
    if (id[0] != GPIO_TYPE || !gpio_subtype_supported(id[1])) {
        printf("enchilada-buttons: %s is not a supported SPMI GPIO peripheral\n",
            p->name);
        return false;
    }
    return true;
}

struct enchilada_button {
    const char *name;
    uint32_t record;
    bool usable;
    bool live;
    bool last;
    bool down;
    uint64_t since;
    uint32_t presses;
};

static struct enchilada_button power_button = {
    .name = "power",
    .record = HAKIOS_BUTTON_LOCK
};
static struct enchilada_button volume_down_button = {
    .name = "volume down",
    .record = HAKIOS_BUTTON_VOLUME_DOWN
};
static struct enchilada_button volume_up_button = {
    .name = "volume up",
    .record = HAKIOS_BUTTON_VOLUME_UP
};

#define POLL_MS                 16
#define SUMMARY_TICKS           (60 * 1000 / POLL_MS)

static void
button_time_text(char *text, size_t size, uint64_t now)
{
    clock_sec_t seconds;
    clock_usec_t micro;
    uint64_t uptime;

    absolutetime_to_nanoseconds(now, &uptime);
    clock_get_calendar_microtime(&seconds, &micro);
    snprintf(text, size, "%llu.%03llu s (%02u:%02u:%02u.%03u UTC)",
        uptime / NSEC_PER_SEC, uptime / NSEC_PER_MSEC % 1000,
        (unsigned)(seconds / 3600 % 24),
        (unsigned)(seconds / 60 % 60),
        (unsigned)(seconds % 60), (unsigned)(micro / 1000));
}

static void
button_look(struct enchilada_button *b, bool pressed)
{
    uint64_t now, held;
    char when[64];

    if (!b->usable) {
        return;
    }

    /* Two consecutive matching samples are required to accept an edge. */
    if (pressed != b->last) {
        b->last = pressed;
        return;
    }

    if (!b->live) {
        if (!pressed) {
            b->live = true;
            printf("enchilada-buttons: %s is released; monitoring enabled\n", b->name);
        }
        return;
    }

    if (pressed == b->down) {
        return;
    }

    now = mach_absolute_time();
    b->down = pressed;
    button_time_text(when, sizeof(when), now);

    if (pressed) {
        b->since = now;
        b->presses++;
        printf("enchilada-buttons: %s PRESSED at %s\n", b->name, when);
    } else {
        absolutetime_to_nanoseconds(now - b->since, &held);
        printf("enchilada-buttons: %s released at %s after %llu ms\n",
            b->name, when, held / NSEC_PER_MSEC);
    }

    hakios_touch_post(pressed ? HAKIOS_BUTTON_DOWN : HAKIOS_BUTTON_UP,
        b->record, 0, 0);
}

static bool
pon_input_check(void)
{
    uint8_t status;
    const char *problem;

    printf("enchilada-buttons: checking PM8998 power-key status at 0x10\n");
    problem = spmi_read(&pon, REG_RT_STATUS, &status, 1);
    if (problem != NULL) {
        printf("enchilada-buttons: PM8998 PON status read failed: %s\n", problem);
        return false;
    }

    /* Linux's pm8941-pwrkey driver reports this status bit directly as
     * the key state: set means pressed, clear means released.
     */
    power_button.usable = true;
    power_button.last = (status & PON_KPDPWR_N_SET) != 0;
    printf("enchilada-buttons: power status %#x, power is %s\n",
        status, power_button.last ? "HELD" : "released");
    return true;
}

static bool
gpio_input_check(struct enchilada_spmi_peripheral *p,
    struct enchilada_button *b)
{
    uint8_t config[7], status;
    uint8_t mode, pull, enabled;
    unsigned direction;
    const char *problem;

    printf("enchilada-buttons: checking %s configuration (0x40..0x46)\n",
        p->name);
    problem = spmi_read(p, GPIO_REG_MODE, config, sizeof(config));
    if (problem == NULL) {
        problem = spmi_read(p, REG_RT_STATUS, &status, 1);
    }
    if (problem != NULL) {
        printf("enchilada-buttons: %s configuration read failed: %s\n",
            p->name, problem);
        return false;
    }

    mode = config[0];
    pull = config[GPIO_REG_PULL - GPIO_REG_MODE] & 7;
    enabled = config[GPIO_REG_ENABLE - GPIO_REG_MODE];

    /* LV/MV GPIO subtypes use DIR in bits 1:0. The other PMIC GPIO
     * subtypes use DIR in bits 6:4, as defined by Linux's SPMI GPIO driver.
     */
    if (p->id == gpio5.id || p->id == gpio6.id) {
        uint8_t subtype[2];
        problem = spmi_read(p, REG_TYPE, subtype, sizeof(subtype));
        if (problem != NULL) {
            printf("enchilada-buttons: %s subtype reread failed: %s\n",
                p->name, problem);
            return false;
        }
        if (subtype[1] >= GPIO_SUBTYPE_LV && subtype[1] <= GPIO_SUBTYPE_MV_VIN3_CLK) {
            direction = mode & 0x3;
        } else {
            direction = (mode >> 4) & 0x7;
        }
    } else {
        direction = (mode >> 4) & 0x7;
    }

    printf("enchilada-buttons: %s mode %#x, direction %u, pull %u, enable %#x, level %s\n",
        p->name, mode, direction, pull, enabled,
        (status & GPIO_RT_LEVEL) ? "HIGH/released" : "LOW/pressed");

    if ((direction != 0 && direction != 2) || pull >= 4 ||
        !(enabled & GPIO_ENABLE_BIT)) {
        printf("enchilada-buttons: %s is not an enabled input with a pull-up; leaving it alone\n",
            p->name);
        return false;
    }

    b->usable = true;
    b->last = !(status & GPIO_RT_LEVEL);
    return true;
}

static void
buttons_poll(void)
{
    static unsigned errors_reported;
    uint8_t status;
    const char *problem;

    if (power_button.usable) {
        problem = spmi_read(&pon, REG_RT_STATUS, &status, 1);
        if (problem == NULL) {
            button_look(&power_button, (status & PON_KPDPWR_N_SET) != 0);
        } else if (errors_reported < 8) {
            errors_reported++;
            printf("enchilada-buttons: reading PON: %s\n", problem);
        }
    }

    if (volume_down_button.usable) {
        problem = spmi_read(&gpio5, REG_RT_STATUS, &status, 1);
        if (problem == NULL) {
            button_look(&volume_down_button, !(status & GPIO_RT_LEVEL));
        } else if (errors_reported < 8) {
            errors_reported++;
            printf("enchilada-buttons: reading GPIO5: %s\n", problem);
        }
    }

    if (volume_up_button.usable) {
        problem = spmi_read(&gpio6, REG_RT_STATUS, &status, 1);
        if (problem == NULL) {
            button_look(&volume_up_button, !(status & GPIO_RT_LEVEL));
        } else if (errors_reported < 8) {
            errors_reported++;
            printf("enchilada-buttons: reading GPIO6: %s\n", problem);
        }
    }
}

static void
buttons_summary(void)
{
    printf("enchilada-buttons: presses: power=%u volume-up=%u volume-down=%u; "
        "bus reads=%llu, average=%llu us, longest=%llu us, failed=%llu\n",
        power_button.presses, volume_up_button.presses,
        volume_down_button.presses, bus.reads,
        bus.reads ? bus.total_ns / bus.reads / 1000 : 0,
        bus.longest_ns / 1000, bus.failed);
}

static void
buttons_thread(void *parameter, __unused wait_result_t result)
{
    uint32_t steps = (uint32_t)(uintptr_t)parameter;
    uint32_t version, channels;

    printf("enchilada-buttons: step 1, mapping SPMI arbiter\n");
    arb_core = ml_io_map(ARB_CORE_PHYS, ARB_CORE_SIZE);
    arb_cnfg = ml_io_map(ARB_CNFG_PHYS, ARB_CNFG_SIZE);
    arb_observer = ml_io_map(ARB_OBSERVER_PHYS, ARB_OBSERVER_SIZE);
    if (arb_core == 0 || arb_cnfg == 0 || arb_observer == 0) {
        printf("enchilada-buttons: failed to map SPMI arbiter registers\n");
        goto out;
    }

    version = spmi_rd(arb_core + ARB_VERSION);
    channels = spmi_rd(arb_core + ARB_FEATURES) & 0x7ff;
    printf("enchilada-buttons: arbiter version %#x, %u channels\n",
        version, channels);
    if (version < ARB_VERSION_5 || version >= ARB_VERSION_7) {
        printf("enchilada-buttons: this implementation supports arbiter v5/v6 only\n");
        goto out;
    }
    if (channels == 0 || channels > ARB_MAX_CHANNELS) {
        printf("enchilada-buttons: invalid arbiter channel count %u\n", channels);
        goto out;
    }
    if (steps < 2) {
        goto out;
    }

    printf("enchilada-buttons: step 2, locating PM8998 PON, GPIO5 and GPIO6\n");
    find_channel(&pon, channels);
    find_channel(&gpio5, channels);
    find_channel(&gpio6, channels);
    if (steps < 3) {
        goto out;
    }

    printf("enchilada-buttons: step 3, identifying peripherals\n");
    bool pon_known = identify_pon();
    bool gpio5_known = identify_gpio(&gpio5);
    bool gpio6_known = identify_gpio(&gpio6);
    if (steps < 4) {
        goto out;
    }

    printf("enchilada-buttons: step 4, validating button input configuration\n");
    if (pon_known) {
        (void)pon_input_check();
    }
    if (gpio5_known) {
        (void)gpio_input_check(&gpio5, &volume_down_button);
    }
    if (gpio6_known) {
        (void)gpio_input_check(&gpio6, &volume_up_button);
    }

    if (!power_button.usable && !volume_down_button.usable &&
        !volume_up_button.usable) {
        printf("enchilada-buttons: no validated button inputs; stopping\n");
        goto out;
    }

    /* Never synthesize a press if a key was already held at startup.
     * First observe its release, then accept later press/release edges.
     */
    power_button.live = power_button.usable && !power_button.last;
    volume_down_button.live = volume_down_button.usable && !volume_down_button.last;
    volume_up_button.live = volume_up_button.usable && !volume_up_button.last;

    if (steps < 5) {
        goto out;
    }

    printf("enchilada-buttons: step 5, polling every %u ms: power, volume-down, volume-up\n",
        POLL_MS);
    for (unsigned tick = 1; ; tick++) {
        buttons_poll();
        if (tick % SUMMARY_TICKS == 0 || tick == 10 * 1000 / POLL_MS) {
            buttons_summary();
        }
        if (bus.failed >= 1000 && bus.failed * 2 > bus.reads) {
            printf("enchilada-buttons: over half of SPMI reads failed; stopping poller\n");
            break;
        }
        delay_for_interval(POLL_MS, NSEC_PER_MSEC);
    }

out:
    if (steps < 5) {
        printf("enchilada-buttons: stopped after diagnostic stage %u\n", steps);
    }
    thread_terminate(current_thread());
}

static void
hakios_enchilada_buttons_init(void)
{
    uint32_t enabled = 0;
    uint32_t steps = 5;
    thread_t thread;

    if (!PE_parse_boot_argn("buttons", &enabled, sizeof(enabled)) ||
        !enabled) {
        return;
    }

    PE_parse_boot_argn("buttons_steps", &steps, sizeof(steps));
    if (steps == 0) {
        return;
    }
    if (steps > 5) {
        steps = 5;
    }

    printf("enchilada-buttons: enabled, diagnostics stage %u\n", steps);
    if (kernel_thread_start(buttons_thread,
        (void *)(uintptr_t)steps, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    } else {
        printf("enchilada-buttons: could not start polling thread\n");
    }
}

STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, hakios_enchilada_buttons_init);
