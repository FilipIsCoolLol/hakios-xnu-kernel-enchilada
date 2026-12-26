/* Experimental, unregistered migration of the legacy Enchilada touch runtime.
 * Power/reset sequencing and release/quiesce are not hardware validated.
 * Do not register this driver until those paths have been reviewed. */
#include <sys/types.h>
#include <stdbool.h>
#include "enchilada_geni_i2c.h"
#include "enchilada_rmi4.h"
#include "enchilada_touch_board.h"
#include "enchilada_touch_events.h"
#include "enchilada_touch_guard.h"
#include "board.h"
#include "enchilada_defaults.h"

#include "enchilada_touch_bus.h"

/*
 * HakiOS OnePlus 6 Synaptics S3706B touchscreen prototype.
 *
 * The generic GENI I2C transfer engine lives in drivers/i2c/hakios.geni_i2c.c.
 * This file contains the RMI4 protocol and Enchilada-specific controller setup.
 *
 * Stage 1 is read-only. Stage 2 performs QUP clock/pin setup, requests the
 * PM8998 LDO28 rail through Apps RSC driver 2, then resets and probes the
 * touchscreen. RPMh ACTIVE requests are polled; the selected TCS completion
 * interrupt is masked only while HakiOS owns that TCS and restored after a
 * successful completion/reclaim.
 */

#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/systm.h>

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);
extern void loader_log_putc(char c);

static int
enchilada_touch_printf(const char *format, ...) __printflike(1, 2);

static int
enchilada_touch_printf(const char *format, ...)
{
    char line[512];
    va_list list;

    va_start(list, format);
    vsnprintf(line, sizeof(line), format, list);
    va_end(list);

    for (const char *p = line; *p != '\0'; p++) {
        loader_log_putc(*p);
    }
    return printf("%s", line);
}

#define printf enchilada_touch_printf

#define TOUCH_GCC_MAP_SIZE       0x60000u
#define TOUCH_POLL_LIMIT         20000u
#define TOUCH_DEFAULT_RATE       100u
#define TOUCH_DEFAULT_HZ         FTB_I2C_HZ
#define TOUCH_DEFAULT_STEPS      1u
#define TOUCH_MAX_STEPS          4u
#define TOUCH_MAX_RATE           250u
#define TOUCH_MIN_RATE           10u
#define TOUCH_DEFAULT_POLL_ALL   1u

#define TOUCH_PIN_SDA            0u
#define TOUCH_PIN_SCL            1u
#define TOUCH_PIN_VIO            2u
#define TOUCH_PIN_RST            3u
#define TOUCH_PIN_INT            4u
#define TOUCH_PIN_COUNT          5u

struct enchilada_touch_options {
    unsigned steps;
    unsigned hz;
    unsigned rate;
    unsigned orient;
    unsigned force_fallback;
    unsigned poll_all;
};

struct enchilada_touch_session {
    struct enchilada_touch_options opt;
    vm_offset_t gcc;
    vm_offset_t wrapper;
    vm_offset_t se;
    vm_offset_t pin[TOUCH_PIN_COUNT];

    uint32_t vote_before;
    uint32_t vote_after;
    uint32_t halt_m;
    uint32_t halt_s;
    uint32_t halt_s4;
    uint32_t dfsr;
    uint32_t cfg_now;
    uint32_t perf_cfg[FTB_DFS_LEVELS];
    uint32_t perf_m[FTB_DFS_LEVELS];
    uint32_t perf_n[FTB_DFS_LEVELS];
    int xo_level;

    struct geni_i2c i2c;
    struct ftb_rmi_link link;
    struct rmi_dev rmi;
    struct ftb_map map;

    uint32_t polls;
    uint32_t frames;
    uint32_t bus_errors;
    uint32_t backoffs;
    struct enchilada_touch_events events;
    uint8_t last_status;
    int last_error;
};

static uint32_t
touch_mmio_read(vm_offset_t base, uint32_t offset)
{
    return *(volatile uint32_t *)(base + offset);
}

static void
touch_mmio_write(vm_offset_t base, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(base + offset) = value;
}

static uint32_t
touch_i2c_read(void *context, uint32_t reg)
{
    return *(volatile uint32_t *)((uintptr_t)context + reg);
}

static void
touch_i2c_write(void *context, uint32_t reg, uint32_t value)
{
    *(volatile uint32_t *)((uintptr_t)context + reg) = value;
}

/* A short busy delay is needed by the GENI poll loop. */
static void
touch_delay_us(void *context __unused, unsigned us)
{
    uint64_t interval = 0;
    nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &interval);
    const uint64_t start = mach_absolute_time();
    while (mach_absolute_time() - start < interval) {
        __asm__ volatile("yield" ::: "memory");
    }
}

static void
touch_sleep_ms(void *context __unused, unsigned ms)
{
    if (ms != 0) {
        delay_for_interval(ms, NSEC_PER_MSEC);
    }
}


/*
 * OnePlus 6 SDM845 RPMh access.
 *
 * CMD_DB is shared RAM, not MMIO, and is read-only during resource lookup.
 * Apps RSC driver 2 is device MMIO. The ACTIVE TCS request below performs
 * the actual regulator writes using a polled completion path.
 */
#define TOUCH_RPMH_CMD_DB_BASE  0x85fe0000ULL
#define TOUCH_RPMH_CMD_DB_SIZE  0x20000u
#define TOUCH_RPMH_CMD_DB_MAGIC 0x0c0330dbu

#define TOUCH_RPMH_RSC_BASE     0x179e0000ULL
#define TOUCH_RPMH_RSC_SIZE     0x10000u
#define TOUCH_RPMH_DRV_ID       2u

#define TOUCH_RPMH_TCS_OFFSET   0x0d00u
#define TOUCH_RPMH_TCS_STRIDE   672u
#define TOUCH_RPMH_ACTIVE_TCS   2u

extern vm_offset_t ml_io_map_wcomb(vm_offset_t phys_addr,
    vm_size_t size);

struct touch_rpmh_layout {
    uint32_t wait;
    uint32_t control;
    uint32_t status;
    uint32_t enable;
    uint32_t msgid;
    uint32_t addr;
    uint32_t data;
    uint32_t cmd_status;
    uint32_t cmd_stride;
};

static uint8_t
touch_rpmh_db_u8(vm_offset_t db, size_t offset)
{
    const volatile uint8_t *p =
        (const volatile uint8_t *)(uintptr_t)(db + offset);
    return *p;
}

static uint16_t
touch_rpmh_db_u16(vm_offset_t db, size_t offset)
{
    return (uint16_t)touch_rpmh_db_u8(db, offset) |
        ((uint16_t)touch_rpmh_db_u8(db, offset + 1) << 8);
}

static uint32_t
touch_rpmh_db_u32(vm_offset_t db, size_t offset)
{
    return (uint32_t)touch_rpmh_db_u16(db, offset) |
        ((uint32_t)touch_rpmh_db_u16(db, offset + 2) << 16);
}

static bool
touch_rpmh_fits(size_t offset, size_t length, size_t total)
{
    return offset <= total && length <= total - offset;
}

static bool
touch_rpmh_find_resource(vm_offset_t db, const char *wanted,
    uint32_t *address_out)
{
    char id[8] = {0};

    if (!db || !wanted || !address_out ||
        touch_rpmh_db_u32(db, 4) != TOUCH_RPMH_CMD_DB_MAGIC) {
        return false;
    }

    for (unsigned i = 0; i < 8 && wanted[i]; ++i) {
        id[i] = wanted[i];
    }

    for (unsigned s = 0; s < 8; ++s) {
        size_t slave = 8u + 16u * s;

        if (touch_rpmh_db_u16(db, slave) == 0) {
            break;
        }

        size_t headers = 144u +
            touch_rpmh_db_u16(db, slave + 2);
        size_t data = 144u +
            touch_rpmh_db_u16(db, slave + 4);
        size_t count = touch_rpmh_db_u16(db, slave + 6);

        if (count > 512u ||
            !touch_rpmh_fits(headers, count * 24u,
                TOUCH_RPMH_CMD_DB_SIZE)) {
            return false;
        }

        for (size_t e = 0; e < count; ++e) {
            size_t entry = headers + e * 24u;
            bool match = true;

            for (unsigned i = 0; i < 8; ++i) {
                if (touch_rpmh_db_u8(db, entry + i) !=
                    (uint8_t)id[i]) {
                    match = false;
                    break;
                }
            }

            if (!match) {
                continue;
            }

            uint32_t address =
                touch_rpmh_db_u32(db, entry + 16);
            size_t length =
                touch_rpmh_db_u16(db, entry + 20);
            size_t aux = data +
                touch_rpmh_db_u16(db, entry + 22);

            if (!address ||
                !touch_rpmh_fits(aux, length,
                    TOUCH_RPMH_CMD_DB_SIZE)) {
                return false;
            }

            *address_out = address;
            return true;
        }
    }

    return false;
}

static bool
touch_rpmh_get_layout(uint32_t drv_id,
    struct touch_rpmh_layout *layout)
{
    unsigned major = (drv_id >> 16) & 0xffu;

    if (major >= 3) {
        layout->wait = 0x20;
        layout->control = 0x24;
        layout->status = 0x28;
        layout->enable = 0x2c;
        layout->msgid = 0x34;
        layout->addr = 0x38;
        layout->data = 0x3c;
        layout->cmd_status = 0x40;
        layout->cmd_stride = 24;
        return true;
    }

    /*
     * Qualcomm/Linux uses the v2.7 register layout for all
     * RSC major versions below 3. SDM845 reports version 1.1.
     */
    if (major < 3) {
        layout->wait = 0x10;
        layout->control = 0x14;
        layout->status = 0x18;
        layout->enable = 0x1c;
        layout->msgid = 0x30;
        layout->addr = 0x34;
        layout->data = 0x38;
        layout->cmd_status = 0x3c;
        layout->cmd_stride = 20;
        return true;
    }

    return false;
}

#define TOUCH_RPMH_AMC_ENABLE          (1u << 16)
#define TOUCH_RPMH_AMC_TRIGGER         (1u << 24)
#define TOUCH_RPMH_MSGID_LEN           8u
#define TOUCH_RPMH_MSGID_RESP_REQ      (1u << 8)
#define TOUCH_RPMH_MSGID_WRITE         (1u << 16)
#define TOUCH_RPMH_STATUS_ISSUED       (1u << 8)
#define TOUCH_RPMH_STATUS_COMPLETE     (1u << 16)
#define TOUCH_RPMH_REQUEST_TIMEOUT_US  10000u
#define TOUCH_RPMH_SYNC_TIMEOUT        1000u
#define TOUCH_RPMH_IRQ_ENABLE          0x00u
#define TOUCH_RPMH_IRQ_STATUS          0x04u
#define TOUCH_RPMH_IRQ_CLEAR           0x08u

static bool
touch_rpmh_write_sync(vm_offset_t rsc, uint32_t offset, uint32_t value)
{
    touch_mmio_write(rsc, offset, value);
    __asm__ volatile("dsb sy" ::: "memory");

    for (unsigned i = 0; i < TOUCH_RPMH_SYNC_TIMEOUT; ++i) {
        if (touch_mmio_read(rsc, offset) == value)
            return true;
        touch_delay_us(NULL, 1);
    }

    printf("enchilada-touch: RPMh readback timeout "
        "offset=%08x value=%08x\n", offset, value);
    return false;
}

/*
 * Update one TCS bit in IRQ_ENABLE using the same read/modify/write pattern
 * as Linux's enable_tcs_irq(). Do not overwrite the other TCS enable bits.
 */
static bool
touch_rpmh_set_tcs_irq_enabled(vm_offset_t rsc, uint32_t tcs_bit,
    bool enabled)
{
    const uint32_t offset =
        TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_ENABLE;
    uint32_t before = touch_mmio_read(rsc, offset);
    uint32_t after = enabled ? (before | tcs_bit) : (before & ~tcs_bit);

    if (after != before) {
        touch_mmio_write(rsc, offset, after);
        __asm__ volatile("dsb sy" ::: "memory");
    }

    const uint32_t expected = enabled ? tcs_bit : 0u;
    for (unsigned i = 0; i < TOUCH_RPMH_SYNC_TIMEOUT; ++i) {
        uint32_t current = touch_mmio_read(rsc, offset);
        if ((current & tcs_bit) == expected)
            return true;
        touch_delay_us(NULL, 1);
    }

    printf("enchilada-touch: TCS IRQ bit update failed bit=%08x "
        "enabled=%u before=%08x after=%08x current=%08x\n",
        tcs_bit, enabled ? 1u : 0u, before, after,
        touch_mmio_read(rsc, offset));
    return false;
}

/*
 * Submit one acknowledged ACTIVE-only write. This follows the Qualcomm
 * TCS sequence: claim an idle active TCS, clear its old command state,
 * buffer one command, trigger AMC, and poll STATUS/command completion.
 *
 * Linux normally leaves ACTIVE TCS completion IRQs enabled because it has
 * an RSC IRQ handler. HakiOS does not have that handler yet. Therefore only
 * the selected TCS IRQ bit is temporarily masked for this polled request,
 * then restored after the TCS is idle and its latched status is cleared.
 * Other TCS IRQ-enable bits are preserved.
 */
static bool
touch_rpmh_send_active(vm_offset_t rsc,
    const struct touch_rpmh_layout *layout,
    unsigned max_tcs, unsigned ncpt,
    uint32_t address, uint32_t data)
{
    if (!rsc || !layout || layout->cmd_stride != 20u ||
        max_tcs < TOUCH_RPMH_ACTIVE_TCS || ncpt == 0 || ncpt > 16u) {
        printf("enchilada-touch: invalid RPMh active-TCS configuration\n");
        return false;
    }

    unsigned selected = TOUCH_RPMH_ACTIVE_TCS;
    uint32_t tcs_base = 0;
    uint32_t tcs_bit = 0;
    uint32_t irq_status = touch_mmio_read(
        rsc, TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_STATUS);

    /* Active TCS IDs are 0 and 1 on the OnePlus 6. */
    for (unsigned tcs = 0;
         tcs < TOUCH_RPMH_ACTIVE_TCS && tcs < max_tcs;
         ++tcs) {
        uint32_t base = TOUCH_RPMH_TCS_OFFSET +
            TOUCH_RPMH_TCS_STRIDE * tcs;
        uint32_t status = touch_mmio_read(rsc, base + layout->status);
        uint32_t control = touch_mmio_read(rsc, base + layout->control);
        uint32_t enable = touch_mmio_read(rsc, base + layout->enable);
        uint32_t wait = touch_mmio_read(rsc, base + layout->wait);
        bool idle = status != 0 && enable == 0 && wait == 0 &&
            !(control & (TOUCH_RPMH_AMC_ENABLE | TOUCH_RPMH_AMC_TRIGGER)) &&
            !(irq_status & (1u << tcs));

        printf("enchilada-touch: RPMh TCS%u status=%08x "
            "control=%08x enable=%08x wait=%08x idle=%u\n",
            tcs, status, control, enable, wait, idle ? 1u : 0u);

        if (idle) {
            selected = tcs;
            tcs_base = base;
            tcs_bit = 1u << tcs;
            break;
        }
    }

    if (selected == TOUCH_RPMH_ACTIVE_TCS) {
        printf("enchilada-touch: no idle active TCS available\n");
        return false;
    }

    /* Recheck the chosen TCS immediately before claiming it. */
    irq_status = touch_mmio_read(
        rsc, TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_STATUS);
    uint32_t status = touch_mmio_read(rsc, tcs_base + layout->status);
    uint32_t control = touch_mmio_read(rsc, tcs_base + layout->control);
    uint32_t enable = touch_mmio_read(rsc, tcs_base + layout->enable);
    uint32_t wait = touch_mmio_read(rsc, tcs_base + layout->wait);

    if (status == 0 || enable != 0 || wait != 0 ||
        (control & (TOUCH_RPMH_AMC_ENABLE | TOUCH_RPMH_AMC_TRIGGER)) ||
        (irq_status & tcs_bit)) {
        printf("enchilada-touch: TCS%u no longer idle; aborting\n", selected);
        return false;
    }

    const uint32_t cmd_enable_offset = tcs_base + layout->enable;
    const uint32_t wait_offset = tcs_base + layout->wait;
    const uint32_t control_offset = tcs_base + layout->control;
    const uint32_t msgid_offset = tcs_base + layout->msgid;
    const uint32_t addr_offset = tcs_base + layout->addr;
    const uint32_t data_offset = tcs_base + layout->data;
    const uint32_t cmd_status_offset = tcs_base + layout->cmd_status;

    /* Match Coreboot's setup: clear previous command and completion state. */
    if (!touch_rpmh_write_sync(rsc, cmd_enable_offset, 0u) ||
        !touch_rpmh_write_sync(rsc, wait_offset, 0u))
        return false;

    control = touch_mmio_read(rsc, control_offset);
    control &= ~TOUCH_RPMH_AMC_TRIGGER;
    if (!touch_rpmh_write_sync(rsc, control_offset, control))
        return false;
    control &= ~TOUCH_RPMH_AMC_ENABLE;
    if (!touch_rpmh_write_sync(rsc, control_offset, control))
        return false;

    const uint32_t old_cmd_status =
        touch_mmio_read(rsc, cmd_status_offset);
    const uint32_t msgid = TOUCH_RPMH_MSGID_LEN |
        TOUCH_RPMH_MSGID_RESP_REQ | TOUCH_RPMH_MSGID_WRITE;

    /* Command slot zero, with response requested and WAIT_FOR_CMPL set. */
    touch_mmio_write(rsc, msgid_offset, msgid);
    touch_mmio_write(rsc, addr_offset, address);
    touch_mmio_write(rsc, data_offset, data);
    touch_mmio_write(rsc, wait_offset, 1u);
    __asm__ volatile("dsb sy" ::: "memory");

    if (touch_mmio_read(rsc, msgid_offset) != msgid ||
        touch_mmio_read(rsc, addr_offset) != address ||
        touch_mmio_read(rsc, data_offset) != data ||
        touch_mmio_read(rsc, wait_offset) != 1u) {
        printf("enchilada-touch: TCS%u command-buffer readback mismatch\n",
            selected);
        return false;
    }

    if (!touch_rpmh_write_sync(rsc, cmd_enable_offset, 1u)) {
        /* The command has not been triggered; leave its slot unclaimed. */
        (void)touch_rpmh_write_sync(rsc, cmd_enable_offset, 0u);
        (void)touch_rpmh_write_sync(rsc, wait_offset, 0u);
        return false;
    }

    /*
     * IRQ_ENABLE=0x3 is normal on SDM845: Linux enables IRQs for the ACTIVE
     * TCS group and completes requests in its RSC interrupt handler. This
     * HakiOS path polls instead, so mask only the TCS we are about to trigger.
     */
    const uint32_t irq_enable_offset =
        TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_ENABLE;
    const uint32_t irq_enable_before =
        touch_mmio_read(rsc, irq_enable_offset);
    const bool restore_irq = (irq_enable_before & tcs_bit) != 0;

    if (restore_irq) {
        printf("enchilada-touch: masking TCS%u completion IRQ for polled request "
            "(IRQ_ENABLE=%08x)\n", selected, irq_enable_before);
        if (!touch_rpmh_set_tcs_irq_enabled(rsc, tcs_bit, false)) {
            /* No trigger has been issued. Try to leave the original state. */
            (void)touch_rpmh_set_tcs_irq_enabled(rsc, tcs_bit, true);
            printf("enchilada-touch: refusing to trigger TCS%u because its IRQ "
                "could not be masked\n", selected);
            return false;
        }
    }

    /* Catch a newly pending completion before issuing our own command. */
    irq_status = touch_mmio_read(
        rsc, TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_STATUS);
    if (irq_status & tcs_bit) {
        printf("enchilada-touch: TCS%u IRQ became pending before trigger; "
            "leaving its interrupt masked for safety (status=%08x)\n",
            selected, irq_status);
        (void)touch_rpmh_write_sync(rsc, cmd_enable_offset, 0u);
        (void)touch_rpmh_write_sync(rsc, wait_offset, 0u);
        return false;
    }

    /* Enable AMC, then trigger it, as in Qualcomm's TCS implementation. */
    if (!touch_rpmh_write_sync(
            rsc, control_offset, TOUCH_RPMH_AMC_ENABLE)) {
        printf("enchilada-touch: TCS%u AMC enable failed before trigger\n",
            selected);

        /* No trigger was written, so this TCS can be cleaned up and unmasked. */
        bool cleanup_ok = true;
        control = touch_mmio_read(rsc, control_offset);
        control &= ~TOUCH_RPMH_AMC_TRIGGER;
        if (!touch_rpmh_write_sync(rsc, control_offset, control))
            cleanup_ok = false;
        control &= ~TOUCH_RPMH_AMC_ENABLE;
        if (!touch_rpmh_write_sync(rsc, control_offset, control))
            cleanup_ok = false;
        if (!touch_rpmh_write_sync(rsc, cmd_enable_offset, 0u))
            cleanup_ok = false;
        if (!touch_rpmh_write_sync(rsc, wait_offset, 0u))
            cleanup_ok = false;
        if (cleanup_ok && restore_irq)
            (void)touch_rpmh_set_tcs_irq_enabled(rsc, tcs_bit, true);
        return false;
    }

    touch_mmio_write(rsc, control_offset,
        TOUCH_RPMH_AMC_ENABLE | TOUCH_RPMH_AMC_TRIGGER);
    __asm__ volatile("dsb sy" ::: "memory");

    printf("enchilada-touch: RPMh TCS%u submitted addr=%08x "
        "data=%08x msgid=%08x\n", selected, address, data, msgid);

    /*
     * Require evidence that the command actually ran: observe BUSY->IDLE,
     * then verify ISSUED and COMPLETE. The bounded wait avoids hanging boot.
     */
    bool saw_busy = false;
    bool completed = false;
    uint32_t final_status = 0;
    uint32_t final_cmd_status = 0;

    for (unsigned elapsed = 0;
         elapsed < TOUCH_RPMH_REQUEST_TIMEOUT_US;
         elapsed += 2u) {
        final_status = touch_mmio_read(rsc, tcs_base + layout->status);
        final_cmd_status = touch_mmio_read(rsc, cmd_status_offset);

        if (final_status == 0)
            saw_busy = true;

        bool command_done =
            (final_cmd_status & (TOUCH_RPMH_STATUS_ISSUED |
                                 TOUCH_RPMH_STATUS_COMPLETE)) ==
                (TOUCH_RPMH_STATUS_ISSUED |
                 TOUCH_RPMH_STATUS_COMPLETE);

        if (final_status != 0 && command_done &&
            (saw_busy || final_cmd_status != old_cmd_status)) {
            completed = true;
            break;
        }

        touch_delay_us(NULL, 2);
    }

    if (!completed) {
        printf("enchilada-touch: RPMh TCS%u completion timeout "
            "saw_busy=%u status=%08x cmd_status=%08x old_cmd_status=%08x "
            "control=%08x enable=%08x\n",
            selected, saw_busy ? 1u : 0u, final_status,
            final_cmd_status, old_cmd_status,
            touch_mmio_read(rsc, control_offset),
            touch_mmio_read(rsc, cmd_enable_offset));
        if (restore_irq) {
            printf("enchilada-touch: TCS%u IRQ remains masked because the "
                "request may still be active\n", selected);
        }

        /* Never reclaim or unmask a TCS that may still be executing. */
        return false;
    }

    printf("enchilada-touch: RPMh TCS%u completed cmd_status=%08x\n",
        selected, final_cmd_status);

    /* TCS is idle now. Reclaim it and clear any latched completion status. */
    control = touch_mmio_read(rsc, control_offset);
    control &= ~TOUCH_RPMH_AMC_TRIGGER;
    if (!touch_rpmh_write_sync(rsc, control_offset, control))
        return false;
    control &= ~TOUCH_RPMH_AMC_ENABLE;
    if (!touch_rpmh_write_sync(rsc, control_offset, control))
        return false;

    if (!touch_rpmh_write_sync(rsc, cmd_enable_offset, 0u) ||
        !touch_rpmh_write_sync(rsc, wait_offset, 0u))
        return false;

    irq_status = touch_mmio_read(
        rsc, TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_STATUS);
    if (irq_status & tcs_bit) {
        touch_mmio_write(rsc,
            TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_CLEAR, tcs_bit);
        __asm__ volatile("dsb sy" ::: "memory");

        if (touch_mmio_read(
                rsc, TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_STATUS) & tcs_bit) {
            printf("enchilada-touch: TCS%u IRQ status would not clear\n",
                selected);
            return false;
        }
    }

    if (touch_mmio_read(rsc, tcs_base + layout->status) == 0) {
        printf("enchilada-touch: TCS%u remained busy after reclaim\n",
            selected);
        return false;
    }

    /* Restore only the bit that was enabled before we borrowed this TCS. */
    if (restore_irq) {
        if (!touch_rpmh_set_tcs_irq_enabled(rsc, tcs_bit, true)) {
            printf("enchilada-touch: TCS%u completed but its original IRQ "
                "enable could not be restored\n", selected);
            return false;
        }
        printf("enchilada-touch: TCS%u completion IRQ restored\n", selected);
    }

    printf("enchilada-touch: RPMh TCS%u reclaimed successfully\n", selected);
    return true;
}

static bool
touch_rpmh_enable_ldo28(void)
{
    uint32_t resource_address = 0;
    vm_offset_t db = ml_io_map_wcomb(
        (vm_offset_t)TOUCH_RPMH_CMD_DB_BASE,
        TOUCH_RPMH_CMD_DB_SIZE);

    if (!db) {
        printf("enchilada-touch: RPMh CMD_DB mapping failed\n");
        return false;
    }

    if (touch_rpmh_db_u32(db, 4) != TOUCH_RPMH_CMD_DB_MAGIC) {
        printf("enchilada-touch: RPMh CMD_DB magic invalid: %08x\n",
            touch_rpmh_db_u32(db, 4));
        return false;
    }

    if (!touch_rpmh_find_resource(db, "ldoa28", &resource_address) ||
        resource_address == 0) {
        printf("enchilada-touch: CMD_DB ldoa28 missing/invalid\n");
        return false;
    }

    printf("enchilada-touch: CMD_DB ldoa28 address=%08x\n",
        resource_address);

    vm_offset_t rsc = ml_io_map(
        (vm_offset_t)TOUCH_RPMH_RSC_BASE,
        TOUCH_RPMH_RSC_SIZE);
    if (!rsc) {
        printf("enchilada-touch: Apps RSC driver 2 mapping failed\n");
        return false;
    }

    uint32_t drv_id = touch_mmio_read(rsc, 0x00);
    uint32_t solver = touch_mmio_read(rsc, 0x04);
    uint32_t parent = touch_mmio_read(rsc, 0x0c);
    unsigned max_tcs =
        (parent >> (6u * TOUCH_RPMH_DRV_ID)) & 0x3fu;
    unsigned ncpt = (parent >> 27) & 0x1fu;
    struct touch_rpmh_layout layout;

    printf("enchilada-touch: RPMh RSC drv_id=%08x solver=%08x "
        "parent=%08x max_tcs=%u ncpt=%u\n",
        drv_id, solver, parent, max_tcs, ncpt);

    if (!touch_rpmh_get_layout(drv_id, &layout)) {
        printf("enchilada-touch: unsupported RSC layout\n");
        return false;
    }

    if (((solver >> 24) & 1u) != 0) {
        printf("enchilada-touch: RSC solver mode is active; "
            "refusing an ACTIVE request\n");
        return false;
    }

    if (layout.cmd_stride != 20u ||
        max_tcs < TOUCH_RPMH_ACTIVE_TCS || ncpt == 0 || ncpt > 16u) {
        printf("enchilada-touch: unexpected SDM845 RSC configuration\n");
        return false;
    }

    uint32_t irq_enable = touch_mmio_read(
        rsc, TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_ENABLE);
    uint32_t irq_status = touch_mmio_read(
        rsc, TOUCH_RPMH_TCS_OFFSET + TOUCH_RPMH_IRQ_STATUS);

    printf("enchilada-touch: RPMh layout major=%u cmd_stride=%u "
        "IRQ_ENABLE=%08x IRQ_STATUS=%08x\n",
        (drv_id >> 16) & 0xffu, layout.cmd_stride,
        irq_enable, irq_status);

    const struct {
        const char *name;
        uint32_t offset;
        uint32_t value;
    } requests[] = {
        { "voltage", 0x0u, 3000u },
        { "mode",    0x8u, 7u    },
        { "enable",  0x4u, 1u    },
    };

    for (unsigned i = 0; i < sizeof(requests) / sizeof(requests[0]); ++i) {
        printf("enchilada-touch: requesting LDO28 %s value=%u\n",
            requests[i].name, requests[i].value);

        if (!touch_rpmh_send_active(rsc, &layout, max_tcs, ncpt,
                resource_address + requests[i].offset,
                requests[i].value)) {
            printf("enchilada-touch: LDO28 %s request failed; "
                "stopping power sequence\n", requests[i].name);
            return false;
        }
    }

    touch_delay_us(NULL, 5000);
    printf("enchilada-touch: LDO28 enabled, "
        "voltage=3000mV mode=HPM(7)\n");
    return true;
}


static bool
touch_map_pin(struct enchilada_touch_session *s, unsigned index, unsigned gpio)
{
    const uint32_t offset = ftb_pin_offset(gpio);
    if (offset == 0 || index >= TOUCH_PIN_COUNT) {
        return false;
    }
    s->pin[index] = ml_io_map(FTB_TLMM_BASE + offset, 0x1000);
    return s->pin[index] != 0;
}

static bool
touch_map_hardware(struct enchilada_touch_session *s)
{
    s->gcc = ml_io_map(FTB_GCC_BASE, TOUCH_GCC_MAP_SIZE);
    s->wrapper = ml_io_map(FTB_QUP_WRAPPER_BASE, 0x1000);
    s->se = ml_io_map(FTB_SE_BASE, FTB_SE_SIZE);

    if (s->gcc == 0 || s->wrapper == 0 || s->se == 0) {
        printf("enchilada-touch: MMIO map failed, gcc=%lx wrapper=%lx se=%lx\n",
            (unsigned long)s->gcc, (unsigned long)s->wrapper,
            (unsigned long)s->se);
        return false;
    }

    if (!touch_map_pin(s, TOUCH_PIN_SDA, FTB_GPIO_SDA) ||
        !touch_map_pin(s, TOUCH_PIN_SCL, FTB_GPIO_SCL) ||
        !touch_map_pin(s, TOUCH_PIN_VIO, FTB_GPIO_VIO) ||
        !touch_map_pin(s, TOUCH_PIN_RST, FTB_GPIO_RST) ||
        !touch_map_pin(s, TOUCH_PIN_INT, FTB_GPIO_INT)) {
        printf("enchilada-touch: one or more TLMM pin maps failed\n");
        return false;
    }

    s->i2c.se.ctx = (void *)(uintptr_t)s->se;
    s->i2c.se.rd = touch_i2c_read;
    s->i2c.se.wr = touch_i2c_write;
    s->i2c.se.delay_us = touch_delay_us;
    s->i2c.wrapper.ctx = (void *)(uintptr_t)s->wrapper;
    s->i2c.wrapper.rd = touch_i2c_read;
    s->i2c.wrapper.wr = touch_i2c_write;
    s->i2c.poll_limit = TOUCH_POLL_LIMIT;
    return true;
}

static void
touch_read_clock_state(struct enchilada_touch_session *s)
{
    s->vote_before = touch_mmio_read(s->gcc, FTB_GCC_VOTE);
    s->halt_m = touch_mmio_read(s->gcc, FTB_HALT_M_AHB);
    s->halt_s = touch_mmio_read(s->gcc, FTB_HALT_S_AHB);
    s->halt_s4 = touch_mmio_read(s->gcc, FTB_HALT_S4);

    s->dfsr = touch_mmio_read(s->gcc,
        FTB_S4_RCG + FTB_RCG_DFSR);
    s->cfg_now = touch_mmio_read(s->gcc,
        FTB_S4_RCG + FTB_RCG_CFG);

    for (unsigned level = 0; level < FTB_DFS_LEVELS; level++) {
        s->perf_cfg[level] = touch_mmio_read(s->gcc,
            FTB_S4_RCG + FTB_RCG_PERF_CFG(level));
        s->perf_m[level] = touch_mmio_read(s->gcc,
            FTB_S4_RCG + FTB_RCG_PERF_M(level));
        s->perf_n[level] = touch_mmio_read(s->gcc,
            FTB_S4_RCG + FTB_RCG_PERF_N(level));
    }

    s->xo_level = ftb_xo_level(s->dfsr, s->perf_cfg, s->perf_m,
        s->perf_n, FTB_DFS_LEVELS, s->cfg_now);
}

static void
touch_report_snapshot(struct enchilada_touch_session *s)
{
    int info_rc;

    touch_read_clock_state(s);
    printf("enchilada-touch: stage 1, read-only hardware snapshot\n");
    printf("enchilada-touch: GCC vote=%08x halt M=%08x S=%08x S4=%08x\n",
        s->vote_before, s->halt_m, s->halt_s, s->halt_s4);
    printf("enchilada-touch: S4 DFSR=%08x CFG=%08x XO level=%d\n",
        s->dfsr, s->cfg_now, s->xo_level);

    /* A read of a clock-gated serial engine can hang the bus, even in a
     * nominally read-only diagnostic. Only inspect it when all three clocks
     * were already running; stage 2 can request them separately. */
    if (ftb_branch_running(s->halt_m) && ftb_branch_running(s->halt_s) &&
        ftb_branch_running(s->halt_s4)) {
        info_rc = geni_i2c_read_info(&s->i2c);
        printf("enchilada-touch: QUP version=%08x GENI fw=%08x proto=%u ",
            s->i2c.info.qup_hw_version, s->i2c.info.fw_revision,
            s->i2c.info.protocol);
        printf("IFDIS=%08x HW_PARAM0=%08x FIFO depth=%u width=%u IOS=%08x rc=%d\n",
            s->i2c.info.if_disable, s->i2c.info.hw_param0,
            s->i2c.info.tx_fifo_depth, s->i2c.info.fifo_width_bits,
            touch_mmio_read(s->se, GI2C_IOS), info_rc);
    } else {
        printf("enchilada-touch: QUP/GENI snapshot skipped: clocks are not running\n");
    }

    printf("enchilada-touch: pins SDA ctl=%08x io=%08x, SCL ctl=%08x io=%08x\n",
        touch_mmio_read(s->pin[TOUCH_PIN_SDA], 0),
        touch_mmio_read(s->pin[TOUCH_PIN_SDA], 4),
        touch_mmio_read(s->pin[TOUCH_PIN_SCL], 0),
        touch_mmio_read(s->pin[TOUCH_PIN_SCL], 4));
    printf("enchilada-touch: pins VIO ctl=%08x io=%08x, RST ctl=%08x io=%08x, INT ctl=%08x io=%08x\n",
        touch_mmio_read(s->pin[TOUCH_PIN_VIO], 0),
        touch_mmio_read(s->pin[TOUCH_PIN_VIO], 4),
        touch_mmio_read(s->pin[TOUCH_PIN_RST], 0),
        touch_mmio_read(s->pin[TOUCH_PIN_RST], 4),
        touch_mmio_read(s->pin[TOUCH_PIN_INT], 0),
        touch_mmio_read(s->pin[TOUCH_PIN_INT], 4));
    printf("enchilada-touch: no GPIO, clock, reset, I2C or RPMh writes performed in stage 1\n");
}

static void
touch_pin_config(struct enchilada_touch_session *s, unsigned pin,
    unsigned function, unsigned drive_ma, unsigned pull, int output)
{
    touch_mmio_write(s->pin[pin], 0,
        ftb_pin_cfg(function, drive_ma, pull, output));
}

static void
touch_pin_output(struct enchilada_touch_session *s, unsigned pin, bool high)
{
    touch_mmio_write(s->pin[pin], 4, high ? FTB_IO_OUT : 0);
}

static bool
touch_enable_geni_and_probe(struct enchilada_touch_session *s)
{
    bool clocks_on = false;
    int rc;
    const uint8_t pdt_pointer = RMI_PDT_START;

    printf("enchilada-touch: stage 2, enabling QUP clocks and configuring pins\n");
    if (s->xo_level < 0) {
        printf("enchilada-touch: no 19.2 MHz S4 DFS level; refusing GENI setup\n");
        return false;
    }

    /* Add our votes without clearing votes owned by other clock consumers. */
    touch_mmio_write(s->gcc, FTB_GCC_VOTE,
        touch_mmio_read(s->gcc, FTB_GCC_VOTE) | FTB_VOTE_ALL);

    for (unsigned waited = 0; waited < 20000 && !clocks_on; waited += 10) {
        clocks_on = ftb_branch_running(touch_mmio_read(s->gcc, FTB_HALT_M_AHB)) &&
            ftb_branch_running(touch_mmio_read(s->gcc, FTB_HALT_S_AHB)) &&
            !(touch_mmio_read(s->gcc, FTB_HALT_S4) & FTB_CBCR_CLK_OFF);
        if (!clocks_on) {
            touch_delay_us(NULL, 10);
        }
    }

    s->vote_after = touch_mmio_read(s->gcc, FTB_GCC_VOTE);
    s->halt_m = touch_mmio_read(s->gcc, FTB_HALT_M_AHB);
    s->halt_s = touch_mmio_read(s->gcc, FTB_HALT_S_AHB);
    s->halt_s4 = touch_mmio_read(s->gcc, FTB_HALT_S4);
    printf("enchilada-touch: clock vote=%08x halt M=%08x S=%08x S4=%08x\n",
        s->vote_after, s->halt_m, s->halt_s, s->halt_s4);
    if (!clocks_on) {
        printf("enchilada-touch: QUP clocks did not start; stopping before SE access\n");
        return false;
    }

    /* QUP12 pin mux and interrupt input configuration from the board DTS. */
    printf("enchilada-touch: trace A: SDA\n");
   touch_pin_config(s, TOUCH_PIN_SDA, FTB_FUNC_QUP12, 2,
        FTB_PULL_NONE, 0);
    printf("enchilada-touch: trace B: SCL\n");
   touch_pin_config(s, TOUCH_PIN_SCL, FTB_FUNC_QUP12, 2,
        FTB_PULL_NONE, 0);
    printf("enchilada-touch: trace C: INT\n");
   touch_pin_config(s, TOUCH_PIN_INT, FTB_FUNC_GPIO, 16,
        FTB_PULL_UP, 0);

    printf("enchilada-touch: trace D: VIO\n");
   /* The GPIO 88 rail is the 1.8 V level shifter, not controller VDD. */
    touch_pin_output(s, TOUCH_PIN_VIO, true);
    touch_pin_config(s, TOUCH_PIN_VIO, FTB_FUNC_GPIO, 2,
        FTB_PULL_NONE, 1);
    printf("enchilada-touch: trace E: VIO settling\n");
    hakios_rpmh_lock();
    bool rail_ready = touch_rpmh_enable_ldo28();
    hakios_rpmh_unlock();
    if (!rail_ready) {
        printf("enchilada-touch: LDO28 power sequence failed; "
            "aborting touch stage before reset\n");
        return false;
    }

   touch_sleep_ms(NULL, FTB_VIO_SETTLE_MS);

    printf("enchilada-touch: trace F: reset\n");
   /* Reset is active-low: high, low, high, followed by the panel startup delay. */
   touch_pin_output(s, TOUCH_PIN_RST, true);
   printf("enchilada-touch: trace F1: RST high output write returned\n");

   touch_pin_config(s, TOUCH_PIN_RST, FTB_FUNC_GPIO, 16,
       FTB_PULL_UP, 1);
   printf("enchilada-touch: trace F2: RST control configured\n");

   touch_sleep_ms(NULL, FTB_RESET_STEP_MS);
   printf("enchilada-touch: trace F3: first reset delay returned\n");

   touch_pin_output(s, TOUCH_PIN_RST, false);
   printf("enchilada-touch: trace F4: RST low output write returned\n");

   touch_sleep_ms(NULL, FTB_RESET_STEP_MS);
   printf("enchilada-touch: trace F5: second reset delay returned\n");

   touch_pin_output(s, TOUCH_PIN_RST, true);
   printf("enchilada-touch: trace F6: RST high output write returned\n");

   touch_sleep_ms(NULL, FTB_STARTUP_MS);
   printf("enchilada-touch: trace F7: startup delay returned\n");

   printf("enchilada-touch: trace G: reset complete\n");


    printf("enchilada-touch: trace H: GENI init\n");
   rc = geni_i2c_init(&s->i2c);
    if (rc != 0) {
        printf("enchilada-touch: GENI init failed: %d, fw=%08x proto=%u FIFO=%u width=%u\n",
            rc, s->i2c.info.fw_revision, s->i2c.info.protocol,
            s->i2c.info.tx_fifo_depth, s->i2c.info.fifo_width_bits);
        return false;
    }

    printf("enchilada-touch: trace I: GENI initialized\n");
   rc = geni_i2c_set_clock(&s->i2c, (unsigned)s->xo_level,
        FTB_TCXO_HZ, s->opt.hz);
    if (rc != 0) {
        printf("enchilada-touch: GENI clock setup failed: %d at %u Hz\n",
            rc, s->opt.hz);
        return false;
    }
    printf("enchilada-touch: GENI ready, XO level=%d, I2C=%u Hz\n",
        s->xo_level, s->opt.hz);

    int ack_rc = GI2C_ERR_ADDR_NACK;
    unsigned tries;
    for (tries = 1; tries <= 5; tries++) {
        ack_rc = geni_i2c_write(&s->i2c, FTB_I2C_ADDR,
            &pdt_pointer, 1, 1);
        if (ack_rc != GI2C_ERR_ADDR_NACK && ack_rc != GI2C_ERR_TIMEOUT) {
            break;
        }
        touch_sleep_ms(NULL, 20);
    }
    if (tries > 5) {
        tries = 5;
    }
    printf("enchilada-touch: RMI4 address %#x ACK probe rc=%d tries=%u IOS=%08x\n",
        FTB_I2C_ADDR, ack_rc, tries, touch_mmio_read(s->se, GI2C_IOS));
  printf("enchilada-touch: GENI transfer trace seen_irq=%08x tx_wm_events=%u tx_fifo_writes=%u tx_bytes_queued=%u m_irq_en=%08x\n",
      s->i2c.seen_irq, s->i2c.tx_wm_events,
      s->i2c.tx_fifo_writes, s->i2c.tx_bytes_queued,
      touch_mmio_read(s->se, GI2C_M_IRQ_EN));
  printf("enchilada-touch: GENI diagnostics xfers=%u nacks=%u timeouts=%u errors=%u recoveries=%u first_err=%d last_err=%d snap=%u irq=%08x geni=%08x gp_len=%08x ios=%08x txfs=%08x rxfs=%08x cmd=%08x\\n",
      s->i2c.xfers, s->i2c.nacks, s->i2c.timeouts,
      s->i2c.errors, s->i2c.recoveries,
      s->i2c.first_err, s->i2c.last_err,
      s->i2c.snap_valid, s->i2c.snap_irq,
      s->i2c.snap_status, s->i2c.snap_gp_len,
      s->i2c.snap_ios, s->i2c.snap_txfs,
      s->i2c.snap_rxfs, s->i2c.snap_cmd);
    if (ack_rc != 0) {
        printf("enchilada-touch: no ACK. LDO28 is not requested by this prototype, so the controller may still be unpowered\n");
        return false;
    }
    return true;
}

static bool
touch_rmi_setup(struct enchilada_touch_session *s)
{
    const struct rmi_bus bus = {
        .ctx = &s->link,
        .read = ftb_rmi_read,
        .write = ftb_rmi_write,
        .delay_ms = touch_sleep_ms
    };
    int rc;

    printf("enchilada-touch: stage 3, scanning Synaptics RMI4\n");
    s->link.i2c = &s->i2c;
    s->link.addr = FTB_I2C_ADDR;
    s->link.last = 0;
    rmi_init(&s->rmi, &bus);
    s->rmi.force_fallback = (int)s->opt.force_fallback;

    rc = rmi_scan_pdt(&s->rmi);
    if (rc != 0) {
        printf("enchilada-touch: RMI4 PDT scan failed: %d\n", rc);
        return false;
    }
    printf("enchilada-touch: PDT %s functions=%u IRQs=%u IRQ registers=%u F01=%d F12=%d\n",
        s->rmi.pdt_mode == RMI_PDT_FALLBACK ? "S3706B fallback" : "scanned",
        s->rmi.nfn, s->rmi.irq_count, s->rmi.irq_regs,
        s->rmi.f01, s->rmi.f12);
    for (unsigned i = 0; i < s->rmi.nfn; i++) {
        const struct rmi_function *f = &s->rmi.fn[i];
        printf("enchilada-touch: F%02x query=%04x control=%04x data=%04x irq=%u/%u\n",
            f->number, f->query, f->control, f->data,
            f->irq_pos, f->irq_count);
    }

    rc = rmi_f01_read_info(&s->rmi);
    if (rc != 0) {
        printf("enchilada-touch: F01 info failed: %d status=%02x\n",
            rc, s->rmi.status);
        return false;
    }
    printf("enchilada-touch: F01 manufacturer=%02x query1=%02x product='%s' status=%02x\n",
        s->rmi.manufacturer, s->rmi.query1,
        s->rmi.product_id, s->rmi.status);

    rc = rmi_f01_configure(&s->rmi, 1);
    if (rc != 0) {
        printf("enchilada-touch: F01 configure failed: %d\n", rc);
        return false;
    }

    rc = rmi_f12_probe(&s->rmi);
    if (rc != 0) {
        printf("enchilada-touch: F12 probe failed: %d query0=%02x\n",
            rc, s->rmi.f12_query0);
        return false;
    }

    s->map.max_x = s->rmi.max_x ? s->rmi.max_x : FTB_DEFAULT_MAX_X;
    s->map.max_y = s->rmi.max_y ? s->rmi.max_y : FTB_DEFAULT_MAX_Y;
    s->map.orient = s->opt.orient;
    printf("enchilada-touch: F12 %s objects=%u data1=%u@%u read=%u max=%ux%u orient=%u\n",
        s->rmi.f12_hardcoded ? "hardcoded" : "descriptor",
        s->rmi.objects, s->rmi.data1_size, s->rmi.data1_offset,
        s->rmi.read_size, s->map.max_x, s->map.max_y,
        s->map.orient);
    return true;
}

static void
touch_post_release_all(struct enchilada_touch_session *s)
{
    (void)enchilada_touch_deliver(&s->events, &s->map, NULL, 0);
}

static void
touch_publish_contacts(struct enchilada_touch_session *s,
    unsigned count, const struct rmi_contact *contacts)
{
    if (!enchilada_touch_deliver(&s->events, &s->map, contacts, count))
        printf("enchilada-touch: invalid contact frame, leaving previous state alone\n");
}

static struct enchilada_touch_guard touch_guard;
static uint32_t touch_started;

static void
touch_poll_loop(struct enchilada_touch_session *s)
{
    const unsigned period_ms = 1000u / s->opt.rate;
    unsigned failures = 0;
    unsigned summary_ticks = 0;

    printf("enchilada-touch: stage 4, polling at %u Hz, poll_all=%u\n",
        s->opt.rate, s->opt.poll_all);

    while (enchilada_touch_begin(&touch_guard)) {
        uint8_t status = 0;
        uint32_t irq = 0;
        int rc;

        s->polls++;
        rc = rmi_read_irq(&s->rmi, &status, &irq);
        if (rc == 0) {
            s->last_status = status;
            if (status & RMI_F01_STATUS_UNCONFIGURED) {
                printf("enchilada-touch: controller became unconfigured; reconfiguring F01\n");
                touch_post_release_all(s);
                rc = rmi_f01_configure(&s->rmi, 1);
            }
        }

        if (rc == 0 && (s->opt.poll_all || (irq & s->rmi.abs_mask))) {
            struct rmi_contact contacts[RMI_MAX_OBJECTS];
            const int n = rmi_f12_read_contacts(&s->rmi,
                contacts, RMI_MAX_OBJECTS);
            if (n >= 0) {
                touch_publish_contacts(s, (unsigned)n, contacts);
                s->frames++;
            } else {
                rc = n;
            }
        }

        if (rc != 0) {
            s->bus_errors++;
            s->last_error = rc;
            failures++;
            if (failures == 1 || (s->bus_errors % 64u) == 0) {
                printf("enchilada-touch: I2C/RMI poll error %d, total=%u\n",
                    rc, s->bus_errors);
            }
            if (failures >= 20) {
                s->backoffs++;
                touch_post_release_all(s);
                failures = 0;
                printf("enchilada-touch: 20 consecutive poll failures, backing off for 1 s\n");
                enchilada_touch_end(&touch_guard);
                touch_sleep_ms(NULL, 1000);
                continue;
            }
        } else {
            failures = 0;
        }

        if (++summary_ticks >= s->opt.rate) {
            summary_ticks = 0;
            printf("enchilada-touch: polls=%u frames=%u contacts=%u bus_errors=%u backoffs=%u status=%02x last_rc=%d\n",
                s->polls, s->frames, __builtin_popcount(s->events.live),
                s->bus_errors, s->backoffs, s->last_status,
                s->last_error);
        }

        enchilada_touch_end(&touch_guard);
        delay_for_interval(period_ms, NSEC_PER_MSEC);
    }
}

static void
enchilada_touch_read_options(struct enchilada_touch_options *o)
{
    o->steps = TOUCH_DEFAULT_STEPS;
    o->hz = TOUCH_DEFAULT_HZ;
    o->rate = TOUCH_DEFAULT_RATE;
    o->orient = 0;
    o->force_fallback = 0;
    o->poll_all = TOUCH_DEFAULT_POLL_ALL;

    PE_parse_boot_argn("enchilada_touch_steps", &o->steps, sizeof(o->steps));
    PE_parse_boot_argn("enchilada_touch_hz", &o->hz, sizeof(o->hz));
    PE_parse_boot_argn("enchilada_touch_rate", &o->rate, sizeof(o->rate));
    PE_parse_boot_argn("enchilada_touch_orient", &o->orient, sizeof(o->orient));
    PE_parse_boot_argn("enchilada_touch_pdt", &o->force_fallback,
        sizeof(o->force_fallback));
    PE_parse_boot_argn("enchilada_touch_poll_all", &o->poll_all,
        sizeof(o->poll_all));

    if (o->steps > TOUCH_MAX_STEPS) o->steps = TOUCH_MAX_STEPS;
    if (o->hz != 100000u && o->hz != 400000u && o->hz != 1000000u)
        o->hz = TOUCH_DEFAULT_HZ;
    if (o->rate < TOUCH_MIN_RATE || o->rate > TOUCH_MAX_RATE)
        o->rate = TOUCH_DEFAULT_RATE;
    o->orient &= (FTB_ORIENT_SWAP | FTB_ORIENT_MIRROR_X |
        FTB_ORIENT_MIRROR_Y);
}

static struct enchilada_touch_session g_enchilada_touch_session;

static void
enchilada_touch_thread(void *parameter, __unused wait_result_t result)
{
    struct enchilada_touch_session *s = &g_enchilada_touch_session;
    const unsigned requested_steps = (unsigned)(uintptr_t)parameter;

    bzero(s, sizeof(*s));
    s->xo_level = -1;
    enchilada_touch_read_options(&s->opt);
    if (requested_steps >= 1 && requested_steps <= TOUCH_MAX_STEPS) {
        s->opt.steps = requested_steps;
    }

    printf("enchilada-touch: prototype enabled, diagnostic stage %u\n",
        s->opt.steps);
    if (!enchilada_touch_begin(&touch_guard)) goto finished;
    if (!touch_map_hardware(s)) {
        goto out;
    }

    touch_report_snapshot(s);
    if (s->opt.steps < 2) {
        goto out;
    }

    if (!touch_enable_geni_and_probe(s)) {
        goto out;
    }
    if (s->opt.steps < 3) {
        goto out;
    }

    if (!touch_rmi_setup(s)) {
        goto out;
    }
    if (s->opt.steps < 4) {
        goto out;
    }

    enchilada_touch_end(&touch_guard);
    touch_poll_loop(s);
out:
    if (!__atomic_load_n(&touch_guard.stopping, __ATOMIC_SEQ_CST) && s->i2c.saved) {
        int restored = geni_i2c_release(&s->i2c);
        printf("enchilada-touch: restoring idle GENI settings: %d\n", restored);
    }
    enchilada_touch_end(&touch_guard);
finished:
    printf("enchilada-touch: prototype stopped after requested stage %u\n",
        s->opt.steps);
    thread_terminate(current_thread());
}

void
hakios_enchilada_touch_init(void)
{
    uint32_t enabled = 0;
    uint32_t steps = TOUCH_DEFAULT_STEPS;
    thread_t thread;

    const struct hakios_board *board = hakios_board();
    if (!board || !board->name || strcmp(board->name, "enchilada") != 0) return;

    if (!PE_parse_boot_argn("enchilada_touch", &enabled,
        sizeof(enabled)) || enabled == 0) {
        return;
    }
    /* enchilada_touch=1 alone means the full verified stage (4): the bare
     * default steps value (1) was a bring-up stop, not the booted config. */
    if (!PE_parse_boot_argn("enchilada_touch_steps", &steps, sizeof(steps))) {
        steps = 4;
    }
    if (steps == 0) {
        return;
    }
    if (steps > TOUCH_MAX_STEPS) {
        steps = TOUCH_MAX_STEPS;
    }
    if (!__sync_bool_compare_and_swap(&touch_started, 0u, 1u)) {
        return;
    }

    printf("enchilada-touch: enabled, requested stage %u\n", steps);
    if (kernel_thread_start(enchilada_touch_thread,
        (void *)(uintptr_t)steps, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    } else {
        printf("enchilada-touch: could not start polling thread\n");
        __atomic_store_n(&touch_started, 0, __ATOMIC_SEQ_CST);
    }
}

/* No sleeping locks here: loader return can run after other CPUs have stopped. */
void
hakios_enchilada_touch_quiesce(void)
{
    if (!__atomic_load_n(&touch_started, __ATOMIC_SEQ_CST)) return;
    enchilada_touch_stop(&touch_guard);
    for (unsigned i = 0; i < 100 && __atomic_load_n(&touch_guard.busy, __ATOMIC_SEQ_CST); i++)
        touch_delay_us(NULL, 1000);
    if (__atomic_load_n(&touch_guard.busy, __ATOMIC_SEQ_CST)) {
        printf("enchilada-touch: worker did not stop; leaving hardware as found\n");
        return;
    }
    if (g_enchilada_touch_session.i2c.saved) {
        int rc = geni_i2c_release(&g_enchilada_touch_session.i2c);
        printf("enchilada-touch: GENI restore on return: %d\n", rc);
    }
    /* The pin and rail state is deliberately left alone: other clients may share the supply. */
}
