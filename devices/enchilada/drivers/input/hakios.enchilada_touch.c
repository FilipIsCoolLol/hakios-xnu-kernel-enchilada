#include <sys/hakios.geni_i2c.h>
// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synaptics RMI4 subset for a 2-D touch sensor: the page description table, F01 (device control) and F12 (2-D sensor) as the
// Linux rmi4 core (rmi_driver.c, rmi_f01.c, rmi_f12.c) and the postmarketOS "quirks for third party touchscreen controllers"
// series use them (studied, no code copied). Transport-independent: the caller supplies byte-register read and write on the
// current page; page selection (register 0xff) is done here. No allocation, no kernel calls. Host-tested by tests/rmi4-test.cpp.
#ifndef RMI4_H
#define RMI4_H
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RMI_PAGE_SELECT 0xff
#define RMI_PDT_START 0xe9              // first PDT entry of a page; entries are 6 bytes, scanned downwards
#define RMI_PDT_END 0x05
#define RMI_PDT_ENTRY 6
#define RMI_MAX_FUNCTIONS 12
#define RMI_MAX_PAGES 4                 // touch controllers keep F01/F12 on page 0; scan stops after an empty page anyway
#define RMI_DESC_ITEMS 32               // packet registers per descriptor kept (F12 uses numbers below 32)
#define RMI_STRUCT_MAX 256              // largest register descriptor structure read
#define RMI_MAX_OBJECTS 10              // contacts reported (F12 Data1 subpackets)
#define RMI_OBJ_BYTES 8                 // F12 Data1: type, x lo/hi, y lo/hi, z, wx, wy

// F01
#define RMI_F01_STATUS_CODE(s) ((s) & 0x0f)
#define RMI_F01_STATUS_BOOTLOADER 0x40
#define RMI_F01_STATUS_UNCONFIGURED 0x80
#define RMI_F01_CTRL0_SLEEP_MASK 0x03
#define RMI_F01_CTRL0_NOSLEEP 0x04
#define RMI_F01_CTRL0_CONFIGURED 0x80
#define RMI_F01_CMD_RESET 0x01
// F12 object types (rmi_f12.c)
#define RMI_F12_OBJ_NONE 0x00
#define RMI_F12_OBJ_FINGER 0x01
#define RMI_F12_OBJ_STYLUS 0x02
#define RMI_F12_OBJ_PALM 0x03
#define RMI_F12_OBJ_UNCLASSIFIED 0x04
#define RMI_F12_OBJ_GLOVED 0x06

#define RMI_ERR_PARAM (-22)
#define RMI_ERR_IO (-5)                 // a malformed descriptor or an out-of-range value
#define RMI_ERR_NODEV (-19)             // F01 or F12 missing
#define RMI_ERR_BOOTLOADER (-16)        // EBUSY: the controller is in its bootloader (no touch firmware running)

struct rmi_bus {
    void *ctx;
    // Read or write len bytes starting at register reg of the current page. Return 0 or a negative error.
    int (*read)(void *ctx, uint8_t reg, uint8_t *buf, size_t len);
    int (*write)(void *ctx, uint8_t reg, const uint8_t *buf, size_t len);
    void (*delay_ms)(void *ctx, unsigned ms);
};

struct rmi_function {
    uint16_t entry;                     // address of its PDT entry
    uint16_t query, command, control, data;   // page-qualified base addresses
    uint8_t number, version, irq_count, irq_pos;
};

struct rmi_reg_item {
    uint8_t reg;                        // packet register number
    uint8_t index;                      // address offset from the function's base (one address per present register)
    uint16_t offset;                    // byte offset in the packet read from the base
    uint32_t size;
    uint64_t subpackets;                // subpacket presence bits 0..63
    uint16_t num_subpackets;
};

struct rmi_reg_desc {
    unsigned count;
    uint32_t struct_size;
    struct rmi_reg_item items[RMI_DESC_ITEMS];
};

enum rmi_pdt_mode {RMI_PDT_SCANNED = 0, RMI_PDT_FALLBACK = 1};

struct rmi_contact {uint8_t id, type, z, wx, wy; uint16_t x, y;};

struct rmi_dev {
    struct rmi_bus bus;
    int page;                           // selected page, -1 unknown
    // PDT
    struct rmi_function fn[RMI_MAX_FUNCTIONS];
    unsigned nfn, irq_count, irq_regs;
    int f01, f12;                       // indexes into fn, -1 missing
    enum rmi_pdt_mode pdt_mode;
    int force_fallback;                 // use the S3706B fixed table without scanning
    uint8_t first_entry[RMI_PDT_ENTRY]; // the raw entry at 0xe9 (clone controllers often leave it empty)
    // F01
    uint8_t status, ctrl0_before, ctrl0, irq_enable;
    char product_id[11];
    uint8_t manufacturer, query1;
    // F12
    uint8_t f12_query0;
    int f12_hardcoded;                  // no register descriptors: the postmarketOS fixed layout
    struct rmi_reg_desc f12_query, f12_control, f12_data;
    uint16_t data1_offset;              // byte offset of Data1 in the packet read from the F12 data base
    uint32_t data1_size, read_size;     // Data1 bytes; bytes read per frame (data1_offset + data1_size)
    unsigned objects;                   // Data1 subpackets
    uint16_t max_x, max_y;              // F12 Control 8 (0 when not reported)
    uint32_t abs_mask;                  // F12's first interrupt bit in the status registers
    uint8_t pkt[RMI_STRUCT_MAX];
    // Diagnostics
    int last_err;
    uint32_t reads, writes, page_writes;
};

void rmi_init(struct rmi_dev *d, const struct rmi_bus *bus);
// Read or write len bytes at a page-qualified address (page = addr >> 8), selecting the page first when it changes.
int rmi_read(struct rmi_dev *d, uint16_t addr, uint8_t *buf, size_t len);
int rmi_write(struct rmi_dev *d, uint16_t addr, const uint8_t *buf, size_t len);
// Scan the PDT (pages 0..RMI_MAX_PAGES-1, stop after an empty page). Functions are known from the PostmarketOS list; duplicates
// and unknown numbers are skipped. When the first entry of page 0 is empty, or force_fallback is set, the S3706B fixed table is
// used instead: 0xe9 F34, 0xe3 F01, 0xdd F12, reading only the four base-address bytes of each entry.
int rmi_scan_pdt(struct rmi_dev *d);
// Pure: one 6-byte PDT entry; returns 0 for an end-of-table marker (function 0x00 or 0xff), 1 otherwise.
int rmi_parse_pdt_entry(const uint8_t *e, uint16_t addr, struct rmi_function *out);
// Pure: a register descriptor from its presence register and structure (rmi_read_register_desc).
int rmi_parse_reg_desc(const uint8_t *presence, size_t presence_len, const uint8_t *structure, size_t structure_len,
                       struct rmi_reg_desc *out);
const struct rmi_reg_item *rmi_desc_item(const struct rmi_reg_desc *desc, unsigned reg);
// Read a register descriptor at addr (size, presence and structure at addr, addr + 1, addr + 2).
int rmi_read_reg_desc(struct rmi_dev *d, uint16_t addr, struct rmi_reg_desc *out);
// F01: status, query 0..1 and the product id (query 11..20 for controllers that garble query 3..).
int rmi_f01_read_info(struct rmi_dev *d);
// F01 software reset (command 1) and the wait after it.
int rmi_f01_reset(struct rmi_dev *d, unsigned wait_ms);
// F01: normal sleep mode, NoSleep (as the enchilada DT asks), Configured; interrupt enable = F12 absolute (and F01 status).
int rmi_f01_configure(struct rmi_dev *d, int nosleep);
// F12: register descriptors (or the hardcoded layout), Data1 geometry, Control 8 axis maxima.
int rmi_f12_probe(struct rmi_dev *d);
// F01 data: device status and the interrupt status registers in one read from the F01 data base (the postmarketOS order: some
// aftermarket controllers mishandle the interrupt request otherwise). irq gets up to 32 status bits.
int rmi_read_irq(struct rmi_dev *d, uint8_t *status, uint32_t *irq);
// Read Data1 and decode it: every object slot that holds a contact (finger, stylus, unclassified, gloved) is returned with its
// slot index as id. Returns the number of contacts or a negative error.
int rmi_f12_read_contacts(struct rmi_dev *d, struct rmi_contact *out, unsigned max);
// Pure: decode objects from a Data1 buffer.
unsigned rmi_f12_decode(const uint8_t *data1, size_t size, unsigned objects, struct rmi_contact *out, unsigned max);

#ifdef __cplusplus
}
#endif
#endif
// SPDX-License-Identifier: BSD-2-Clause-Patent
// enchilada (OnePlus 6, SDM845) touchscreen board facts and the pure helpers around them. Every constant states its source; the
// sources are the mainline sdm845.dtsi / sdm845-oneplus-common.dtsi / sdm845-oneplus-enchilada.dts, gcc-sdm845.c, pinctrl-sdm845.c,
// the downstream enchilada.dts and synaptics_driver_s3320.c (see the touch research notes). Nothing here touches hardware;
// EnchiladaTouchProbe.cpp owns the MMIO. Host-tested by tests/enchilada-touch-board-test.cpp.
#ifndef ENCHILADA_TOUCH_BOARD_H
#define ENCHILADA_TOUCH_BOARD_H
#include <stdint.h>
#include <stddef.h>

// sdm845.dtsi: qupv3_id_1 geniqup@ac0000 (size 0x6000); i2c12 = i2c@a90000 (size 0x4000), interrupts GIC SPI 357 (unused: polled).
#define FTB_QUP_WRAPPER_BASE 0x00ac0000ULL
#define FTB_SE_BASE 0x00a90000ULL
#define FTB_SE_SIZE 0x4000ULL
// sdm845-oneplus-common.dtsi &i2c12 { clock-frequency = <400000>; touchscreen@20 { compatible = "syna,rmi4-s3706b" } }.
#define FTB_I2C_ADDR 0x20
#define FTB_I2C_HZ 400000u
// gcc-sdm845.c (GCC at 0x100000, downstream qcom,gcc@100000).
#define FTB_GCC_BASE 0x00100000ULL
#define FTB_GCC_GPLL0_MODE 0x0                  // gpll0 .offset 0x0; bit 31 = locked (read only here)
#define FTB_GCC_GPLL0_VOTE 0x52000              // gpll0 enable_reg, bit 0 (read only here: the TCXO level needs no PLL)
#define FTB_GCC_VOTE 0x5200c                    // enable_reg of the three QUP wrapper 1 branches below (BRANCH_HALT_VOTED)
#define FTB_VOTE_M_AHB (1u << 20)               // gcc_qupv3_wrap_1_m_ahb_clk, halt 0x1800c
#define FTB_VOTE_S_AHB (1u << 21)               // gcc_qupv3_wrap_1_s_ahb_clk, halt 0x18010, hwcg 0x18010 bit 1
#define FTB_VOTE_S4 (1u << 26)                  // gcc_qupv3_wrap1_s4_clk, halt 0x184d4
#define FTB_VOTE_ALL (FTB_VOTE_M_AHB | FTB_VOTE_S_AHB | FTB_VOTE_S4)
#define FTB_HALT_M_AHB 0x1800c
#define FTB_HALT_S_AHB 0x18010
#define FTB_HALT_S4 0x184d4
#define FTB_CBCR_CLK_OFF (1u << 31)
#define FTB_CBCR_HW_CTL (1u << 1)
// gcc_qupv3_wrap1_s4_clk_src: cmd_rcgr 0x184d8, mnd_width 16, hid_width 5, parent map 0 (0 TCXO, 1 GPLL0, 6 GPLL0 even),
// DFS-managed (clk-rcg2.c: DFSR at +0x14, per-level PERF_CFG +0x1c, M +0x5c, N +0x9c).
#define FTB_S4_RCG 0x184d8
#define FTB_RCG_CMD 0x0
#define FTB_RCG_CFG 0x4
#define FTB_RCG_DFSR 0x14                       // bit 0 DFS enabled
#define FTB_RCG_PERF_CFG(l) (0x1c + 4 * (l))
#define FTB_RCG_PERF_M(l) (0x5c + 4 * (l))
#define FTB_RCG_PERF_N(l) (0x9c + 4 * (l))
#define FTB_DFS_LEVELS 8
#define FTB_TCXO_HZ 19200000u
// TLMM (sdm845.dtsi tlmm: pinctrl@3400000, size 0xc00000, summary interrupt GIC SPI 208; pinctrl-sdm845.c: tiles NORTH 0x500000,
// SOUTH 0x900000, EAST 0x100000; per pin at tile + 0x1000 * gpio: +0 CTL, +4 IO, +8 INTR_CFG, +0xc INTR_STATUS).
#define FTB_TLMM_BASE 0x03400000ULL
#define FTB_TILE_NORTH 0x00500000u
#define FTB_TILE_EAST 0x00100000u
#define FTB_PIN_STRIDE 0x1000u
#define FTB_GPIO_SDA 49                         // PINGROUP(49, NORTH, qup12, ...): function 1
#define FTB_GPIO_SCL 50                         // PINGROUP(50, NORTH, qup12, ...)
#define FTB_GPIO_VIO 88                         // ts_1p8_supply: regulator-fixed, gpio 88 active high (EAST)
#define FTB_GPIO_RST 99                         // syna,reset-gpios = <&tlmm 99 GPIO_ACTIVE_LOW>; ts_default_pins (NORTH)
#define FTB_GPIO_INT 125                        // interrupts-extended = <&tlmm 125 IRQ_TYPE_EDGE_FALLING> (EAST)
#define FTB_FUNC_GPIO 0
#define FTB_FUNC_QUP12 1
#define FTB_TLMM_SUMMARY_INTID (32 + 208)
// CTL fields (pinctrl-sdm845.c PINGROUP): pull 1:0 (0 none, 1 down, 3 up), function 5:2, drive 8:6 ((mA / 2) - 1), OE bit 9.
#define FTB_PULL_NONE 0u
#define FTB_PULL_DOWN 1u
#define FTB_PULL_UP 3u
#define FTB_CTL_OE (1u << 9)
#define FTB_IO_IN (1u << 0)
#define FTB_IO_OUT (1u << 1)
// INTR_CFG fields (pinctrl-msm.c with the sdm845 group bits): enable 0, polarity 1, detection 3:2 (2 = falling), raw status 4,
// target 7:5 (3 = KPSS, the application processor). INTR_STATUS bit 0, acknowledged by writing 0.
#define FTB_INTR_ENABLE (1u << 0)
#define FTB_INTR_POL_HIGH (1u << 1)
#define FTB_INTR_DET_SHIFT 2
#define FTB_INTR_DET_FALLING 2u
#define FTB_INTR_RAW_STATUS (1u << 4)
#define FTB_INTR_TARGET_SHIFT 5
#define FTB_INTR_TARGET_KPSS 3u
// sdm845-oneplus-common.dtsi rmi4: syna,reset-delay-ms = <200>, syna,startup-delay-ms = <200>; synaptics_driver_s3320.c
// tpd_hw_pwron: 10 ms after the 1.8 V enable, reset high 10 ms, low 10 ms, high.
#define FTB_VIO_SETTLE_MS 10
#define FTB_RESET_STEP_MS 10
#define FTB_STARTUP_MS 200
// NativeHidInput (UniXNU drivers/NativeHidInput) normalises published coordinates with sheng's Novatek axis maxima, 30480 x 20320,
// to 0..32767 on each axis. The probe publishes in those units, so the digitizer needs no change: X 0..30479 spans the width of
// the display userland sees (the panel, or the logical size of enchilada-display-logical) and Y 0..20319 its height.
#define FTB_PUBLISH_X 30480
#define FTB_PUBLISH_Y 20320
// Default F12 coordinate range when the controller reports none (the hardcoded clone layout): the 1080 x 2280 panel.
#define FTB_DEFAULT_MAX_X 1080
#define FTB_DEFAULT_MAX_Y 2280

// TLMM offset (from FTB_TLMM_BASE) of a touch pin's CTL register; 0 for a pin this board does not use.
static inline uint32_t ftb_pin_offset(unsigned gpio) {
    switch (gpio) {
    case FTB_GPIO_SDA: case FTB_GPIO_SCL: case FTB_GPIO_RST: return FTB_TILE_NORTH + FTB_PIN_STRIDE * gpio;
    case FTB_GPIO_VIO: case FTB_GPIO_INT: return FTB_TILE_EAST + FTB_PIN_STRIDE * gpio;
    default: return 0;
    }
}
static inline uint32_t ftb_pin_cfg(unsigned func, unsigned drive_ma, unsigned pull, int output) {
    unsigned code = drive_ma >= 2 ? drive_ma / 2 - 1 : 0;
    if (code > 7) code = 7;
    return (pull & 3u) | ((func & 15u) << 2) | (code << 6) | (output ? FTB_CTL_OE : 0);
}
static inline unsigned ftb_pin_func(uint32_t ctl) {return (ctl >> 2) & 15u;}
static inline unsigned ftb_pin_drive_ma(uint32_t ctl) {return (((ctl >> 6) & 7u) + 1) * 2;}
static inline uint32_t ftb_intr_cfg_falling(uint32_t cfg) {
    cfg &= ~((7u << FTB_INTR_TARGET_SHIFT) | (3u << FTB_INTR_DET_SHIFT) | FTB_INTR_POL_HIGH | FTB_INTR_ENABLE);
    return cfg | (FTB_INTR_TARGET_KPSS << FTB_INTR_TARGET_SHIFT) | FTB_INTR_RAW_STATUS | (FTB_INTR_DET_FALLING << FTB_INTR_DET_SHIFT);
}

// A branch is running when CLK_OFF is clear; a branch with hardware clock gating (bit 1) may read CLK_OFF while idle.
static inline int ftb_branch_running(uint32_t cbcr) {return !(cbcr & FTB_CBCR_CLK_OFF) || (cbcr & FTB_CBCR_HW_CTL);}

// Source rates by RCG source select (gcc_parent_map_0); GPLL0 600 MHz, GPLL0 even 300 MHz (the 100 MHz = even / 3 entry).
static inline uint64_t ftb_src_hz(unsigned sel) {return sel == 0 ? FTB_TCXO_HZ : sel == 1 ? 600000000ULL : sel == 6 ? 300000000ULL : 0;}
// Rate of one DFS level (clk-rcg2.c calc_rate: half-integer divider hid, then M/N with N stored as ~(N - M)).
static inline uint64_t ftb_rcg_hz(uint32_t cfg, uint32_t mreg, uint32_t nreg) {
    const unsigned src = (cfg >> 8) & 7, mode = (cfg >> 12) & 3, hid = cfg & 0x1f;
    uint64_t rate = ftb_src_hz(src);
    if (hid) rate = rate * 2 / (hid + 1);
    if (mode) {
        const uint32_t m = mreg & 0xffff, n = ((~nreg) & 0xffff) + m;
        if (n) rate = rate * m / n;
    }
    return rate;
}
// The DFS level the I2C clock tables need (19.2 MHz from TCXO), as geni_se_clk_freq_match(se, 19200000, exact) finds it: the
// first level with exactly that rate. Without DFS (dfsr bit 0 clear) the RCG's current configuration must already be 19.2 MHz,
// and the select is 0. Returns the level or -1.
static inline int ftb_xo_level(uint32_t dfsr, const uint32_t *cfg, const uint32_t *m, const uint32_t *n, unsigned levels,
                               uint32_t cfg_now) {
    if (!(dfsr & 1)) return ftb_rcg_hz(cfg_now, 0, 0xffff) == FTB_TCXO_HZ && !((cfg_now >> 12) & 3) ? 0 : -1;
    for (unsigned l = 0; l < levels; l++) if (ftb_rcg_hz(cfg[l], m[l], n[l]) == FTB_TCXO_HZ) return (int)l;
    return -1;
}

// Panel orientation (enchilada-touch-orient): bit 0 swaps the controller's axes, bit 1 mirrors X, bit 2 mirrors Y (after the swap).
#define FTB_ORIENT_SWAP 1u
#define FTB_ORIENT_MIRROR_X 2u
#define FTB_ORIENT_MIRROR_Y 4u
// The panel: the 1080 x 2280 portrait GOP scanout (sdm845-oneplus-enchilada.dts, the samsung,sofef00 mode).
#define FTB_PANEL_W 1080u
#define FTB_PANEL_H 2280u
struct ftb_map {unsigned max_x, max_y, orient;};
// Controller coordinates (0..max inclusive) to panel pixels (0..FTB_PANEL_W-1, 0..FTB_PANEL_H-1).
static inline void ftb_map_panel(const struct ftb_map *map, unsigned x, unsigned y, unsigned *px, unsigned *py) {
    unsigned mx = map->max_x ? map->max_x : FTB_DEFAULT_MAX_X, my = map->max_y ? map->max_y : FTB_DEFAULT_MAX_Y;
    if (map->orient & FTB_ORIENT_SWAP) {unsigned t = x; x = y; y = t; t = mx; mx = my; my = t;}
    if (x > mx) x = mx;
    if (y > my) y = my;
    unsigned ox = (unsigned)((uint64_t)x * (FTB_PANEL_W - 1) / mx), oy = (unsigned)((uint64_t)y * (FTB_PANEL_H - 1) / my);
    if (map->orient & FTB_ORIENT_MIRROR_X) ox = FTB_PANEL_W - 1 - ox;
    if (map->orient & FTB_ORIENT_MIRROR_Y) oy = FTB_PANEL_H - 1 - oy;
    *px = ox; *py = oy;
}

// What userland sees of the display (a snapshot of NativeLegacyDisplay's enchilada_display_logical, EnchiladaDisplayLogical.h): with
// enchilada-display-logical=<W>x<H> iOS sees W x H and the frames are fitted into the image rectangle of the panel with a black
// letterbox; otherwise (valid 0, or a rectangle that does not fit the panel) the logical display is the panel itself.
struct ftb_view {unsigned valid, logical_w, logical_h, image_x, image_y, image_w, image_h;};
static inline int ftb_view_usable(const struct ftb_view *v) {
    return v->valid && v->logical_w && v->logical_h && v->image_w && v->image_h && v->image_x + v->image_w <= FTB_PANEL_W &&
           v->image_y + v->image_h <= FTB_PANEL_H;
}
static inline unsigned ftb_view_w(const struct ftb_view *v) {return ftb_view_usable(v) ? v->logical_w : FTB_PANEL_W;}
static inline unsigned ftb_view_h(const struct ftb_view *v) {return ftb_view_usable(v) ? v->logical_h : FTB_PANEL_H;}
// Panel pixel to logical pixel. Returns 1 inside the image, 0 in the letterbox; a letterbox point is clamped to the nearest image
// edge first (so a drag that leaves the image, or a swipe that starts on the black bar below it, stays on the screen's edge).
// The arithmetic is the display's (pixel centres: logical = (panel + 0.5) * L / I), so a touch lands on the pixel it covers.
static inline int ftb_panel_to_logical(const struct ftb_view *v, unsigned px, unsigned py, unsigned *lx, unsigned *ly) {
    if (!ftb_view_usable(v)) {
        *lx = px < FTB_PANEL_W ? px : FTB_PANEL_W - 1;
        *ly = py < FTB_PANEL_H ? py : FTB_PANEL_H - 1;
        return px < FTB_PANEL_W && py < FTB_PANEL_H;
    }
    const int inside = px >= v->image_x && py >= v->image_y && px < v->image_x + v->image_w && py < v->image_y + v->image_h;
    unsigned x = px < v->image_x ? 0 : px - v->image_x, y = py < v->image_y ? 0 : py - v->image_y;
    if (x >= v->image_w) x = v->image_w - 1;
    if (y >= v->image_h) y = v->image_h - 1;
    *lx = (unsigned)(((uint64_t)x * 2 + 1) * v->logical_w / ((uint64_t)v->image_w * 2));
    *ly = (unsigned)(((uint64_t)y * 2 + 1) * v->logical_h / ((uint64_t)v->image_h * 2));
    return inside;
}
// Logical pixel to the published units (0..FTB_PUBLISH_X-1 across the logical width, 0..FTB_PUBLISH_Y-1 down its height), which
// NativeHidInput scales to its 0..32767 axes; the event driver then hands backboardd 0..1 of the logical screen.
static inline void ftb_logical_to_published(const struct ftb_view *v, unsigned lx, unsigned ly, int *ox, int *oy) {
    const unsigned w = ftb_view_w(v), h = ftb_view_h(v);
    if (lx >= w) lx = w - 1;
    if (ly >= h) ly = h - 1;
    *ox = w > 1 ? (int)((uint64_t)lx * (FTB_PUBLISH_X - 1) / (w - 1)) : 0;
    *oy = h > 1 ? (int)((uint64_t)ly * (FTB_PUBLISH_Y - 1) / (h - 1)) : 0;
}
// Controller coordinates straight to the published units; returns 1 when the point is on the displayed image.
static inline int ftb_map_point(const struct ftb_map *map, const struct ftb_view *view, unsigned x, unsigned y, int *ox, int *oy) {
    unsigned px, py, lx, ly;
    ftb_map_panel(map, x, y, &px, &py);
    const int inside = ftb_panel_to_logical(view, px, py, &lx, &ly);
    ftb_logical_to_published(view, lx, ly, ox, oy);
    return inside;
}

// RMI register access over the GENI I2C engine: a read is the 1-byte register address, a repeated START, then the data
// (rmi_i2c.c); a write is the register address followed by the data in one message.
struct ftb_rmi_link {struct geni_i2c *i2c; uint8_t addr; int last;};
static inline int ftb_rmi_read(void *ctx, uint8_t reg, uint8_t *buf, size_t len) {
    struct ftb_rmi_link *l = (struct ftb_rmi_link *)ctx;
    return l->last = geni_i2c_write_read(l->i2c, l->addr, &reg, 1, buf, len);
}
static inline int ftb_rmi_write(void *ctx, uint8_t reg, const uint8_t *buf, size_t len) {
    struct ftb_rmi_link *l = (struct ftb_rmi_link *)ctx;
    uint8_t msg[64];
    if (len + 1 > sizeof msg) return l->last = GI2C_ERR_PARAM;
    msg[0] = reg;
    for (size_t i = 0; i < len; i++) msg[1 + i] = buf[i];
    return l->last = geni_i2c_write(l->i2c, l->addr, msg, len + 1, 1);
}
#endif
// SPDX-License-Identifier: BSD-2-Clause-Patent

#define PRESENCE_REGS_MAX 35            // rmi_driver.h RMI_REG_DESC_PRESENCE_REGS_MAX: 3 + 256 bits / 8
#define PRESENCE_BITS 256
#define SUBPACKET_BITS 296

static void zero(void *p, size_t n) {uint8_t *b = (uint8_t *)p; while (n--) *b++ = 0;}
static uint16_t le16(const uint8_t *p) {return (uint16_t)(p[0] | (p[1] << 8));}
static uint32_t le32(const uint8_t *p) {return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);}

void rmi_init(struct rmi_dev *d, const struct rmi_bus *bus) {
    zero(d, sizeof *d);
    d->bus = *bus;
    d->page = -1;
    d->f01 = d->f12 = -1;
}

static int select_page(struct rmi_dev *d, uint16_t addr) {
    const int page = addr >> 8;
    if (page == d->page) return 0;
    const uint8_t p = (uint8_t)page;
    int r = d->bus.write(d->bus.ctx, RMI_PAGE_SELECT, &p, 1);
    d->page_writes++;
    d->page = r ? -1 : page;
    return r;
}

int rmi_read(struct rmi_dev *d, uint16_t addr, uint8_t *buf, size_t len) {
    if (!d || !buf || !len) return RMI_ERR_PARAM;
    int r = select_page(d, addr);
    if (!r) r = d->bus.read(d->bus.ctx, (uint8_t)addr, buf, len);
    d->reads++;
    if (r) {d->page = -1; d->last_err = r;}   // after a failed transfer the controller's page is not trusted
    return r;
}

int rmi_write(struct rmi_dev *d, uint16_t addr, const uint8_t *buf, size_t len) {
    if (!d || !buf || !len) return RMI_ERR_PARAM;
    int r = select_page(d, addr);
    if (!r) r = d->bus.write(d->bus.ctx, (uint8_t)addr, buf, len);
    d->writes++;
    if (r) {d->page = -1; d->last_err = r;}
    return r;
}

static void sleep_ms(struct rmi_dev *d, unsigned ms) {if (d->bus.delay_ms) d->bus.delay_ms(d->bus.ctx, ms);}

int rmi_parse_pdt_entry(const uint8_t *e, uint16_t addr, struct rmi_function *out) {
    if (e[5] == 0x00 || e[5] == 0xff) return 0;   // RMI4_END_OF_PDT
    const uint16_t page = (uint16_t)(addr & 0xff00);
    zero(out, sizeof *out);
    out->entry = addr;
    out->query = (uint16_t)(page + e[0]);
    out->command = (uint16_t)(page + e[1]);
    out->control = (uint16_t)(page + e[2]);
    out->data = (uint16_t)(page + e[3]);
    out->irq_count = e[4] & 0x07;
    out->version = (e[4] >> 5) & 0x03;
    out->number = e[5];
    return 1;
}

// The function numbers the postmarketOS quirk series accepts (rmi_pdt_entry_is_valid); a garbled entry of a clone controller
// is recorded nowhere else.
static int known_function(uint8_t fn) {
    switch (fn) {
    case 0x01: case 0x03: case 0x11: case 0x12: case 0x30: case 0x34: case 0x3a: case 0x54: case 0x55: return 1;
    default: return 0;
    }
}

static void add_function(struct rmi_dev *d, const struct rmi_function *f) {
    for (unsigned i = 0; i < d->nfn; i++) if (d->fn[i].number == f->number) return;   // a duplicate entry
    if (d->nfn >= RMI_MAX_FUNCTIONS) return;
    d->fn[d->nfn] = *f;
    if (f->number == 0x01 && d->f01 < 0) d->f01 = (int)d->nfn;
    if (f->number == 0x12 && d->f12 < 0) d->f12 = (int)d->nfn;
    d->nfn++;
}

// postmarketOS rmi_s3706_fallback_pdt: {function, interrupt count | version << 5} for the entries at 0xe9, 0xe3 and 0xdd.
static const uint8_t s3706_fallback[3][2] = {{0x34, 0x41}, {0x01, 0x01}, {0x12, 0x01}};

static int scan_fallback(struct rmi_dev *d) {
    d->pdt_mode = RMI_PDT_FALLBACK;
    for (unsigned i = 0; i < 3; i++) {
        const uint16_t addr = (uint16_t)(RMI_PDT_START - RMI_PDT_ENTRY * i);
        uint8_t e[RMI_PDT_ENTRY];
        int r = rmi_read(d, addr, e, 4);   // only the four base addresses: the clones do not implement the rest
        if (r) return r;
        e[4] = s3706_fallback[i][1];
        e[5] = s3706_fallback[i][0];
        struct rmi_function f;
        rmi_parse_pdt_entry(e, addr, &f);
        f.irq_pos = (uint8_t)d->irq_count;
        d->irq_count += f.irq_count;
        add_function(d, &f);
    }
    return 0;
}

int rmi_scan_pdt(struct rmi_dev *d) {
    if (!d) return RMI_ERR_PARAM;
    d->nfn = 0; d->irq_count = 0; d->f01 = d->f12 = -1; d->pdt_mode = RMI_PDT_SCANNED;
    int r = rmi_read(d, RMI_PDT_START, d->first_entry, RMI_PDT_ENTRY);
    if (r) return r;
    if (d->force_fallback || d->first_entry[5] == 0x00 || d->first_entry[5] == 0xff) r = scan_fallback(d);
    else {
        // Page 0 only: F01 and F12 live there on these controllers, and every extra page select is one more register a clone
        // may not implement. Interrupt positions count every listed function, known or not, as the Linux core does.
        for (uint16_t addr = RMI_PDT_START; addr >= RMI_PDT_END; addr = (uint16_t)(addr - RMI_PDT_ENTRY)) {
            uint8_t e[RMI_PDT_ENTRY];
            if (addr == RMI_PDT_START) for (unsigned k = 0; k < RMI_PDT_ENTRY; k++) e[k] = d->first_entry[k];
            else if ((r = rmi_read(d, addr, e, RMI_PDT_ENTRY))) return r;
            struct rmi_function f;
            if (!rmi_parse_pdt_entry(e, addr, &f)) break;
            f.irq_pos = (uint8_t)d->irq_count;
            d->irq_count += f.irq_count;
            if (known_function(f.number)) add_function(d, &f);
        }
    }
    if (r) return r;
    d->irq_regs = (d->irq_count + 7) / 8;
    if (d->irq_regs > 4) d->irq_regs = 4;
    if (d->f01 < 0 || d->f12 < 0) return RMI_ERR_NODEV;
    if (d->irq_regs == 0) d->irq_regs = 1;
    const struct rmi_function *f12 = &d->fn[d->f12];
    d->abs_mask = f12->irq_pos < 32 ? 1u << f12->irq_pos : 0;
    return 0;
}

int rmi_parse_reg_desc(const uint8_t *presence, size_t presence_len, const uint8_t *structure, size_t structure_len,
                       struct rmi_reg_desc *out) {
    zero(out, sizeof *out);
    if (!presence || presence_len < 1 || presence_len > PRESENCE_REGS_MAX) return RMI_ERR_IO;
    size_t first;
    if (presence[0] == 0) {
        if (presence_len < 3) return RMI_ERR_IO;
        out->struct_size = le16(&presence[1]);
        first = 3;
    } else {
        out->struct_size = presence[0];
        first = 1;
    }
    // Registers in number order, each item: size (1 byte; 0 = 2-byte size follows; 0 again = 4-byte size follows), then
    // subpacket presence bytes, seven bits each, bit 7 = another byte follows.
    size_t at = 0, available = structure_len < out->struct_size ? structure_len : out->struct_size;
    unsigned index = 0, offset = 0;
    for (size_t i = first; i < presence_len; i++) {
        for (unsigned b = 0; b < 8; b++) {
            if (!(presence[i] & (1u << b))) continue;
            const unsigned reg = (unsigned)(i - first) * 8 + b;
            if (reg >= PRESENCE_BITS) return RMI_ERR_IO;
            if (at >= available) return 0;   // the structure ended: the registers so far are kept (rmi_read_register_desc)
            uint32_t size = structure[at++];
            if (size == 0) {
                if (available - at < 2) return RMI_ERR_IO;
                size = le16(&structure[at]); at += 2;
                if (size == 0) {
                    if (available - at < 4) return RMI_ERR_IO;
                    size = le32(&structure[at]); at += 4;
                }
            }
            uint64_t map = 0;
            unsigned bit = 0, count = 0;
            for (;;) {
                if (at >= available) return RMI_ERR_IO;
                const uint8_t v = structure[at++];
                for (unsigned k = 0; k < 7; k++, bit++) {
                    if (!(v & (1u << k))) continue;
                    if (bit >= SUBPACKET_BITS) return RMI_ERR_IO;
                    if (bit < 64) map |= 1ull << bit;
                    count++;
                }
                if (!(v & 0x80)) break;
            }
            if (size == 0) continue;   // a zero-size register is ignored, and takes no address
            if (out->count < RMI_DESC_ITEMS) {
                struct rmi_reg_item *it = &out->items[out->count++];
                it->reg = (uint8_t)reg;
                it->index = (uint8_t)index;
                it->offset = (uint16_t)(offset > 0xffff ? 0xffff : offset);
                it->size = size;
                it->subpackets = map;
                it->num_subpackets = (uint16_t)count;
            }
            index++;
            offset += size;
        }
    }
    return 0;
}

const struct rmi_reg_item *rmi_desc_item(const struct rmi_reg_desc *desc, unsigned reg) {
    for (unsigned i = 0; i < desc->count; i++) if (desc->items[i].reg == reg) return &desc->items[i];
    return 0;
}

int rmi_read_reg_desc(struct rmi_dev *d, uint16_t addr, struct rmi_reg_desc *out) {
    uint8_t size = 0;
    int r = rmi_read(d, addr, &size, 1);
    if (r) return r;
    if (size < 1 || size > PRESENCE_REGS_MAX) return RMI_ERR_IO;
    uint8_t presence[PRESENCE_REGS_MAX];
    if ((r = rmi_read(d, (uint16_t)(addr + 1), presence, size))) return r;
    uint32_t struct_size = presence[0] ? presence[0] : (size >= 3 ? le16(&presence[1]) : 0);
    if (!struct_size) return RMI_ERR_IO;
    if (struct_size > RMI_STRUCT_MAX) struct_size = RMI_STRUCT_MAX;   // the registers F12 needs come first
    if ((r = rmi_read(d, (uint16_t)(addr + 2), d->pkt, struct_size))) return r;
    return rmi_parse_reg_desc(presence, size, d->pkt, struct_size, out);
}

int rmi_f01_read_info(struct rmi_dev *d) {
    if (!d || d->f01 < 0) return RMI_ERR_NODEV;
    const struct rmi_function *f = &d->fn[d->f01];
    uint8_t q[2];
    int r = rmi_read(d, f->query, q, 2);
    if (r) return r;
    d->manufacturer = q[0];
    d->query1 = q[1];
    uint8_t id[10];
    if ((r = rmi_read(d, (uint16_t)(f->query + 11), id, sizeof id))) return r;
    for (unsigned i = 0; i < 10; i++) d->product_id[i] = (id[i] >= 0x20 && id[i] < 0x7f) ? (char)id[i] : (id[i] ? '?' : 0);
    d->product_id[10] = 0;
    if ((r = rmi_read(d, f->data, &d->status, 1))) return r;
    return (d->status & RMI_F01_STATUS_BOOTLOADER) ? RMI_ERR_BOOTLOADER : 0;
}

int rmi_f01_reset(struct rmi_dev *d, unsigned wait_ms) {
    if (!d || d->f01 < 0) return RMI_ERR_NODEV;
    const uint8_t cmd = RMI_F01_CMD_RESET;
    int r = rmi_write(d, d->fn[d->f01].command, &cmd, 1);
    d->page = -1;   // a reset returns the controller to page 0, but nothing is assumed
    sleep_ms(d, wait_ms);
    return r;
}

int rmi_f01_configure(struct rmi_dev *d, int nosleep) {
    if (!d || d->f01 < 0 || d->f12 < 0) return RMI_ERR_NODEV;
    const struct rmi_function *f = &d->fn[d->f01];
    uint8_t c = 0;
    int r = rmi_read(d, f->control, &c, 1);
    if (r) return r;
    d->ctrl0_before = c;
    c &= (uint8_t)~RMI_F01_CTRL0_SLEEP_MASK;   // normal operation
    if (nosleep) c |= RMI_F01_CTRL0_NOSLEEP;
    c |= RMI_F01_CTRL0_CONFIGURED;             // a later reset of the controller clears it again (status bit 7)
    if ((r = rmi_write(d, f->control, &c, 1))) return r;
    d->ctrl0 = c;
    uint32_t mask = d->abs_mask;
    if (f->irq_count && f->irq_pos < 32) mask |= 1u << f->irq_pos;   // F01's own status interrupt
    uint8_t en[4];
    for (unsigned i = 0; i < d->irq_regs; i++) en[i] = (uint8_t)(mask >> (8 * i));
    if ((r = rmi_write(d, (uint16_t)(f->control + 1), en, d->irq_regs))) return r;
    d->irq_enable = (uint8_t)mask;
    return 0;
}

int rmi_f12_probe(struct rmi_dev *d) {
    if (!d || d->f12 < 0) return RMI_ERR_NODEV;
    const struct rmi_function *f = &d->fn[d->f12];
    int r = rmi_read(d, f->query, &d->f12_query0, 1);
    if (r) return r;
    d->max_x = d->max_y = 0;
    if (!(d->f12_query0 & 1)) {
        // postmarketOS rmi_f12_set_hardcoded_desc: no register descriptors, Data1 at the data base, ten 8-byte objects, and an
        // 88-byte packet read.
        d->f12_hardcoded = 1;
        d->data1_offset = 0;
        d->data1_size = RMI_MAX_OBJECTS * RMI_OBJ_BYTES;
        d->objects = RMI_MAX_OBJECTS;
        d->read_size = 88;
        return 0;
    }
    d->f12_hardcoded = 0;
    uint16_t q = (uint16_t)(f->query + 1);
    if ((r = rmi_read_reg_desc(d, q, &d->f12_query))) return r;
    if ((r = rmi_read_reg_desc(d, (uint16_t)(q + 3), &d->f12_control))) return r;
    if ((r = rmi_read_reg_desc(d, (uint16_t)(q + 6), &d->f12_data))) return r;
    const struct rmi_reg_item *data1 = rmi_desc_item(&d->f12_data, 1);
    if (!data1 || data1->size < RMI_OBJ_BYTES || !data1->num_subpackets) return RMI_ERR_NODEV;
    d->data1_offset = data1->offset;
    d->data1_size = data1->size;
    d->objects = data1->num_subpackets;
    if ((uint32_t)d->data1_offset + d->data1_size > RMI_STRUCT_MAX) return RMI_ERR_IO;
    d->read_size = d->data1_offset + d->data1_size;
    const struct rmi_reg_item *c8 = rmi_desc_item(&d->f12_control, 8);   // sensor tuning: axis maxima in subpacket 0
    if (c8 && (c8->subpackets & 1) && c8->size >= 4 && c8->size <= 15) {
        uint8_t b[15];
        if ((r = rmi_read(d, (uint16_t)(f->control + c8->index), b, c8->size))) return r;
        d->max_x = le16(&b[0]);
        d->max_y = le16(&b[2]);
    }
    return 0;
}

int rmi_read_irq(struct rmi_dev *d, uint8_t *status, uint32_t *irq) {
    if (!d || d->f01 < 0) return RMI_ERR_NODEV;
    uint8_t b[5] = {0};
    int r = rmi_read(d, d->fn[d->f01].data, b, 1 + d->irq_regs);
    if (r) return r;
    uint32_t v = 0;
    for (unsigned i = 0; i < d->irq_regs; i++) v |= (uint32_t)b[1 + i] << (8 * i);
    if (status) *status = b[0];
    if (irq) *irq = v;
    d->status = b[0];
    return 0;
}

unsigned rmi_f12_decode(const uint8_t *data1, size_t size, unsigned objects, struct rmi_contact *out, unsigned max) {
    unsigned n = objects;
    if (n > size / RMI_OBJ_BYTES) n = (unsigned)(size / RMI_OBJ_BYTES);
    unsigned count = 0;
    for (unsigned i = 0; i < n && count < max; i++) {
        const uint8_t *p = data1 + i * RMI_OBJ_BYTES;
        switch (p[0]) {
        case RMI_F12_OBJ_FINGER: case RMI_F12_OBJ_STYLUS: case RMI_F12_OBJ_UNCLASSIFIED: case RMI_F12_OBJ_GLOVED: break;
        default: continue;   // none, palm (not a touch to deliver) or a type this driver does not know
        }
        struct rmi_contact *c = &out[count++];
        c->id = (uint8_t)i;
        c->type = p[0];
        c->x = le16(&p[1]);
        c->y = le16(&p[3]);
        c->z = p[5];
        c->wx = p[6];
        c->wy = p[7];
    }
    return count;
}

int rmi_f12_read_contacts(struct rmi_dev *d, struct rmi_contact *out, unsigned max) {
    if (!d || d->f12 < 0 || !d->read_size) return RMI_ERR_NODEV;
    int r = rmi_read(d, d->fn[d->f12].data, d->pkt, d->read_size);
    if (r) return r;
    return (int)rmi_f12_decode(d->pkt + d->data1_offset, d->data1_size, d->objects, out, max);
}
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
#include <kern/startup.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.input.h>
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
    uint32_t live_ids;
    uint32_t last_x[32];
    uint32_t last_y[32];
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

    info_rc = geni_i2c_read_info(&s->i2c);
    printf("enchilada-touch: QUP version=%08x GENI fw=%08x proto=%u ",
        s->i2c.info.qup_hw_version, s->i2c.info.fw_revision,
        s->i2c.info.protocol);
    printf("IFDIS=%08x HW_PARAM0=%08x FIFO depth=%u width=%u IOS=%08x rc=%d\n",
        s->i2c.info.if_disable, s->i2c.info.hw_param0,
        s->i2c.info.tx_fifo_depth, s->i2c.info.fifo_width_bits,
        touch_mmio_read(s->se, GI2C_IOS), info_rc);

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
    if (!touch_rpmh_enable_ldo28()) {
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
    for (unsigned id = 0; id < 32; id++) {
        const uint32_t bit = 1u << id;
        if (s->live_ids & bit) {
            hakios_touch_post(HAKIOS_TOUCH_UP, id,
                s->last_x[id], s->last_y[id]);
        }
    }
    s->live_ids = 0;
}

static void
touch_publish_contacts(struct enchilada_touch_session *s,
    unsigned count, const struct rmi_contact *contacts)
{
    uint32_t live = 0;
    if (count > RMI_MAX_OBJECTS) {
        count = RMI_MAX_OBJECTS;
    }

    for (unsigned i = 0; i < count; i++) {
        const unsigned id = contacts[i].id;
        if (id >= 32) {
            continue;
        }

        unsigned px, py;
        ftb_map_panel(&s->map, contacts[i].x, contacts[i].y,
            &px, &py);
        const uint32_t x = (uint32_t)((uint64_t)px * 65535u /
            (FTB_PANEL_W - 1u));
        const uint32_t y = (uint32_t)((uint64_t)py * 65535u /
            (FTB_PANEL_H - 1u));
        const uint32_t bit = 1u << id;

        hakios_touch_post((s->live_ids & bit) ? HAKIOS_TOUCH_MOVE :
            HAKIOS_TOUCH_DOWN, id, x, y);
        s->last_x[id] = x;
        s->last_y[id] = y;
        live |= bit;
    }

    const uint32_t lifted = s->live_ids & ~live;
    for (unsigned id = 0; id < 32; id++) {
        if (lifted & (1u << id)) {
            hakios_touch_post(HAKIOS_TOUCH_UP, id,
                s->last_x[id], s->last_y[id]);
        }
    }
    s->live_ids = live;
}

static void
touch_poll_loop(struct enchilada_touch_session *s)
{
    const unsigned period_ms = 1000u / s->opt.rate;
    unsigned failures = 0;
    unsigned summary_ticks = 0;

    printf("enchilada-touch: stage 4, polling at %u Hz, poll_all=%u\n",
        s->opt.rate, s->opt.poll_all);

    for (;;) {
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
                failures = 0;
                printf("enchilada-touch: 20 consecutive poll failures, backing off for 1 s\n");
                touch_sleep_ms(NULL, 1000);
            }
        } else {
            failures = 0;
        }

        if (++summary_ticks >= s->opt.rate) {
            summary_ticks = 0;
            printf("enchilada-touch: polls=%u frames=%u contacts=%u bus_errors=%u backoffs=%u status=%02x last_rc=%d\n",
                s->polls, s->frames, __builtin_popcount(s->live_ids),
                s->bus_errors, s->backoffs, s->last_status,
                s->last_error);
        }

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

    touch_poll_loop(s);
out:
    printf("enchilada-touch: prototype stopped after requested stage %u\n",
        s->opt.steps);
    thread_terminate(current_thread());
}

static void
enchilada_touch_init(void)
{
    static volatile uint32_t started;
    uint32_t enabled = 0;
    uint32_t steps = TOUCH_DEFAULT_STEPS;
    thread_t thread;

    if (!PE_parse_boot_argn("enchilada_touch", &enabled,
        sizeof(enabled)) || enabled == 0) {
        return;
    }
    PE_parse_boot_argn("enchilada_touch_steps", &steps, sizeof(steps));
    if (steps == 0) {
        return;
    }
    if (steps > TOUCH_MAX_STEPS) {
        steps = TOUCH_MAX_STEPS;
    }
    if (!__sync_bool_compare_and_swap(&started, 0u, 1u)) {
        return;
    }

    printf("enchilada-touch: enabled, requested stage %u\n", steps);
    if (kernel_thread_start(enchilada_touch_thread,
        (void *)(uintptr_t)steps, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    } else {
        printf("enchilada-touch: could not start polling thread\n");
    }
}

STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, enchilada_touch_init);
