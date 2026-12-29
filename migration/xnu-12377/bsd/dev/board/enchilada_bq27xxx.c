/*
 * OnePlus 6 (enchilada) TI bq27xxx battery fuel gauge, on GENI I2C10.
 *
 * The device tree identifies a bq27411 at 0x55. Some replacement OnePlus 6
 * packs contain a bq27541, which has a different standard-command register
 * map. Query Control(DEVICE_TYPE) before reading data and select the map.
 *
 * The gauge data path is read-only. The sole command write is the
 * non-persistent DeviceType query. No unseal, data-memory writes, gauge
 * configuration writes are performed. PMI8998 charging is controlled separately
 * through the board-matched SMB2 policy when enabled by the startup service.
 *
 * Board facts: I2C10 SE 0x00a88000, QUPv3 wrapper 1 / SE2 0x00ac0000,
 * GCC S2 source RCG 0x18278, S2 vote bit 24, SDA/SCL GPIO55/GPIO56
 * (qup10), 100 kHz, 7-bit gauge address 0x55.
 *
 * References: sdm845.dtsi, sdm845-oneplus-common.dtsi, gcc-sdm845.c,
 * pinctrl-sdm845.c, TI bq27411-G1 datasheet, Linux bq27xxx register maps
 * and OnePlus 6 replacement-pack DeviceType autodetection.
 */
#include <stdint.h>
#include <stdbool.h>

#include <kern/clock.h>
#include <kern/locks.h>
#include "enchilada_charger.h"
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include "enchilada_geni_i2c.h"
#include <sys/board/input.h>
#include "board.h"
#include "enchilada_defaults.h"
#include <sys/sysctl.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

#define BQ27XXX_I2C_ADDR             0x55u
#define BQ27XXX_BUS_HZ               100000u
#define BQ27XXX_POLL_MS              5000u
#define BQ27XXX_POLL_LIMIT           20000u

#define BQ27XXX_SE_PA                0x00a88000ULL
#define BQ27XXX_SE_SIZE              0x4000u
#define BQ27XXX_QUP_PA               0x00ac0000ULL
#define BQ27XXX_QUP_SIZE             0x1000u
#define BQ27XXX_GCC_PA               0x00100000ULL
#define BQ27XXX_GCC_SIZE             0x60000u
#define BQ27XXX_TLMM_PA              0x03400000ULL
#define BQ27XXX_TLMM_NORTH           0x00500000u
#define BQ27XXX_GPIO_STRIDE          0x1000u
#define BQ27XXX_GPIO_SDA             55u
#define BQ27XXX_GPIO_SCL             56u
#define BQ27XXX_QUP10_FUNCTION       1u

/* QUPv3 wrapper 1 shared AHB clocks and serial-engine 2 clock. */
#define BQ27XXX_GCC_VOTE             0x5200cu
#define BQ27XXX_GCC_VOTE_M_AHB       (1u << 20)
#define BQ27XXX_GCC_VOTE_S_AHB       (1u << 21)
#define BQ27XXX_GCC_VOTE_S2          (1u << 24)
#define BQ27XXX_GCC_VOTE_ALL         (BQ27XXX_GCC_VOTE_M_AHB | BQ27XXX_GCC_VOTE_S_AHB | BQ27XXX_GCC_VOTE_S2)
#define BQ27XXX_GCC_HALT_M_AHB       0x1800cu
#define BQ27XXX_GCC_HALT_S_AHB       0x18010u
#define BQ27XXX_GCC_HALT_S2          0x18274u
#define BQ27XXX_GCC_S2_RCG           0x18278u
#define BQ27XXX_RCG_DFSR             0x14u
#define BQ27XXX_RCG_PERF_CFG(level)  (0x1cu + 4u * (level))
#define BQ27XXX_RCG_PERF_M(level)    (0x5cu + 4u * (level))
#define BQ27XXX_RCG_PERF_N(level)    (0x9cu + 4u * (level))
#define BQ27XXX_DFS_LEVELS           8u
#define BQ27XXX_TCXO_HZ              19200000ULL
#define BQ27XXX_CBCR_CLK_OFF         (1u << 31)
#define BQ27XXX_CBCR_HW_CTL          (1u << 1)

#define BQ27XXX_REG_CONTROL          0x00u
#define BQ27XXX_DEVICE_TYPE_CMD      0x0001u
#define BQ27411_DEVICE_TYPE           0x0421u
#define BQ27541_DEVICE_TYPE           0x0541u
#define BQ27XXX_REG_INVALID          0xffu

#define BQ27XXX_FLAG_DSG             (1u << 0)
#define BQ27XXX_FLAG_BAT_DET         (1u << 3)
#define BQ27XXX_FLAG_CHG             (1u << 8)
#define BQ27XXX_FLAG_FC              (1u << 9)

struct bq27xxx_register_map {
    uint8_t temperature;
    uint8_t internal_temperature;
    uint8_t voltage;
    uint8_t flags;
    uint8_t remaining_capacity;
    uint8_t full_charge_capacity;
    uint8_t average_current;
    uint8_t state_of_charge;
    uint8_t design_capacity;
    uint8_t cycle_count;
};

/* bq27411 uses the bq27421 standard-command layout. */
static const struct bq27xxx_register_map bq27411_map = {
    .temperature = 0x02, .internal_temperature = 0x1e,
    .voltage = 0x04, .flags = 0x06,
    .remaining_capacity = 0x0c, .full_charge_capacity = 0x0e,
    .average_current = 0x10, .state_of_charge = 0x1c,
    .design_capacity = 0x3c, .cycle_count = BQ27XXX_REG_INVALID
};

/* bq27541 uses a different standard-command layout. */
static const struct bq27xxx_register_map bq27541_map = {
    .temperature = 0x06, .internal_temperature = 0x28,
    .voltage = 0x08, .flags = 0x0a,
    .remaining_capacity = 0x10, .full_charge_capacity = 0x12,
    .average_current = 0x14, .state_of_charge = 0x2c,
    .design_capacity = 0x3c, .cycle_count = 0x2a
};

struct bq27xxx_sample {
    uint16_t flags;
    uint16_t voltage_mv;
    uint16_t remaining_mah;
    uint16_t full_mah;
    uint16_t design_mah;
    uint16_t cycles;
    uint16_t soc;
    int16_t average_current_ma;
    int32_t temperature_millic;
    int32_t internal_temperature_millic;
    int battery_present;
};

extern void HakiosBatteryReport(const void *state, unsigned size);

static vm_offset_t bq27xxx_gcc;
static vm_offset_t bq27xxx_wrapper;
static vm_offset_t bq27xxx_se;
static vm_offset_t bq27xxx_sda;
static vm_offset_t bq27xxx_scl;
static struct geni_i2c bq27xxx_i2c;
static const struct bq27xxx_register_map *bq27xxx_map;
static thread_call_t bq27xxx_call;

static int bq27xxx_device_type_value = -1;
static int bq27xxx_detected_value;
static int bq27xxx_voltage_mv_value = -1;
static int bq27xxx_soc_percent_value = -1;
static int bq27xxx_average_current_ma_value = -1;
static int bq27xxx_temperature_millic_value = -1;

int
hakios_enchilada_battery_temperature(void)
{
    return bq27xxx_temperature_millic_value == -1 ? -273 :
        bq27xxx_temperature_millic_value / 1000;
}
static int bq27xxx_internal_temperature_millic_value = -1;
static int bq27xxx_remaining_mah_value = -1;
static int bq27xxx_full_charge_mah_value = -1;
static int bq27xxx_design_capacity_mah_value = -1;
static int bq27xxx_cycle_count_value = -1;
static int bq27xxx_flags_value = -1;
static int bq27xxx_battery_present_value = -1;
static int bq27xxx_charging_flag_value = -1;
static int bq27xxx_discharging_flag_value = -1;
static int bq27xxx_full_flag_value = -1;
static int bq27xxx_last_error_value;
static int bq27xxx_sample_count_value;
static int bq27xxx_error_count_value;

/* OnePlus 6 OOS11 DT: PMI8998 SMB2 is SPMI slave 2, CHGR 0x1000 and
 * CHGR_MISC 0x1600. Linux qcom_smbx uses POWER_PATH_STATUS (0x160b) to
 * report USB online, and BATTERY_CHARGER_STATUS_1 (0x1006) for charge state.
 * Reading these leaves the firmware's charging limits and watchdog alone. */
#define SMB2_ARB_CORE_PA             0x0c440000UL
#define SMB2_ARB_CNFG_PA             0x0c40a000UL
#define SMB2_ARB_OBSERVER_PA         0x0e600000UL
#define SMB2_ARB_VERSION_5           0x50000000u
#define SMB2_ARB_CHANNEL(n)          (0x900u + 4u * (n))
#define SMB2_ARB_OWNER(n)            (0x700u + 4u * (n))
#define SMB2_ARB_MAX_CHANNELS        512u
#define SMB2_PPID_CHGR               0x210u
#define SMB2_PPID_MISC               0x216u
#define SMB2_REG_CHARGE_STATE         0x06u
#define SMB2_REG_CHARGE_STATUS_2       0x07u
#define SMB2_REG_CHARGE_ENABLE         0x42u
#define SMB2_REG_CHARGE_CFG2           0x51u
#define SMB2_REG_INPUT_LIMIT          0x07u
#define SMB2_REG_POWER_PATH           0x0bu
#define SMB2_PATH_USB_USED            (1u << 4)
#define SMB2_PATH_VALID               (1u << 0)
#define SMB2_OBS_COMMAND              0x00u
#define SMB2_OBS_STATUS               0x08u
#define SMB2_OBS_DATA                 0x18u
#define SMB2_OBS_READ                 (1u << 27)
#define SMB2_OBS_DONE                 (1u << 0)
#define SMB2_OBS_ERROR                (0x0eu)

static vm_offset_t smb2_core, smb2_cnfg, smb2_observer;
static int smb2_chgr_channel = -1, smb2_misc_channel = -1, smb2_usb_channel = -1;
static vm_offset_t smb2_write_channels[3];
static int smb2_control, smb2_policy_state, smb2_requested_input_ma;
/* Cached observations from existing policy reads; no additional hardware I/O.
 * -2 = not attempted this tick, -1 = read failed, 0..255 = raw byte. */
static int smb2_apsd_status_value = -2, smb2_apsd_result_value = -2;
/* Diagnostic only: this observation must not select charging limits. */
static int smb2_apsd_is_ocp_value = -1;
static int smb2_write_errors, smb2_last_write_address, smb2_last_write_status;
static bool smb2_managed, smb2_stopping;
static LCK_GRP_DECLARE(smb2_lck_group, "enchilada-charger");
static LCK_MTX_DECLARE(smb2_lck, &smb2_lck_group);
static int smb2_power_path_value = -1, smb2_charge_state_value = -1;
static int smb2_usb_online_value = -1, smb2_read_errors_value;
static int smb2_charge_status_2_value = -1, smb2_charge_enable_value = -1;
static int smb2_charge_cfg2_value = -1, smb2_input_limit_ma_value = -1;
static int smb2_last_online = -1, smb2_last_status = -1;

SYSCTL_DECL(_kern_hakios);

SYSCTL_INT(_kern_hakios, OID_AUTO, smb2_power_path, CTLFLAG_RD | CTLFLAG_LOCKED,
    &smb2_power_path_value, 0, "PMI8998 SMB2 POWER_PATH_STATUS, -1 if unreadable");
SYSCTL_INT(_kern_hakios, OID_AUTO, smb2_charge_state, CTLFLAG_RD | CTLFLAG_LOCKED,
    &smb2_charge_state_value, 0, "PMI8998 SMB2 charge state, -1 if unreadable");
SYSCTL_INT(_kern_hakios, OID_AUTO, smb2_usb_online, CTLFLAG_RD | CTLFLAG_LOCKED,
    &smb2_usb_online_value, 0, "1 if SMB2 reports a valid USB power path");
SYSCTL_INT(_kern_hakios, OID_AUTO, smb2_read_errors, CTLFLAG_RD | CTLFLAG_LOCKED,
    &smb2_read_errors_value, 0, "failed read-only SMB2 SPMI transfers");
SYSCTL_INT(_kern_hakios, OID_AUTO, smb2_charge_status_2, CTLFLAG_RD | CTLFLAG_LOCKED,
    &smb2_charge_status_2_value, 0, "PMI8998 charger status 2; bit 5 battery overvoltage");
SYSCTL_INT(_kern_hakios, OID_AUTO, smb2_charge_enable, CTLFLAG_RD | CTLFLAG_LOCKED,
    &smb2_charge_enable_value, 0, "PMI8998 charge enable command raw byte; bit 0 is enable");
SYSCTL_INT(_kern_hakios, OID_AUTO, smb2_charge_cfg2, CTLFLAG_RD | CTLFLAG_LOCKED,
    &smb2_charge_cfg2_value, 0, "PMI8998 charger configuration 2 raw byte");
SYSCTL_INT(_kern_hakios, OID_AUTO, smb2_input_limit_ma, CTLFLAG_RD | CTLFLAG_LOCKED,
    &smb2_input_limit_ma_value, 0, "PMI8998 input current limit in mA, not measured battery current");

static uint32_t
smb2_mmio(vm_offset_t base, uint32_t offset)
{
    return *(volatile uint32_t *)(base + offset);
}

static void
smb2_charger_init(void)
{
    uint32_t count;

    smb2_core = ml_io_map(SMB2_ARB_CORE_PA, 0x1100);
    smb2_cnfg = ml_io_map(SMB2_ARB_CNFG_PA, 0x1000);
    smb2_observer = ml_io_map(SMB2_ARB_OBSERVER_PA, 0x10000);
    if (!smb2_core || !smb2_cnfg || !smb2_observer ||
        smb2_mmio(smb2_core, 0) != SMB2_ARB_VERSION_5) {
        printf("smb2: PMIC arbiter is unavailable or not version 5; charger status disabled\n");
        return;
    }
    count = smb2_mmio(smb2_core, 4) & 0x7ffu;
    if (count == 0 || count > SMB2_ARB_MAX_CHANNELS)
        count = SMB2_ARB_MAX_CHANNELS;
    for (uint32_t n = 0; n < count; n++) {
        uint32_t map = smb2_mmio(smb2_core, SMB2_ARB_CHANNEL(n));
        uint32_t ppid = (map >> 8) & 0xfffu;
        uint32_t owner = smb2_mmio(smb2_cnfg, SMB2_ARB_OWNER(n)) & 7u;
        if (ppid == SMB2_PPID_CHGR && (smb2_chgr_channel < 0 || owner == 0))
            smb2_chgr_channel = (int)n;
        if (ppid == 0x213 && (smb2_usb_channel < 0 || owner == 0))
            smb2_usb_channel = (int)n;
        if (ppid == SMB2_PPID_MISC && (smb2_misc_channel < 0 || owner == 0))
            smb2_misc_channel = (int)n;
    }
    int channels[3] = { smb2_chgr_channel, smb2_usb_channel, smb2_misc_channel };
    for (unsigned i=0;i<3;i++) {
        if (channels[i]>=0 && (smb2_mmio(smb2_cnfg,SMB2_ARB_OWNER(channels[i]))&7u)==0)
            smb2_write_channels[i]=ml_io_map(0x0c600000UL+0x10000UL*(unsigned)channels[i],0x1000);
    }
    printf("smb2: channels CHGR=%d USB=%d MISC=%d, AP-owned writers %u/%u/%u\n",
        smb2_chgr_channel,smb2_usb_channel,smb2_misc_channel,
        smb2_write_channels[0]!=0,smb2_write_channels[1]!=0,smb2_write_channels[2]!=0);
}

static bool
smb2_read(int channel, uint8_t reg, uint8_t *value)
{
    vm_offset_t observer;
    uint64_t timeout;

    if (channel < 0 || !smb2_observer) return false;
    observer = smb2_observer + 0x80u * (unsigned)channel;
    nanoseconds_to_absolutetime(2000u * NSEC_PER_USEC, &timeout);
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        uint64_t start;
        uint32_t status;

        hakios_spmi_lock();
        start = mach_absolute_time();
        *(volatile uint32_t *)(observer + SMB2_OBS_COMMAND) =
            SMB2_OBS_READ | (uint32_t)reg << 4;
        do {
            status = smb2_mmio(observer, SMB2_OBS_STATUS);
        } while (!(status & SMB2_OBS_DONE) && mach_absolute_time() - start < timeout);
        if ((status & (SMB2_OBS_DONE | SMB2_OBS_ERROR)) == SMB2_OBS_DONE)
            *value = (uint8_t)smb2_mmio(observer, SMB2_OBS_DATA);
        hakios_spmi_unlock();
        if ((status & (SMB2_OBS_DONE | SMB2_OBS_ERROR)) == SMB2_OBS_DONE)
            return true;
        if (!(status & 0x08u)) break; /* only a dropped transfer is retried */
    }
    smb2_read_errors_value++;
    return false;
}

/* Only these three board-matched peripherals can be accessed by the policy. */
static int smb2_index(uint16_t address) {
    switch(address>>8){case 0x10:return 0;case 0x13:return 1;case 0x16:return 2;default:return -1;}
}
static bool smb2_policy_read(void *ctx,uint16_t address,uint8_t *value) {
    (void)ctx;int i=smb2_index(address);int channels[3]={smb2_chgr_channel,smb2_usb_channel,smb2_misc_channel};
    bool ok = i>=0 && smb2_read(channels[i],(uint8_t)address,value);
    if (address == 0x1307)
        smb2_apsd_status_value = ok ? (int)*value : -1;
    if (address == 0x1308)
        smb2_apsd_result_value = ok ? (int)*value : -1;
    return ok;
}
static bool smb2_policy_update(void *ctx,uint16_t address,uint8_t mask,uint8_t bits) {
    uint8_t old,back;int i=smb2_index(address);uint64_t timeout,start;uint32_t status;
    if(i<0||!smb2_write_channels[i]||!smb2_policy_read(ctx,address,&old))return false;
    uint8_t value=(old&~mask)|(bits&mask);
    if(value==old && address!=0x1643)return true;
    vm_offset_t channel=smb2_write_channels[i];
    nanoseconds_to_absolutetime(2000u*NSEC_PER_USEC,&timeout);
    hakios_spmi_lock();
    *(volatile uint32_t *)(channel+0x10)=value;
    __builtin_arm_dsb(0xf);
    *(volatile uint32_t *)(channel+0x00)=(uint32_t)(uint8_t)address<<4;
    start=mach_absolute_time();
    do{status=smb2_mmio(channel,0x08);}while(!(status&1)&&mach_absolute_time()-start<timeout);
    hakios_spmi_unlock();
    smb2_last_write_address=address;
    smb2_last_write_status=(int)status;
    if((status&0x0f)!=1){smb2_write_errors++;return false;}
    /* Watchdog pet and APSD rerun are self-clearing commands. */
    bool ok=address==0x1643 || address==0x1341 || (smb2_policy_read(ctx,address,&back)&&(back&mask)==(value&mask));
    if(!ok)smb2_write_errors++;
    return ok;
}
static struct enchilada_smb2_io smb2_io={NULL,smb2_policy_read,smb2_policy_update};
static void smb2_control_tick(int temperature_mc,int voltage_mv) {
    lck_mtx_lock(&smb2_lck);
    int before=smb2_policy_state;
    smb2_apsd_status_value = -2;
    smb2_apsd_result_value = -2;
    if(smb2_stopping||!smb2_control){
        bool disabled=!smb2_managed||smb2_policy_update(NULL,0x1042,1,0);
        smb2_managed=!disabled;
        smb2_policy_state=disabled?SMB2_POLICY_OFF:SMB2_POLICY_IO;
        smb2_requested_input_ma=0;
    }else{
        smb2_managed=true;
        smb2_policy_state=smb2_enchilada_apply(&smb2_io,temperature_mc,voltage_mv,&smb2_requested_input_ma);
    }
    static unsigned pending_detection;
    if (smb2_retry_detection(&pending_detection, smb2_policy_state, smb2_apsd_status_value)) {
        bool sent = smb2_policy_update(NULL, 0x1341, 1, 1);
        printf("smb2: detection incomplete, APSD retry %s at conservative input limit\n",
               sent ? "requested" : "failed");
    }
    /* Decode only a completed, unambiguous OCP observation. */
    smb2_apsd_is_ocp_value = (smb2_apsd_status_value < 0 ||
        !(smb2_apsd_status_value & 1) || smb2_apsd_result_value < 0) ? -1 :
        (smb2_apsd_result_value == 0x02);
    if(before!=smb2_policy_state)printf("smb2: policy=%d input=%d mA gauge=%d mV/%d mC; writes failed=%d last=%#x status=%#x (actual charge state is reported separately)\n",
        smb2_policy_state,smb2_requested_input_ma,voltage_mv,temperature_mc,
        smb2_write_errors,smb2_last_write_address,smb2_last_write_status);
    lck_mtx_unlock(&smb2_lck);
}
void hakios_enchilada_charger_stop(void) {
    lck_mtx_lock(&smb2_lck);smb2_stopping=true;
    if(smb2_managed&&!smb2_policy_update(NULL,0x1042,1,0))
        printf("smb2: charge disable before kernel return failed; hardware protection remains active\n");
    lck_mtx_unlock(&smb2_lck);
}
SYSCTL_INT(_kern_hakios,OID_AUTO,smb2_control,CTLFLAG_RW|CTLFLAG_LOCKED,&smb2_control,0,"Enable Enchilada SMB2 policy, zero disables");
SYSCTL_INT(_kern_hakios,OID_AUTO,smb2_policy_state,CTLFLAG_RD|CTLFLAG_LOCKED,&smb2_policy_state,0,"Policy result; not proof of positive battery current");
SYSCTL_INT(_kern_hakios,OID_AUTO,smb2_apsd_status,CTLFLAG_RD|CTLFLAG_LOCKED,&smb2_apsd_status_value,0,"Cached APSD status; -2 not sampled, -1 read failed");
SYSCTL_INT(_kern_hakios,OID_AUTO,smb2_apsd_result,CTLFLAG_RD|CTLFLAG_LOCKED,&smb2_apsd_result_value,0,"Cached APSD result; -2 not sampled, -1 read failed");
SYSCTL_INT(_kern_hakios,OID_AUTO,smb2_apsd_is_ocp,CTLFLAG_RD|CTLFLAG_LOCKED,&smb2_apsd_is_ocp_value,0,"Diagnostic OCP observation: -1 unavailable, 0 other, 1 OCP");
SYSCTL_INT(_kern_hakios,OID_AUTO,smb2_requested_input_ma,CTLFLAG_RD|CTLFLAG_LOCKED,&smb2_requested_input_ma,0,"Requested USB input limit");
SYSCTL_INT(_kern_hakios,OID_AUTO,smb2_write_errors,CTLFLAG_RD|CTLFLAG_LOCKED,&smb2_write_errors,0,"Failed charger writes or read-back verification");
SYSCTL_INT(_kern_hakios,OID_AUTO,smb2_last_write_address,CTLFLAG_RD|CTLFLAG_LOCKED,&smb2_last_write_address,0,"Last charger write register");
SYSCTL_INT(_kern_hakios,OID_AUTO,smb2_last_write_status,CTLFLAG_RD|CTLFLAG_LOCKED,&smb2_last_write_status,0,"Last SPMI write completion status");

/* Return a status only when the charger's own registers answered. */
static bool
smb2_charger_status(int *external, int *status)
{
    uint8_t path, charge, aux;
    int online, state;

    if (!smb2_read(smb2_misc_channel, SMB2_REG_POWER_PATH, &path) ||
        !smb2_read(smb2_chgr_channel, SMB2_REG_CHARGE_STATE, &charge))
        return false;
    online = (path & (SMB2_PATH_USB_USED | SMB2_PATH_VALID)) ==
        (SMB2_PATH_USB_USED | SMB2_PATH_VALID);
    state = charge & 7u;
    *external = online;
    *status = !online ? 2 : state <= 4 ? 1 : state <= 6 ? 4 : 3;
    smb2_charge_status_2_value = smb2_read(smb2_chgr_channel,
        SMB2_REG_CHARGE_STATUS_2, &aux) ? aux : -1;
    if (smb2_charge_status_2_value >= 0 &&
        (smb2_charge_status_2_value & (1u << 5)))
        *status = 3; /* battery overvoltage: charger is not charging */
    smb2_charge_enable_value = smb2_read(smb2_chgr_channel,
        SMB2_REG_CHARGE_ENABLE, &aux) ? aux : -1;
    smb2_charge_cfg2_value = smb2_read(smb2_chgr_channel,
        SMB2_REG_CHARGE_CFG2, &aux) ? aux : -1;
    smb2_input_limit_ma_value = smb2_read(smb2_misc_channel,
        SMB2_REG_INPUT_LIMIT, &aux) ? (int)aux * 25 : -1;
    smb2_power_path_value = path;
    smb2_charge_state_value = state;
    smb2_usb_online_value = online;
    if (online != smb2_last_online || *status != smb2_last_status) {
        printf("smb2: USB online=%d charging status=%d (path=%02x state=%u status2=%02x enable=%02x cfg2=%02x icl=%d mA)\n",
            online, *status, path, state,
            smb2_charge_status_2_value < 0 ? 0xffu : (unsigned)smb2_charge_status_2_value,
            smb2_charge_enable_value < 0 ? 0xffu : (unsigned)smb2_charge_enable_value,
            smb2_charge_cfg2_value < 0 ? 0xffu : (unsigned)smb2_charge_cfg2_value,
            smb2_input_limit_ma_value);
        smb2_last_online = online;
        smb2_last_status = *status;
    }
    return true;
}

SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_device_type, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_device_type_value, 0, "TI fuel-gauge DeviceType: 0x0421 bq27411 or 0x0541 bq27541");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_detected, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_detected_value, 0, "1 after a supported TI bq27xxx gauge is identified");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_voltage_mv, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_voltage_mv_value, 0, "fuel-gauge battery voltage in millivolts");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_soc_percent, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_soc_percent_value, 0, "fuel-gauge state of charge, 0..100 percent");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_average_current_ma, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_average_current_ma_value, 0, "signed fuel-gauge average current in milliamps");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_temperature_millic, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_temperature_millic_value, 0, "Temperature() command in millidegrees Celsius, -1 if invalid");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_internal_temperature_millic, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_internal_temperature_millic_value, 0, "InternalTemperature() command in millidegrees Celsius, -1 if unavailable");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_remaining_mah, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_remaining_mah_value, 0, "fuel-gauge remaining capacity in mAh");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_full_charge_mah, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_full_charge_mah_value, 0, "fuel-gauge learned full-charge capacity in mAh");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_design_capacity_mah, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_design_capacity_mah_value, 0, "fuel-gauge design capacity in mAh, -1 if unavailable");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_cycle_count, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_cycle_count_value, 0, "fuel-gauge cycle count, -1 when this gauge does not expose it");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_flags, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_flags_value, 0, "raw 16-bit TI Flags() register");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_battery_present, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_battery_present_value, 0, "BAT_DET flag from the fuel gauge, 1 present, 0 not detected");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_charging_flag, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_charging_flag_value, 0, "raw CHG status flag, not proof that an external charger is attached");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_discharging_flag, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_discharging_flag_value, 0, "raw DSG status flag");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_full_flag, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_full_flag_value, 0, "raw FC full-charge status flag");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_last_error, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_last_error_value, 0, "last GENI I2C or gauge error, zero after a successful sample");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_sample_count, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_sample_count_value, 0, "number of complete fuel-gauge samples");
SYSCTL_INT(_kern_hakios, OID_AUTO, bq27xxx_error_count, CTLFLAG_RD | CTLFLAG_LOCKED,
    &bq27xxx_error_count_value, 0, "number of failed fuel-gauge detection or sample attempts");

static uint32_t
bq27xxx_mmio_read(void *context, uint32_t reg)
{
    return *(volatile uint32_t *)((uintptr_t)context + reg);
}

static void
bq27xxx_mmio_write(void *context, uint32_t reg, uint32_t value)
{
    *(volatile uint32_t *)((uintptr_t)context + reg) = value;
}

static void
bq27xxx_delay_us(void *context __unused, unsigned us)
{
    uint64_t interval = 0;
    nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &interval);
    uint64_t start = mach_absolute_time();
    while (mach_absolute_time() - start < interval) {
        __asm__ volatile("yield" ::: "memory");
    }
}

static uint32_t
bq27xxx_gcc_read(uint32_t offset)
{
    return *(volatile uint32_t *)(bq27xxx_gcc + offset);
}

static void
bq27xxx_gcc_write(uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(bq27xxx_gcc + offset) = value;
}

static bool
bq27xxx_branch_running(uint32_t value)
{
    /* Match the SDM845 voted-branch check used by the Enchilada touch path. */
    return !(value & BQ27XXX_CBCR_CLK_OFF) || (value & BQ27XXX_CBCR_HW_CTL);
}

static uint64_t
bq27xxx_rcg_rate(uint32_t cfg, uint32_t mreg, uint32_t nreg)
{
    const unsigned source = (cfg >> 8) & 7u;
    const unsigned mode = (cfg >> 12) & 3u;
    const unsigned hid = cfg & 0x1fu;
    uint64_t rate;
    uint32_t m, n;

    if (source == 0) {
        rate = BQ27XXX_TCXO_HZ;
    } else if (source == 1) {
        rate = 600000000ULL;
    } else if (source == 6) {
        rate = 300000000ULL;
    } else {
        return 0;
    }

    if (hid) {
        rate = rate * 2u / (hid + 1u);
    }

    if (mode) {
        m = mreg & 0xffffu;
        n = ((~nreg) & 0xffffu) + m;
        if (n) {
            rate = rate * m / n;
        }
    }
    return rate;
}

static int
bq27xxx_find_xo_level(void)
{
    const uint32_t rcg = BQ27XXX_GCC_S2_RCG;
    const uint32_t dfsr = bq27xxx_gcc_read(rcg + BQ27XXX_RCG_DFSR);
    const uint32_t cfg_now = bq27xxx_gcc_read(rcg + 0x04u);

    if (!(dfsr & 1u)) {
        if (((cfg_now >> 12) & 3u) != 0) {
            return -1;
        }
        return bq27xxx_rcg_rate(cfg_now, 0, 0xffffu) == BQ27XXX_TCXO_HZ ? 0 : -1;
    }

    for (unsigned level = 0; level < BQ27XXX_DFS_LEVELS; level++) {
        const uint32_t cfg = bq27xxx_gcc_read(rcg + BQ27XXX_RCG_PERF_CFG(level));
        const uint32_t m = bq27xxx_gcc_read(rcg + BQ27XXX_RCG_PERF_M(level));
        const uint32_t n = bq27xxx_gcc_read(rcg + BQ27XXX_RCG_PERF_N(level));
        if (bq27xxx_rcg_rate(cfg, m, n) == BQ27XXX_TCXO_HZ) {
            return (int)level;
        }
    }
    return -1;
}

static bool
bq27xxx_map_hardware(void)
{
    bq27xxx_gcc = ml_io_map((vm_offset_t)BQ27XXX_GCC_PA, BQ27XXX_GCC_SIZE);
    bq27xxx_wrapper = ml_io_map((vm_offset_t)BQ27XXX_QUP_PA, BQ27XXX_QUP_SIZE);
    bq27xxx_se = ml_io_map((vm_offset_t)BQ27XXX_SE_PA, BQ27XXX_SE_SIZE);
    bq27xxx_sda = ml_io_map((vm_offset_t)(BQ27XXX_TLMM_PA + BQ27XXX_TLMM_NORTH +
        BQ27XXX_GPIO_STRIDE * BQ27XXX_GPIO_SDA), 0x1000u);
    bq27xxx_scl = ml_io_map((vm_offset_t)(BQ27XXX_TLMM_PA + BQ27XXX_TLMM_NORTH +
        BQ27XXX_GPIO_STRIDE * BQ27XXX_GPIO_SCL), 0x1000u);

    if (!bq27xxx_gcc || !bq27xxx_wrapper || !bq27xxx_se ||
        !bq27xxx_sda || !bq27xxx_scl) {
        printf("bq27xxx: MMIO mapping failed (GCC=%lx wrapper=%lx SE=%lx SDA=%lx SCL=%lx)\n",
            (unsigned long)bq27xxx_gcc, (unsigned long)bq27xxx_wrapper,
            (unsigned long)bq27xxx_se, (unsigned long)bq27xxx_sda,
            (unsigned long)bq27xxx_scl);
        return false;
    }

    bq27xxx_i2c.se.ctx = (void *)(uintptr_t)bq27xxx_se;
    bq27xxx_i2c.se.rd = bq27xxx_mmio_read;
    bq27xxx_i2c.se.wr = bq27xxx_mmio_write;
    bq27xxx_i2c.se.delay_us = bq27xxx_delay_us;
    bq27xxx_i2c.wrapper.ctx = (void *)(uintptr_t)bq27xxx_wrapper;
    bq27xxx_i2c.wrapper.rd = bq27xxx_mmio_read;
    bq27xxx_i2c.wrapper.wr = bq27xxx_mmio_write;
    bq27xxx_i2c.poll_limit = BQ27XXX_POLL_LIMIT;
    return true;
}

static bool
bq27xxx_start_controller(void)
{
    int xo_level;

    /* Add only I2C10's clock votes; preserve all other QUP client votes. */
    bq27xxx_gcc_write(BQ27XXX_GCC_VOTE,
        bq27xxx_gcc_read(BQ27XXX_GCC_VOTE) | BQ27XXX_GCC_VOTE_ALL);
    __asm__ volatile("dsb sy" ::: "memory");

    bool clocks_on = false;
    for (unsigned waited = 0; waited < 20000u; waited += 10u) {
        clocks_on = bq27xxx_branch_running(bq27xxx_gcc_read(BQ27XXX_GCC_HALT_M_AHB)) &&
            bq27xxx_branch_running(bq27xxx_gcc_read(BQ27XXX_GCC_HALT_S_AHB)) &&
            !(bq27xxx_gcc_read(BQ27XXX_GCC_HALT_S2) & BQ27XXX_CBCR_CLK_OFF);
        if (clocks_on) {
            break;
        }
        bq27xxx_delay_us(NULL, 10);
    }

    if (!clocks_on) {
        printf("bq27xxx: QUPv3 wrapper 1 / SE2 clocks did not start\n");
        return false;
    }

    /* GPIO55/56 default qup10 pins: 2 mA, no pull, input mode. */
    *(volatile uint32_t *)(bq27xxx_sda + 0) = (BQ27XXX_QUP10_FUNCTION << 2);
    *(volatile uint32_t *)(bq27xxx_scl + 0) = (BQ27XXX_QUP10_FUNCTION << 2);
    __asm__ volatile("dsb sy" ::: "memory");

    xo_level = bq27xxx_find_xo_level();
    if (xo_level < 0) {
        printf("bq27xxx: S2 clock source has no 19.2 MHz DFS level; refusing GENI setup\n");
        return false;
    }

    int rc = geni_i2c_init(&bq27xxx_i2c);
    if (rc != 0) {
        printf("bq27xxx: GENI init failed: %d fw=%08x protocol=%u FIFO=%u width=%u\n",
            rc, bq27xxx_i2c.info.fw_revision, bq27xxx_i2c.info.protocol,
            bq27xxx_i2c.info.tx_fifo_depth, bq27xxx_i2c.info.fifo_width_bits);
        return false;
    }

    rc = geni_i2c_set_clock(&bq27xxx_i2c, (unsigned)xo_level,
        (unsigned)BQ27XXX_TCXO_HZ, BQ27XXX_BUS_HZ);
    if (rc != 0) {
        printf("bq27xxx: GENI clock setup failed: %d at %u Hz\n", rc, BQ27XXX_BUS_HZ);
        return false;
    }

    printf("bq27xxx: I2C10 ready, SE=%08x QUP=%08x XO level=%d bus=%u Hz\n",
        BQ27XXX_SE_PA, BQ27XXX_QUP_PA, xo_level, BQ27XXX_BUS_HZ);
    return true;
}

static int
bq27xxx_read_word(uint8_t reg, uint16_t *value)
{
    uint8_t rx[2] = {0, 0};
    int rc;

    if (!value) {
        return GI2C_ERR_PARAM;
    }

    /* Register pointer followed by repeated-START and two-byte little-endian read. */
    rc = geni_i2c_write_read(&bq27xxx_i2c, BQ27XXX_I2C_ADDR,
        &reg, 1, rx, sizeof(rx));
    if (rc != 0) {
        return rc;
    }

    *value = (uint16_t)rx[0] | ((uint16_t)rx[1] << 8);
    return 0;
}

static int
bq27xxx_detect_chip(void)
{
    const uint8_t command[3] = {
        BQ27XXX_REG_CONTROL,
        (uint8_t)(BQ27XXX_DEVICE_TYPE_CMD & 0xffu),
        (uint8_t)(BQ27XXX_DEVICE_TYPE_CMD >> 8)
    };
    uint16_t device_type = 0;
    int rc = geni_i2c_write(&bq27xxx_i2c, BQ27XXX_I2C_ADDR,
        command, sizeof(command), 1);

    if (rc != 0) {
        return rc;
    }

    rc = bq27xxx_read_word(BQ27XXX_REG_CONTROL, &device_type);
    if (rc != 0) {
        return rc;
    }

    bq27xxx_device_type_value = device_type;
    switch (device_type) {
    case BQ27411_DEVICE_TYPE:
        bq27xxx_map = &bq27411_map;
        break;
    case BQ27541_DEVICE_TYPE:
        bq27xxx_map = &bq27541_map;
        break;
    default:
        printf("bq27xxx: unsupported DeviceType 0x%04x at address 0x%02x\n",
            device_type, BQ27XXX_I2C_ADDR);
        return GI2C_ERR_NODEV;
    }

    bq27xxx_detected_value = 1;
    printf("bq27xxx: detected %s (DeviceType=0x%04x) at 0x%02x\n",
        device_type == BQ27411_DEVICE_TYPE ? "bq27411" : "bq27541",
        device_type, BQ27XXX_I2C_ADDR);
    return 0;
}

static int
bq27xxx_read_optional(uint8_t reg, int *value)
{
    uint16_t raw;
    int rc;

    if (!value) {
        return GI2C_ERR_PARAM;
    }
    if (reg == BQ27XXX_REG_INVALID) {
        *value = -1;
        return 0;
    }

    rc = bq27xxx_read_word(reg, &raw);
    if (rc == 0) {
        *value = raw;
    }
    return rc;
}

static int32_t
bq27xxx_kelvin10_to_millic(uint16_t value)
{
    /* TI temperature registers are expressed in 0.1 kelvin. */
    return (int32_t)value * 100 - 273150;
}

static int
bq27xxx_read_sample(struct bq27xxx_sample *sample)
{
    uint16_t temperature, internal_temperature, current, soc;
    int design_capacity = -1;
    int cycles = -1;
    int internal_temperature_raw = -1;
    int rc;

    if (!sample || !bq27xxx_map) {
        return GI2C_ERR_PARAM;
    }
    bzero(sample, sizeof(*sample));

#define BQ27XXX_READ_REQUIRED(reg, out) do { \
    rc = bq27xxx_read_word((reg), &(out)); \
    if (rc != 0) return rc; \
} while (0)

    BQ27XXX_READ_REQUIRED(bq27xxx_map->temperature, temperature);
    BQ27XXX_READ_REQUIRED(bq27xxx_map->voltage, sample->voltage_mv);
    BQ27XXX_READ_REQUIRED(bq27xxx_map->flags, sample->flags);
    BQ27XXX_READ_REQUIRED(bq27xxx_map->remaining_capacity, sample->remaining_mah);
    BQ27XXX_READ_REQUIRED(bq27xxx_map->full_charge_capacity, sample->full_mah);
    BQ27XXX_READ_REQUIRED(bq27xxx_map->average_current, current);
    BQ27XXX_READ_REQUIRED(bq27xxx_map->state_of_charge, soc);

#undef BQ27XXX_READ_REQUIRED

    rc = bq27xxx_read_optional(bq27xxx_map->internal_temperature, &internal_temperature_raw);
    if (rc == 0 && internal_temperature_raw >= 0) {
        internal_temperature = (uint16_t)internal_temperature_raw;
        sample->internal_temperature_millic = bq27xxx_kelvin10_to_millic(internal_temperature);
        if (sample->internal_temperature_millic < -40000 ||
            sample->internal_temperature_millic > 125000) {
            sample->internal_temperature_millic = -1;
        }
    } else {
        sample->internal_temperature_millic = -1;
    }

    rc = bq27xxx_read_optional(bq27xxx_map->design_capacity, &design_capacity);
    sample->design_mah = rc == 0 && design_capacity >= 0 ? (uint16_t)design_capacity : 0xffffu;

    rc = bq27xxx_read_optional(bq27xxx_map->cycle_count, &cycles);
    sample->cycles = rc == 0 && cycles >= 0 ? (uint16_t)cycles : 0xffffu;

    /* Reject clearly corrupt essential values instead of publishing them as plausible readings. */
    if (sample->voltage_mv < 2000u || sample->voltage_mv > 5000u ||
        soc > 100u || sample->remaining_mah > 20000u ||
        sample->full_mah > 20000u) {
        return GI2C_ERR_IO;
    }

    sample->soc = soc;
    sample->average_current_ma = (int16_t)current;
    sample->temperature_millic = bq27xxx_kelvin10_to_millic(temperature);
    if (sample->temperature_millic < -40000 ||
        sample->temperature_millic > 125000) {
        sample->temperature_millic = -1;
    }
    sample->battery_present = (sample->flags & BQ27XXX_FLAG_BAT_DET) != 0;
    return 0;
}

static void
bq27xxx_publish(const struct bq27xxx_sample *sample)
{
    bq27xxx_voltage_mv_value = sample->voltage_mv;
    bq27xxx_soc_percent_value = sample->soc;
    bq27xxx_average_current_ma_value = sample->average_current_ma;
    bq27xxx_temperature_millic_value = sample->temperature_millic;
    bq27xxx_internal_temperature_millic_value = sample->internal_temperature_millic;
    bq27xxx_remaining_mah_value = sample->remaining_mah;
    bq27xxx_full_charge_mah_value = sample->full_mah;
    bq27xxx_design_capacity_mah_value = sample->design_mah == 0xffffu ? -1 : sample->design_mah;
    bq27xxx_cycle_count_value = sample->cycles == 0xffffu ? -1 : sample->cycles;
    bq27xxx_flags_value = sample->flags;
    bq27xxx_battery_present_value = sample->battery_present;
    bq27xxx_charging_flag_value = (sample->flags & BQ27XXX_FLAG_CHG) != 0;
    bq27xxx_discharging_flag_value = (sample->flags & BQ27XXX_FLAG_DSG) != 0;
    bq27xxx_full_flag_value = (sample->flags & BQ27XXX_FLAG_FC) != 0;
    bq27xxx_sample_count_value++;
    bq27xxx_last_error_value = 0;

    /* The first sample is taken in EARLY_BOOT, before IOKit is ready. Start reporting on the next poll. */
    if (bq27xxx_sample_count_value > 1) {
        struct hakios_battery_state state;
        bzero(&state, sizeof(state));
        state.size = sizeof(state);
        state.percent_hundredths = (int32_t)sample->soc * 100;
        state.voltage_uv = (int32_t)sample->voltage_mv * 1000;
        state.current_ua = (int32_t)sample->average_current_ma * 1000;
        state.temperature_hundredths = sample->temperature_millic == -1 ? -27300 :
            sample->temperature_millic / 10;
        state.present = sample->battery_present;
        /* The gauge's CHG bit is not cable presence. Ask the PMI8998 SMB2. */
        state.external = 0;
        state.status = (sample->flags & BQ27XXX_FLAG_FC) ? 4 : 2;
        (void)smb2_charger_status(&state.external, &state.status);
        /* An active charger state is not proof of net battery charging.
         * Preserve cable presence and full/fault status; report net discharge
         * as not charging. This is IOKit reporting only, after policy runs. */
        if (state.external && state.status == 1 && sample->average_current_ma < 0)
            state.status = 3;
        state.charge_uah = (int32_t)sample->remaining_mah * 1000;
        state.full_uah = (int32_t)sample->full_mah * 1000;
        state.design_uah = sample->design_mah == 0xffffu ? 0 :
            (int32_t)sample->design_mah * 1000;
        state.cycles = sample->cycles == 0xffffu ? 0 : sample->cycles;
        hakios_battery_report(&state);
    }
}

static void
bq27xxx_tick(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
    struct bq27xxx_sample sample;
    int rc;

    if (!bq27xxx_map) {
        rc = bq27xxx_detect_chip();
        if (rc != 0) {
            bq27xxx_last_error_value = rc;
            bq27xxx_error_count_value++;
            if (bq27xxx_error_count_value == 1 ||
                (bq27xxx_error_count_value % 12) == 0) {
                printf("bq27xxx: DeviceType probe failed: %d (errors=%d)\n",
                    rc, bq27xxx_error_count_value);
            }
            goto reschedule;
        }
    }

    rc = bq27xxx_read_sample(&sample);
    if (rc == 0) {
        smb2_control_tick(sample.temperature_millic,sample.voltage_mv);
        bq27xxx_publish(&sample);
        /* Print enough early readings to separate a stationary rounded SOC
         * from a real capacity drop. These are measurements, not charge
         * policy or charger register writes. */
        if (bq27xxx_sample_count_value == 1 ||
            (bq27xxx_sample_count_value <= 36 &&
             (bq27xxx_sample_count_value % 6) == 0) ||
            (bq27xxx_sample_count_value % 12) == 0) {
            printf("bq27xxx: %s SOC=%d%% V=%u mV I=%d mA T=%d mC RM=%u/%u mAh "
                "flags=%04x usb_online=%d charge_state=%d path=%02x icl=%d mA enable=%02x status2=%02x samples=%d errors=%d\n",
                bq27xxx_device_type_value == BQ27411_DEVICE_TYPE ? "bq27411" : "bq27541",
                bq27xxx_soc_percent_value, sample.voltage_mv,
                sample.average_current_ma, sample.temperature_millic,
                sample.remaining_mah, sample.full_mah, sample.flags,
                smb2_usb_online_value, smb2_charge_state_value,
                smb2_power_path_value < 0 ? 0xffu : (unsigned)smb2_power_path_value,
                smb2_input_limit_ma_value,
                smb2_charge_enable_value < 0 ? 0xffu : (unsigned)smb2_charge_enable_value,
                smb2_charge_status_2_value < 0 ? 0xffu : (unsigned)smb2_charge_status_2_value,
                bq27xxx_sample_count_value, bq27xxx_error_count_value);
        }
    } else {
        smb2_control_tick(-1,0); /* no valid temperature: disable managed charging */
        bq27xxx_last_error_value = rc;
        bq27xxx_error_count_value++;
        if (bq27xxx_error_count_value == 1 ||
            (bq27xxx_error_count_value % 12) == 0) {
            printf("bq27xxx: sample failed: %d (errors=%d), retaining last complete sample\n",
                rc, bq27xxx_error_count_value);
        }
    }

reschedule:
    if (bq27xxx_call) {
        uint64_t deadline;
        clock_interval_to_deadline(BQ27XXX_POLL_MS, NSEC_PER_MSEC, &deadline);
        thread_call_enter_delayed(bq27xxx_call, deadline);
    }
}

void
hakios_enchilada_bq27xxx_init(void)
{
    const struct hakios_board *board = hakios_board();
    uint32_t enabled = 0;
    if (!board || !board->name || strcmp(board->name, "enchilada") != 0) return;
    if (!PE_parse_boot_argn("bq27xxx", &enabled, sizeof(enabled)) || enabled == 0) {
        if (!enchilada_switch_on("enchilada_bq27xxx")) {
            printf("bq27xxx: disabled by boot argument bq27xxx=0\n");
            return;
        }
        enabled = 1;
    }

    bzero(&bq27xxx_i2c, sizeof(bq27xxx_i2c));

    printf("bq27xxx: OnePlus 6 I2C10 fuel-gauge monitor, read-only data path\n");
    if (!bq27xxx_map_hardware()) {
        return;
    }
    if (!bq27xxx_start_controller()) {
        return;
    }

    smb2_charger_init();

    bq27xxx_call = thread_call_allocate(bq27xxx_tick, NULL);
    if (!bq27xxx_call) {
        printf("bq27xxx: could not allocate polling call\n");
        return;
    }

    /* Probe and take the first sample now, then continue every five seconds. */
    bq27xxx_tick(NULL, NULL);
}

/* Started by the board driver list only when explicitly requested. */
