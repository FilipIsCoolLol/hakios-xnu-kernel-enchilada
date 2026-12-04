/*
 * HakiOS Enchilada Adreno 630, Alpha 0.9.9A, Stage 18A.
 *
 * Read-only display reconnaissance. This code snapshots XNU's Boot_Video
 * handoff and queries the already-initialized Secure Device Tree API. It does
 * not map or access display MMIO, read or write framebuffer pixels, submit GPU
 * work, alter clocks or power domains, touch GPIOs, or send DSI commands.
 *
 * Include after alpha092 and before alpha093. The selector state is shared
 * with Stage 17 so adreno=18A can run the known-good numeric Stage 17
 * prerequisite without passing the string "18A" to PE_parse_boot_argn().
 */
#ifndef HAKIOS_A630_ALPHA099A_INC
#define HAKIOS_A630_ALPHA099A_INC

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifndef __APPLE_API_PRIVATE
#define A630_A099A_DEFINED_PRIVATE_API 1
#define __APPLE_API_PRIVATE 1
#endif
#include <pexpert/device_tree.h>
#ifdef A630_A099A_DEFINED_PRIVATE_API
#undef __APPLE_API_PRIVATE
#undef A630_A099A_DEFINED_PRIVATE_API
#endif

#define A630_A099A_STAGE17_MAX 17u
#define A630_A099A_ARG_BYTES   16u
#define A630_A099A_LOG_CELLS   16u
#define A630_A099A_STRING_MAX  96u
#define A630_A099A_BOOTARGS_MAX 8192u

/* Set by hakios_adreno_init() before the Stage 17 include is entered. */
static bool a630_a099a_argument_parsed;
static bool a630_a099a_stage17_enabled;
static uint32_t a630_a099a_stage17_request;

static uint32_t
 a630_a099a_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
        ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static bool
 a630_a099a_parse_unsigned(const char *text, uint32_t *value)
{
    uint32_t base = 10u;
    uint32_t result = 0u;
    const char *p = text;
    bool digit_seen = false;

    if (p == NULL || value == NULL || *p == '\0') return false;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        base = 16u;
        p += 2;
        if (*p == '\0') return false;
    } else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
        base = 2u;
        p += 2;
        if (*p == '\0') return false;
    } else if (p[0] == '0' && p[1] >= '0' && p[1] <= '9') {
        /* Match base-0 integer boot-argument parsing: a leading zero is octal. */
        base = 8u;
    }
    for (; *p != '\0'; p++) {
        uint32_t digit;
        if (*p >= '0' && *p <= '9') digit = (uint32_t)(*p - '0');
        else if (base == 16u && *p >= 'a' && *p <= 'f') digit = (uint32_t)(*p - 'a') + 10u;
        else if (base == 16u && *p >= 'A' && *p <= 'F') digit = (uint32_t)(*p - 'A') + 10u;
        else return false;
        if (digit >= base || result > (UINT32_MAX - digit) / base) return false;
        result = result * base + digit;
        digit_seen = true;
    }
    if (!digit_seen) return false;
    *value = result;
    return true;
}

/*
 * Preserve numeric adreno=0..N behaviour (requests above 17 are capped at
 * 17, as in Alpha 0.9.7). 18A performs metadata reconnaissance. 18B and 18C
 * retain their blitter tests; 18D draws the apple, 18E animates it, and 18F
 * composes the integrated 2D showcase. 19A is a separately gated real-3D
 * preflight. All use Stage 17 and the Stage 18A metadata probe as prerequisites.
 */
static bool
 a630_a099a_parse_adreno_arg(const char *text, uint32_t *requested,
     bool *stage18a, bool *stage18b, bool *stage18c, bool *stage18d, bool *stage18e, bool *stage18f,
     bool *stage19a)
{
    uint32_t parsed = 0u;
    unsigned int text_length = 0u;

    if (requested == NULL || stage18a == NULL || stage18b == NULL ||
        stage18c == NULL || stage18d == NULL || stage18e == NULL ||
        stage18f == NULL || stage19a == NULL || text == NULL) return false;
    *requested = 0u;
    *stage18a = false;
    *stage18b = false;
    *stage18c = false;
    *stage18d = false;
    *stage18e = false;
    *stage18f = false;
    *stage19a = false;
    a630_a099a_argument_parsed = false;
    a630_a099a_stage17_enabled = false;
    a630_a099a_stage17_request = 0u;
    while (text_length < A630_A099A_ARG_BYTES && text[text_length] != '\0') text_length++;
    if (text_length == A630_A099A_ARG_BYTES) return false;

    if (text_length == 3u && text[0] == '1' && text[1] == '8' &&
        (text[2] == 'A' || text[2] == 'a')) {
        *requested = A630_A099A_STAGE17_MAX;
        *stage18a = true;
    } else if (text_length == 3u && text[0] == '1' && text[1] == '8' &&
        (text[2] == 'B' || text[2] == 'b')) {
        *requested = A630_A099A_STAGE17_MAX;
        *stage18b = true;
    } else if (text_length == 3u && text[0] == '1' && text[1] == '8' &&
        (text[2] == 'C' || text[2] == 'c')) {
        *requested = A630_A099A_STAGE17_MAX;
        *stage18c = true;
    } else if (text_length == 3u && text[0] == '1' && text[1] == '8' &&
        (text[2] == 'D' || text[2] == 'd')) {
        *requested = A630_A099A_STAGE17_MAX;
        *stage18d = true;
    } else if (text_length == 3u && text[0] == '1' && text[1] == '8' &&
        (text[2] == 'E' || text[2] == 'e')) {
        *requested = A630_A099A_STAGE17_MAX;
        *stage18e = true;
    } else if (text_length == 3u && text[0] == '1' && text[1] == '8' &&
        (text[2] == 'F' || text[2] == 'f')) {
        *requested = A630_A099A_STAGE17_MAX;
        *stage18f = true;
    } else if (text_length == 3u && text[0] == '1' && text[1] == '9' &&
        (text[2] == 'A' || text[2] == 'a')) {
        *requested = A630_A099A_STAGE17_MAX;
        *stage19a = true;
    } else {
        if (!a630_a099a_parse_unsigned(text, &parsed)) return false;
        if (parsed > A630_A099A_STAGE17_MAX) parsed = A630_A099A_STAGE17_MAX;
        *requested = parsed;
    }

    a630_a099a_argument_parsed = true;
    a630_a099a_stage17_request = *requested;
    a630_a099a_stage17_enabled = (*requested >= A630_A099A_STAGE17_MAX);
    return true;
}

/*
 * The Alpha 0.9.3/0.9.4/0.9.6/0.9.7 stage entry points each used to parse
 * "adreno" as an integer independently. Once the top-level parser accepts
 * the string selector 18A, every prerequisite must consult the same parsed
 * numeric stage. A missing or invalid shared selector fails closed.
 */
static bool
 a630_a099a_stage_requested(uint32_t minimum)
{
    if (!a630_a099a_argument_parsed) return false;
    if (minimum >= A630_A099A_STAGE17_MAX && !a630_a099a_stage17_enabled) return false;
    return a630_a099a_stage17_request >= minimum;
}

static bool
 a630_a099a_get_property(DTEntry entry, const char *name,
     const void **value, unsigned int *size)
{
    if (entry == NULL || name == NULL || value == NULL || size == NULL) return false;
    *value = NULL;
    *size = 0u;
    return SecureDTGetProperty(entry, name, value, size) == kSuccess;
}

static bool
 a630_a099a_get_u32(DTEntry entry, const char *name, uint32_t *out)
{
    const void *value = NULL;
    unsigned int size = 0u;
    if (out == NULL || !a630_a099a_get_property(entry, name, &value, &size) ||
        value == NULL || size != 4u) return false;
    *out = a630_a099a_be32((const uint8_t *)value);
    return true;
}

/*
 * Read one named token from /chosen/bootargs without ever logging the full
 * command line. Boot arguments can contain serial numbers and other values
 * that are irrelevant to display discovery. Enchilada's vendor tree commonly
 * names the selected panel with msm_drm.dsi_display0=<display-label>:
 */
static bool
 a630_a099a_chosen_bootarg(const char *key, char *out, unsigned int out_size)
{
    DTEntry chosen = NULL;
    const void *value = NULL;
    unsigned int size = 0u;
    const uint8_t *bytes;
    unsigned int offset = 0u, key_size = 0u;

    if (key == NULL || out == NULL || out_size < 2u) return false;
    out[0] = '\0';
    if (SecureDTLookupEntry(NULL, "/chosen", &chosen) != kSuccess || chosen == NULL ||
        !a630_a099a_get_property(chosen, "bootargs", &value, &size) || value == NULL ||
        size == 0u || size > A630_A099A_BOOTARGS_MAX) return false;

    bytes = (const uint8_t *)value;
    while (key[key_size] != '\0') key_size++;
    if (key_size == 0u) return false;

    while (offset < size) {
        unsigned int begin, end, value_begin, value_end, copy_size;
        bool match = true;

        while (offset < size && (bytes[offset] == ' ' || bytes[offset] == '\t' ||
            bytes[offset] == '\r' || bytes[offset] == '\n' || bytes[offset] == '\0')) offset++;
        if (offset >= size) break;
        begin = offset;
        while (offset < size && bytes[offset] != ' ' && bytes[offset] != '\t' &&
            bytes[offset] != '\r' && bytes[offset] != '\n' && bytes[offset] != '\0') offset++;
        end = offset;
        if (end - begin <= key_size || bytes[begin + key_size] != '=') continue;
        for (unsigned int i = 0u; i < key_size; i++) {
            if (bytes[begin + i] != (uint8_t)key[i]) { match = false; break; }
        }
        if (!match) continue;
        value_begin = begin + key_size + 1u;
        value_end = end;
        /* The vendor display selector is followed by a delimiter colon. */
        while (value_end > value_begin && bytes[value_end - 1u] == ':') value_end--;
        copy_size = value_end - value_begin;
        if (copy_size == 0u || copy_size >= out_size) return false;
        for (unsigned int i = 0u; i < copy_size; i++) out[i] = (char)bytes[value_begin + i];
        out[copy_size] = '\0';
        return true;
    }
    return false;
}

static bool
 a630_a099a_log_phandle_link(const char *tag, DTEntry source, const char *property,
     DTEntry target, const char *target_name)
{
    uint32_t source_phandle = 0u, target_phandle = 0u;

    if (!a630_a099a_get_u32(source, property, &source_phandle)) {
        printf("a630: Alpha 0.9.9A: %s.%s phandle reference unavailable\n", tag, property);
        return false;
    }
    if (!a630_a099a_get_u32(target, "phandle", &target_phandle)) {
        printf("a630: Alpha 0.9.9A: %s phandle unavailable; %s reference=%#x\n",
            target_name, tag, source_phandle);
        return false;
    }
    printf("a630: Alpha 0.9.9A: %s.%s=%#x, %s phandle=%#x, match=%s\n",
        tag, property, source_phandle, target_name, target_phandle,
        source_phandle == target_phandle ? "yes" : "no");
    return source_phandle == target_phandle;
}

static void
 a630_a099a_copy_string(const void *value, unsigned int size,
     char out[A630_A099A_STRING_MAX])
{
    const uint8_t *bytes = (const uint8_t *)value;
    unsigned int n = 0u;

    out[0] = '\0';
    if (bytes == NULL || size == 0u) return;
    while (n < size && n < A630_A099A_STRING_MAX - 1u && bytes[n] != 0u) n++;
    for (unsigned int i = 0u; i < n; i++) out[i] = (char)bytes[i];
    out[n] = '\0';
}

static void
 a630_a099a_log_string_property(const char *tag, DTEntry entry, const char *property)
{
    const void *value = NULL;
    unsigned int size = 0u;
    char first[A630_A099A_STRING_MAX];

    if (!a630_a099a_get_property(entry, property, &value, &size) || value == NULL || size == 0u) return;
    a630_a099a_copy_string(value, size, first);
    printf("a630: Alpha 0.9.9A: %s.%s=%s (property bytes=%u)\n", tag, property, first, size);
}

static void
 a630_a099a_log_string_list_property(const char *tag, DTEntry entry, const char *property)
{
    const void *value = NULL;
    unsigned int size = 0u;
    const uint8_t *bytes;
    unsigned int offset = 0u;
    unsigned int count = 0u;

    if (!a630_a099a_get_property(entry, property, &value, &size) || value == NULL || size == 0u) return;
    bytes = (const uint8_t *)value;
    printf("a630: Alpha 0.9.9A: %s.%s=[", tag, property);
    while (offset < size && count < 8u) {
        char item[A630_A099A_STRING_MAX];
        unsigned int end = offset;
        while (end < size && bytes[end] != 0u) end++;
        if (end == offset) break;
        a630_a099a_copy_string(bytes + offset, end - offset, item);
        printf("%s%s", count == 0u ? "" : ",", item);
        count++;
        offset = end + 1u;
    }
    if (offset < size) printf(",...");
    printf("] (property bytes=%u)\n", size);
}

static void
 a630_a099a_log_cell_property(const char *tag, DTEntry entry, const char *property)
{
    const void *value = NULL;
    unsigned int size = 0u;
    const uint8_t *bytes;
    unsigned int count;
    unsigned int shown;

    if (!a630_a099a_get_property(entry, property, &value, &size) || value == NULL) return;
    if ((size & 3u) != 0u) {
        printf("a630: Alpha 0.9.9A: %s.%s malformed property length=%u (not 32-bit cells)\n",
            tag, property, size);
        return;
    }
    bytes = (const uint8_t *)value;
    count = size / 4u;
    shown = count > A630_A099A_LOG_CELLS ? A630_A099A_LOG_CELLS : count;
    printf("a630: Alpha 0.9.9A: %s.%s cells=%u [", tag, property, count);
    for (unsigned int i = 0u; i < shown; i++) {
        printf("%s%#x", i == 0u ? "" : ",", a630_a099a_be32(bytes + i * 4u));
    }
    if (shown < count) printf(",...");
    printf("]\n");
}

static void
 a630_a099a_log_boolean_property(const char *tag, DTEntry entry, const char *property)
{
    const void *value = NULL;
    unsigned int size = 0u;
    if (a630_a099a_get_property(entry, property, &value, &size)) {
        printf("a630: Alpha 0.9.9A: %s.%s=present (property bytes=%u)\n", tag, property, size);
    }
}

static void
 a630_a099a_log_byte_property(const char *tag, DTEntry entry, const char *property)
{
    const void *value = NULL;
    unsigned int size = 0u;
    const uint8_t *bytes;
    unsigned int shown;

    if (!a630_a099a_get_property(entry, property, &value, &size) || value == NULL) return;
    bytes = (const uint8_t *)value;
    shown = size > 16u ? 16u : size;
    printf("a630: Alpha 0.9.9A: %s.%s bytes=%u [", tag, property, size);
    for (unsigned int i = 0u; i < shown; i++) {
        printf("%s%02x", i == 0u ? "" : " ", bytes[i]);
    }
    if (shown < size) printf(" ...");
    printf("]\n");
}

/* Log and decode a reserved-memory child's reg using the live root cell widths. */
static bool
 a630_a099a_log_reserved_reg(const char *tag, DTEntry entry,
     uint64_t *region_base, uint64_t *region_size)
{
    DTEntry root = NULL;
    const void *reg_value = NULL;
    unsigned int reg_size = 0u;
    uint32_t address_cells = 0u, size_cells = 0u;
    uint64_t base, length;
    const uint8_t *cells;
    const uint8_t *size_ptr;

    if (region_base != NULL) *region_base = 0u;
    if (region_size != NULL) *region_size = 0u;
    if (entry == NULL || SecureDTLookupEntry(NULL, "/reserved-memory", &root) != kSuccess || root == NULL) {
        printf("a630: Alpha 0.9.9A: %s: /reserved-memory parent unavailable\n", tag);
        return false;
    }
    if (!a630_a099a_get_u32(root, "#address-cells", &address_cells) ||
        !a630_a099a_get_u32(root, "#size-cells", &size_cells) ||
        address_cells < 1u || address_cells > 2u || size_cells < 1u || size_cells > 2u) {
        printf("a630: Alpha 0.9.9A: %s: unsupported or missing reserved-memory cell widths\n", tag);
        return false;
    }
    if (!a630_a099a_get_property(entry, "reg", &reg_value, &reg_size) || reg_value == NULL ||
        reg_size != (address_cells + size_cells) * 4u) {
        printf("a630: Alpha 0.9.9A: %s: reg property absent or not exactly one range\n", tag);
        a630_a099a_log_cell_property(tag, entry, "reg");
        return false;
    }

    cells = (const uint8_t *)reg_value;
    base = address_cells == 2u ?
        (((uint64_t)a630_a099a_be32(cells) << 32) | a630_a099a_be32(cells + 4u)) :
        (uint64_t)a630_a099a_be32(cells);
    size_ptr = cells + address_cells * 4u;
    length = size_cells == 2u ?
        (((uint64_t)a630_a099a_be32(size_ptr) << 32) | a630_a099a_be32(size_ptr + 4u)) :
        (uint64_t)a630_a099a_be32(size_ptr);

    if (length == 0u || base > UINT64_MAX - length) {
        printf("a630: Alpha 0.9.9A: %s: zero-sized or overflowing reserved range base=%#llx size=%#llx\n",
            tag, (unsigned long long)base, (unsigned long long)length);
        return false;
    }
    if (region_base != NULL) *region_base = base;
    if (region_size != NULL) *region_size = length;
    printf("a630: Alpha 0.9.9A: %s: reserved base=%#llx size=%#llx bytes\n",
        tag, (unsigned long long)base, (unsigned long long)length);
    a630_a099a_log_boolean_property(tag, entry, "no-map");
    return true;
}

static void
 a630_a099a_compare_video_reserved(const PE_Video *video, uint64_t reserved_base,
     uint64_t reserved_size, bool reserved_valid, uint64_t image_bytes, bool image_valid)
{
    uint64_t base, offset, scanout_base, relative;

    if (video == NULL || !reserved_valid || !image_valid || video->v_baseAddr == 0u) return;
    base = (uint64_t)video->v_baseAddr;
    offset = (uint64_t)video->v_offset;
    if (base > UINT64_MAX - offset) {
        printf("a630: Alpha 0.9.9A: Boot_Video base+offset overflows; reserved-range comparison skipped\n");
        return;
    }
    scanout_base = base + offset;
    if (scanout_base < reserved_base || scanout_base - reserved_base > reserved_size) {
        printf("a630: Alpha 0.9.9A: Boot_Video scanout start is outside the continuous-splash reserved region\n");
        return;
    }
    relative = scanout_base - reserved_base;
    if (image_bytes > reserved_size - relative) {
        printf("a630: Alpha 0.9.9A: Boot_Video visible image span exceeds the remaining reserved region\n");
        return;
    }
    printf("a630: Alpha 0.9.9A: Boot_Video visible image span fits within cont_splash_region\n");
    printf("a630: Alpha 0.9.9A: Boot_Video base equals reserved base: %s; offset=%#llx\n",
        base == reserved_base ? "yes" : "no", (unsigned long long)offset);
    if (video->v_length != 0u) {
        if (offset <= (uint64_t)video->v_length &&
            image_bytes <= (uint64_t)video->v_length - offset) {
            printf("a630: Alpha 0.9.9A: Boot_Video v_length also contains offset plus visible image: yes\n");
        } else {
            printf("a630: Alpha 0.9.9A: Boot_Video v_length does not contain offset plus visible image\n");
        }
    } else {
        printf("a630: Alpha 0.9.9A: Boot_Video v_length=0; XNU uses rowbytes x height as visible span\n");
    }
}

/*
 * The display engine uses the Apps SMMU, not the Adreno's internal SMMU.
 * Decode the DPU's <provider-phandle, stream-id, provider-args> tuples and
 * verify the provider phandle against the Apps SMMU node from the same FDT.
 * This is topology metadata only; it does not inspect live SMMU mappings.
 */
static bool
 a630_a099a_log_dpu_iommu_links(DTEntry dpu, DTEntry apps_smmu)
{
    const void *value = NULL;
    unsigned int size = 0u;
    uint32_t smmu_phandle = 0u, iommu_cells = 0u;
    const uint8_t *bytes;
    unsigned int cells, tuple_cells, tuples, matched = 0u;

    if (dpu == NULL || apps_smmu == NULL ||
        !a630_a099a_get_u32(apps_smmu, "phandle", &smmu_phandle) ||
        !a630_a099a_get_u32(apps_smmu, "#iommu-cells", &iommu_cells) ||
        iommu_cells != 2u ||
        !a630_a099a_get_property(dpu, "iommus", &value, &size) ||
        value == NULL || size == 0u || (size & 3u) != 0u) {
        printf("a630: Alpha 0.9.9A: DPU-to-Apps-SMMU provider linkage unavailable, unsupported or malformed\n");
        return false;
    }

    bytes = (const uint8_t *)value;
    cells = size / 4u;
    tuple_cells = 1u + iommu_cells; /* provider phandle plus that provider's declared argument cells */
    if ((cells % tuple_cells) != 0u) {
        printf("a630: Alpha 0.9.9A: DPU iommus has %u cells, not complete %u-cell provider tuples\n",
            cells, tuple_cells);
        return false;
    }
    tuples = cells / tuple_cells;
    printf("a630: Alpha 0.9.9A: Apps SMMU phandle=%#x #iommu-cells=%u; DPU iommus contains %u provider tuples\n",
        smmu_phandle, iommu_cells, tuples);
    for (unsigned int i = 0u; i < tuples; i++) {
        const uint8_t *tuple = bytes + i * tuple_cells * 4u;
        uint32_t provider = a630_a099a_be32(tuple);
        uint32_t stream_id = a630_a099a_be32(tuple + 4u);
        uint32_t provider_arg = a630_a099a_be32(tuple + 8u);
        bool match = provider == smmu_phandle;

        if (match) matched++;
        printf("a630: Alpha 0.9.9A: DPU IOMMU tuple %u provider=%#x stream-id=%#x provider-arg=%#x Apps-SMMU-match=%s\n",
            i, provider, stream_id, provider_arg, match ? "yes" : "no");
    }
    printf("a630: Alpha 0.9.9A: %u/%u DPU IOMMU tuples reference the Apps SMMU node\n",
        matched, tuples);
    printf("a630: Alpha 0.9.9A: DPU IOMMU tuples describe static topology, not active context-bank mappings\n");
    return tuples != 0u && matched == tuples;
}

static void
 a630_a099a_dump_node(const char *tag, DTEntry entry, unsigned int kind)
{
    if (entry == NULL) {
        printf("a630: Alpha 0.9.9A: %s node not found in runtime device tree\n", tag);
        return;
    }
    printf("a630: Alpha 0.9.9A: %s node found (device-tree metadata only)\n", tag);
    a630_a099a_log_string_list_property(tag, entry, "compatible");
    a630_a099a_log_string_property(tag, entry, "status");
    a630_a099a_log_string_property(tag, entry, "label");

    if (kind == 1u) { /* SDM845 SDE/KMS DPU; includes the VBIF range. */
        a630_a099a_log_cell_property(tag, entry, "reg");
        a630_a099a_log_string_list_property(tag, entry, "reg-names");
        a630_a099a_log_cell_property(tag, entry, "clocks");
        a630_a099a_log_string_list_property(tag, entry, "clock-names");
        a630_a099a_log_cell_property(tag, entry, "iommus");
        a630_a099a_log_cell_property(tag, entry, "power-domains");
        a630_a099a_log_cell_property(tag, entry, "sde-vdd-supply");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-off");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-len");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-intf-off");
        a630_a099a_log_string_list_property(tag, entry, "qcom,sde-intf-type");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-intf-size");
        a630_a099a_log_string_list_property(tag, entry, "qcom,sde-sspp-type");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-sspp-off");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-sspp-xin-id");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-ctl-off");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-mixer-off");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-ubwc-version");
        a630_a099a_log_cell_property(tag, entry, "qcom,sde-highest-bank-bit");
        a630_a099a_log_cell_property(tag, entry, "interrupts");
    } else if (kind == 2u) { /* DSI controller. */
        a630_a099a_log_cell_property(tag, entry, "reg");
        a630_a099a_log_string_list_property(tag, entry, "reg-names");
        a630_a099a_log_cell_property(tag, entry, "clocks");
        a630_a099a_log_string_list_property(tag, entry, "clock-names");
        a630_a099a_log_cell_property(tag, entry, "interrupts");
        a630_a099a_log_cell_property(tag, entry, "vdda-1p2-supply");
    } else if (kind == 3u) { /* DSI PHY. */
        a630_a099a_log_cell_property(tag, entry, "reg");
        a630_a099a_log_string_list_property(tag, entry, "reg-names");
        a630_a099a_log_cell_property(tag, entry, "clocks");
        a630_a099a_log_string_list_property(tag, entry, "clock-names");
        a630_a099a_log_cell_property(tag, entry, "gdsc-supply");
        a630_a099a_log_cell_property(tag, entry, "vdda-0p9-supply");
    } else if (kind == 4u) { /* DSI connector binding; the active one is not inferred. */
        a630_a099a_log_string_property(tag, entry, "qcom,display-type");
        a630_a099a_log_cell_property(tag, entry, "qcom,dsi-ctrl");
        a630_a099a_log_cell_property(tag, entry, "qcom,dsi-phy");
        a630_a099a_log_cell_property(tag, entry, "qcom,dsi-panel");
        a630_a099a_log_cell_property(tag, entry, "clocks");
        a630_a099a_log_string_list_property(tag, entry, "clock-names");
    } else if (kind == 6u) { /* Apps SMMU provider; static topology only. */
        a630_a099a_log_cell_property(tag, entry, "reg");
        a630_a099a_log_string_list_property(tag, entry, "reg-names");
        a630_a099a_log_cell_property(tag, entry, "#iommu-cells");
        a630_a099a_log_cell_property(tag, entry, "#global-interrupts");
        a630_a099a_log_cell_property(tag, entry, "phandle");
        a630_a099a_log_boolean_property(tag, entry, "qcom,skip-init");
        a630_a099a_log_boolean_property(tag, entry, "qcom,use-3-lvl-tables");
        a630_a099a_log_boolean_property(tag, entry, "qcom,disable-atos");
        a630_a099a_log_cell_property(tag, entry, "qcom,actlr");
    } else if (kind == 5u) { /* Panel mode definition; static metadata only. */
        a630_a099a_log_string_property(tag, entry, "qcom,mdss-dsi-panel-name");
        a630_a099a_log_string_property(tag, entry, "qcom,mdss-dsi-panel-type");
        a630_a099a_log_string_property(tag, entry, "qcom,mdss-dsi-traffic-mode");
        a630_a099a_log_cell_property(tag, entry, "qcom,mdss-dsi-bpp");
        a630_a099a_log_cell_property(tag, entry, "qcom,mdss-dsi-panel-framerate");
        a630_a099a_log_cell_property(tag, entry, "qcom,mdss-dsi-panel-phy-timings");
        a630_a099a_log_boolean_property(tag, entry, "qcom,mdss-dsi-lane-0-state");
        a630_a099a_log_boolean_property(tag, entry, "qcom,mdss-dsi-lane-1-state");
        a630_a099a_log_boolean_property(tag, entry, "qcom,mdss-dsi-lane-2-state");
        a630_a099a_log_boolean_property(tag, entry, "qcom,mdss-dsi-lane-3-state");
        a630_a099a_log_boolean_property(tag, entry, "qcom,mdss-dsi-te-using-te-pin");
        DTEntry timing = NULL;
        if (SecureDTLookupEntry(entry, "qcom,mdss-dsi-display-timings/timing@0", &timing) == kSuccess && timing != NULL) {
            printf("a630: Alpha 0.9.9A: %s timing@0 found (static FDT mode definition, not active-state proof)\n", tag);
            a630_a099a_log_cell_property(tag, timing, "qcom,mdss-dsi-panel-framerate");
            a630_a099a_log_cell_property(tag, timing, "qcom,mdss-dsi-panel-width");
            a630_a099a_log_cell_property(tag, timing, "qcom,mdss-dsi-panel-height");
            a630_a099a_log_cell_property(tag, timing, "qcom,mdss-dsi-h-front-porch");
            a630_a099a_log_cell_property(tag, timing, "qcom,mdss-dsi-h-back-porch");
            a630_a099a_log_cell_property(tag, timing, "qcom,mdss-dsi-h-pulse-width");
            a630_a099a_log_cell_property(tag, timing, "qcom,mdss-dsi-v-front-porch");
            a630_a099a_log_cell_property(tag, timing, "qcom,mdss-dsi-v-back-porch");
            a630_a099a_log_cell_property(tag, timing, "qcom,mdss-dsi-v-pulse-width");
            a630_a099a_log_byte_property(tag, timing, "qcom,mdss-dsi-panel-phy-timings");
        } else {
            printf("a630: Alpha 0.9.9A: %s timing@0 child unavailable in runtime FDT\n", tag);
        }
    }
}

static void
 a630_a099a_display_tree_probe(const PE_Video *video, bool video_valid,
     uint64_t image_bytes, bool image_valid)
{
    DTEntry entry = NULL, root = NULL, dpu = NULL, dsi0 = NULL, phy0 = NULL;
    DTEntry active_connector = NULL, panel_cmd = NULL, panel_video = NULL;
    DTEntry apps_smmu = NULL;
    const void *value = NULL;
    unsigned int size = 0u;
    uint64_t reserved_base = 0u, reserved_size = 0u;
    uint32_t connector_panel_phandle = 0u;
    bool reserved_valid = false, active_connector_found = false;
    char format[A630_A099A_STRING_MAX];
    char active_display[A630_A099A_STRING_MAX] = { 0 };

    if (PE_state.deviceTreeHead == NULL || PE_state.deviceTreeSize == 0u) {
        printf("a630: Alpha 0.9.9A: runtime device tree pointer/length unavailable\n");
        return;
    }
    printf("a630: Alpha 0.9.9A: runtime FDT present pointer=%#llx size=%#llx\n",
        (unsigned long long)(uintptr_t)PE_state.deviceTreeHead,
        (unsigned long long)PE_state.deviceTreeSize);
    if (SecureDTFindEntry("name", "device-tree", &root) == kSuccess && root != NULL) {
        a630_a099a_log_string_property("FDT root", root, "model");
        a630_a099a_log_string_list_property("FDT root", root, "compatible");
    } else {
        printf("a630: Alpha 0.9.9A: FDT root identity node not found\n");
    }

    /* The vendor Enchilada DT uses a reserved splash carveout, not simple-framebuffer. */
    entry = NULL;
    if (SecureDTFindEntry("label", "cont_splash_region", &entry) == kSuccess && entry != NULL) {
        printf("a630: Alpha 0.9.9A: vendor continuous-splash reservation found\n");
        a630_a099a_log_cell_property("cont_splash_region", entry, "reg");
        reserved_valid = a630_a099a_log_reserved_reg("cont_splash_region", entry,
            &reserved_base, &reserved_size);
    } else {
        printf("a630: Alpha 0.9.9A: label=cont_splash_region not found in runtime FDT\n");
    }
    a630_a099a_compare_video_reserved(video, reserved_base, reserved_size,
        reserved_valid && video_valid, image_bytes, image_valid);

    /* A mainline-style node is optional; the supplied Enchilada vendor tree does not use it. */
    entry = NULL;
    if (SecureDTFindEntry("compatible", "simple-framebuffer", &entry) == kSuccess && entry != NULL) {
        printf("a630: Alpha 0.9.9A: optional simple-framebuffer node found\n");
        a630_a099a_log_cell_property("simple-framebuffer", entry, "reg");
        if (a630_a099a_get_property(entry, "format", &value, &size) && value != NULL) {
            a630_a099a_copy_string(value, size, format);
            printf("a630: Alpha 0.9.9A: simple-framebuffer.format=%s\n", format);
        }
        a630_a099a_log_cell_property("simple-framebuffer", entry, "width");
        a630_a099a_log_cell_property("simple-framebuffer", entry, "height");
        a630_a099a_log_cell_property("simple-framebuffer", entry, "stride");
    } else {
        printf("a630: Alpha 0.9.9A: simple-framebuffer compatible not present (expected for the supplied vendor DT)\n");
    }

    if (SecureDTFindEntry("compatible", "qcom,sde-kms", &dpu) != kSuccess) dpu = NULL;
    a630_a099a_dump_node("SDM845 SDE/KMS DPU", dpu, 1u);

    if (SecureDTFindEntry("compatible", "qcom,qsmmu-v500", &apps_smmu) != kSuccess) apps_smmu = NULL;
    a630_a099a_dump_node("Apps SMMU (qcom,qsmmu-v500)", apps_smmu, 6u);
    a630_a099a_log_dpu_iommu_links(dpu, apps_smmu);

    if (SecureDTFindEntry("label", "dsi-ctrl-0", &dsi0) != kSuccess) dsi0 = NULL;
    a630_a099a_dump_node("DSI0 controller", dsi0, 2u);

    if (SecureDTFindEntry("label", "dsi-phy-0", &phy0) != kSuccess) phy0 = NULL;
    a630_a099a_dump_node("DSI0 PHY", phy0, 3u);

    /*
     * Do not assume the first qcom,dsi-display node is active: this vendor FDT
     * contains many alternative panel configurations. Use only the selected
     * display label from /chosen/bootargs, then verify its phandle links.
     * The whole bootargs property is intentionally never printed.
     */
    if (a630_a099a_chosen_bootarg("msm_drm.dsi_display0", active_display, sizeof(active_display))) {
        printf("a630: Alpha 0.9.9A: /chosen/bootargs selected display label=%s\n", active_display);
        if (SecureDTFindEntry("label", active_display, &active_connector) == kSuccess && active_connector != NULL) {
            active_connector_found = true;
            a630_a099a_dump_node("bootargs-selected primary DSI connector", active_connector, 4u);
            if (dsi0 != NULL) (void)a630_a099a_log_phandle_link("selected connector", active_connector,
                "qcom,dsi-ctrl", dsi0, "DSI0 controller");
            if (phy0 != NULL) (void)a630_a099a_log_phandle_link("selected connector", active_connector,
                "qcom,dsi-phy", phy0, "DSI0 PHY");
            if (a630_a099a_get_u32(active_connector, "qcom,dsi-panel", &connector_panel_phandle)) {
                printf("a630: Alpha 0.9.9A: selected connector qcom,dsi-panel phandle=%#x\n",
                    connector_panel_phandle);
            } else {
                printf("a630: Alpha 0.9.9A: selected connector qcom,dsi-panel reference unavailable\n");
            }
        } else {
            printf("a630: Alpha 0.9.9A: bootargs-selected display label not found in runtime FDT\n");
        }
    } else {
        printf("a630: Alpha 0.9.9A: /chosen/bootargs has no msm_drm.dsi_display0 selector\n");
    }

    if (SecureDTFindEntry("qcom,mdss-dsi-panel-name", "samsung sofef00_m cmd mode dsi panel", &panel_cmd) != kSuccess) panel_cmd = NULL;
    if (SecureDTFindEntry("qcom,mdss-dsi-panel-name", "samsung sofef00_m video mode dsi panel", &panel_video) != kSuccess) panel_video = NULL;

    if (panel_cmd != NULL) {
        uint32_t panel_phandle = 0u;
        (void)a630_a099a_get_u32(panel_cmd, "phandle", &panel_phandle);
        printf("a630: Alpha 0.9.9A: SOFEF00 command-mode panel profile phandle=%#x selected=%s\n",
            panel_phandle, active_connector_found && panel_phandle == connector_panel_phandle ? "yes" : "no");
        a630_a099a_dump_node("Samsung SOFEF00 command-mode panel profile", panel_cmd, 5u);
    } else {
        printf("a630: Alpha 0.9.9A: SOFEF00 command-mode panel profile not found\n");
    }
    if (panel_video != NULL) {
        uint32_t panel_phandle = 0u;
        (void)a630_a099a_get_u32(panel_video, "phandle", &panel_phandle);
        printf("a630: Alpha 0.9.9A: SOFEF00 video-mode panel profile phandle=%#x selected=%s\n",
            panel_phandle, active_connector_found && panel_phandle == connector_panel_phandle ? "yes" : "no");
        a630_a099a_dump_node("Samsung SOFEF00 video-mode panel profile", panel_video, 5u);
    } else {
        printf("a630: Alpha 0.9.9A: SOFEF00 video-mode panel profile not found\n");
    }
    if (!active_connector_found) {
        printf("a630: Alpha 0.9.9A: active DSI connector/panel is not proven by bootargs-to-phandle linkage\n");
    }
    printf("a630: Alpha 0.9.9A: connector and panel metadata describes boot configuration, not live DPU scanout state\n");
}

static void
 a630_a099a_stage18a(void)
{
    PE_Video video = { 0 };
    int video_status;
    bool video_valid = false;
    bool image_valid = false;
    uint64_t image_bytes = 0u;
    uint64_t minimum_row_bytes = 0u;
    char pixel_format[A630_A099A_STRING_MAX] = { 0 };

    printf("a630: Enchilada Adreno 630 Alpha 0.9.9A, Stage 18A display reconnaissance\n");
    printf("a630: Stage 18A probe is metadata-only: no display MMIO, framebuffer-pixel, GPU, DSI, GPIO, clock or power writes\n");

    /* The structure initializer gives PE_current_console a clean destination. */
    video_status = PE_current_console(&video);
    if (video_status == 0) {
        video_valid = true;
        pixel_format[0] = '\0';
        for (unsigned int i = 0u; i < sizeof(video.v_pixelFormat) &&
            i + 1u < sizeof(pixel_format) && video.v_pixelFormat[i] != '\0'; i++) {
            pixel_format[i] = video.v_pixelFormat[i];
        }
        printf("a630: Alpha 0.9.9A: XNU PE_Video base=%#lx width=%lu height=%lu rowbytes=%lu depth=%lu display=%lu\n",
            (unsigned long)video.v_baseAddr, (unsigned long)video.v_width,
            (unsigned long)video.v_height, (unsigned long)video.v_rowBytes,
            (unsigned long)video.v_depth, (unsigned long)video.v_display);
        printf("a630: Alpha 0.9.9A: XNU pixel-format-model=%s offset=%lu length=%lu rotation=%u scale=%u\n",
            pixel_format, (unsigned long)video.v_offset, (unsigned long)video.v_length,
            (unsigned int)video.v_rotate, (unsigned int)video.v_scale);
        printf("a630: Alpha 0.9.9A: XNU ARM PE_init assigns the pixel-format model; it is not display-hardware readback\n");
        printf("a630: Alpha 0.9.9A: stock ARM PE_init copies Boot_Video fields; v_offset and v_length begin at zero\n");

        if (video.v_width != 0u && video.v_height != 0u && video.v_rowBytes != 0u &&
            (uint64_t)video.v_rowBytes <= UINT64_MAX / (uint64_t)video.v_height) {
            image_bytes = (uint64_t)video.v_rowBytes * (uint64_t)video.v_height;
            image_valid = true;
            printf("a630: Alpha 0.9.9A: visible image span=rowbytes x height=%llu bytes\n",
                (unsigned long long)image_bytes);
            if (video.v_length != 0u &&
                ((uint64_t)video.v_offset > (uint64_t)video.v_length ||
                image_bytes > (uint64_t)video.v_length - (uint64_t)video.v_offset)) {
                printf("a630: Alpha 0.9.9A: Boot_Video length does not contain offset plus visible image span\n");
                image_valid = false;
            }
            if (video.v_depth == 0u) {
                printf("a630: Alpha 0.9.9A: Boot_Video depth is zero; pixel layout needs separate confirmation\n");
            } else if ((uint64_t)video.v_width > UINT64_MAX / (uint64_t)video.v_depth) {
                printf("a630: Alpha 0.9.9A: width x depth overflows 64-bit arithmetic; row-layout check skipped\n");
                image_valid = false;
            } else {
                uint64_t row_bits = (uint64_t)video.v_width * (uint64_t)video.v_depth;
                minimum_row_bytes = row_bits / 8u + ((row_bits & 7u) != 0u ? 1u : 0u);
                if ((uint64_t)video.v_rowBytes < minimum_row_bytes) {
                    printf("a630: Alpha 0.9.9A: Boot_Video rowbytes=%lu is smaller than the minimum %llu bytes implied by width/depth\n",
                        (unsigned long)video.v_rowBytes, (unsigned long long)minimum_row_bytes);
                    image_valid = false;
                } else {
                    printf("a630: Alpha 0.9.9A: minimum row bytes from width/depth=%llu; stride padding=%llu bytes\n",
                        (unsigned long long)minimum_row_bytes,
                        (unsigned long long)((uint64_t)video.v_rowBytes - minimum_row_bytes));
                }
            }
            if (video.v_baseAddr == 0u) {
                printf("a630: Alpha 0.9.9A: Boot_Video base is zero; no physical range comparison possible\n");
            } else if ((uint64_t)video.v_baseAddr > UINT64_MAX - (uint64_t)video.v_offset ||
                (uint64_t)video.v_baseAddr + (uint64_t)video.v_offset > UINT64_MAX - image_bytes) {
                printf("a630: Alpha 0.9.9A: Boot_Video base+offset+visible-span overflows 64-bit arithmetic\n");
                image_valid = false;
            }
        } else {
            printf("a630: Alpha 0.9.9A: Boot_Video geometry missing or rowbytes x height overflows 64-bit arithmetic\n");
        }
    } else {
        printf("a630: Alpha 0.9.9A: PE_current_console returned %d; boot video snapshot unavailable\n", video_status);
    }

    if (PE_state.deviceTreeHead == NULL || PE_state.deviceTreeSize == 0u) {
        printf("a630: Alpha 0.9.9A: runtime device tree pointer/length unavailable\n");
    } else {
        a630_a099a_display_tree_probe(&video, video_valid, image_bytes, image_valid);
    }

    printf("a630: Alpha 0.9.9A: Stage 18A probe did not read or write framebuffer pixel data; normal XNU console activity is separate\n");
    printf("a630: Alpha 0.9.9A: no DPU/DSI live register state was sampled; no MMIO map or register access was attempted\n");
    printf("a630: Stage 18A metadata reconnaissance complete; hardware scanout enable/status remains unverified\n");
    printf("a630: Stage 18B rendering remains disabled\n");
}

#endif /* HAKIOS_A630_ALPHA099A_INC */
