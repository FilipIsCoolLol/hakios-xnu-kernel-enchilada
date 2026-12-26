/*
 * HakiOS Enchilada Adreno 630 Alpha 0.9.2, Stage 13.
 *
 * Authenticate metadata derived from the Enchilada's single embedded
 * a630_zap.mbn image. The complete MBN and the PAS metadata buffer are
 * generated into hakios.a630.zap.inc from the pinned OnePlus 6 firmware.
 *
 * This is the signature/header preflight only. It does not place ZAP load
 * segments in reserved memory, call PAS_MEM_SETUP or PAS_AUTH_AND_RESET,
 * start the GMU, power GX, or submit GPU work.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define A630_A092_SCM_VALUE_AND_BUFFER       (2ull | (2ull << 6))
#define A630_A092_PAS_GPU                    13u
#define A630_A092_ELF32_EHDR_SIZE            52u
#define A630_A092_ELF32_PHDR_SIZE            32u
#define A630_A092_MAX_PHDRS                  32u
#define A630_A092_MDT_MAX_SIZE               (64u * 1024u)

#include "hakios.a630.zap.inc"


#if defined(A630_ALPHA092_HOST_TEST)
extern const uint8_t *a630_alpha092_host_image_file(const char *dir,
    const char *name, uint64_t *size, int *disk_out);
extern bool a630_alpha092_host_alloc_contig(uint64_t size, uint64_t *va_out);
extern uint64_t a630_alpha092_host_kvtophys(uint64_t va);
extern void a630_alpha092_host_clean_to_memory(uint64_t va, uint64_t size);
#endif

static uint64_t a630_a092_header_va;
static uint64_t a630_a092_header_pa;
static uint64_t a630_a092_header_size;
static uint64_t a630_a092_header_alloc_size;
static bool a630_a092_attempted;
static bool a630_a092_succeeded;

static uint16_t
 a630_a092_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t
 a630_a092_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
        ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Match the ELF32 MDT layout used by the Qualcomm A630 reference loader. */
static bool
 a630_a092_validate_mdt(const uint8_t *data, uint64_t size,
    uint32_t *program_headers_out, uint32_t *hash_bytes_out)
{
    uint32_t phoff, table_end, hash_bytes = 0u, hash_count = 0u;
    uint32_t first_type, first_offset, first_filesz;
    uint16_t ehsize, phentsize, phnum;
    unsigned i;

    if (data == NULL || size < A630_A092_ELF32_EHDR_SIZE +
        2u * A630_A092_ELF32_PHDR_SIZE) {
        a630_note("a630: Alpha 0.9.2: PAS metadata is missing or truncated\n");
        return false;
    }
    if (size > A630_A092_MDT_MAX_SIZE) {
        a630_note("a630: Alpha 0.9.2: PAS metadata exceeds the configured size limit\n");
        return false;
    }
    if (data[0] != 0x7fu || data[1] != 'E' || data[2] != 'L' ||
        data[3] != 'F' || data[4] != 1u || data[5] != 1u || data[6] != 1u) {
        a630_note("a630: Alpha 0.9.2: PAS metadata is not little-endian ELF32 version 1\n");
        return false;
    }

    ehsize = a630_a092_le16(data + 40);
    phoff = a630_a092_le32(data + 28);
    phentsize = a630_a092_le16(data + 42);
    phnum = a630_a092_le16(data + 44);
    if (ehsize != A630_A092_ELF32_EHDR_SIZE ||
        phoff != A630_A092_ELF32_EHDR_SIZE ||
        phentsize != A630_A092_ELF32_PHDR_SIZE ||
        phnum < 2u || phnum > A630_A092_MAX_PHDRS) {
        a630_note("a630: Alpha 0.9.2: unsupported PAS metadata layout\n");
        return false;
    }

    table_end = phoff + (uint32_t)phnum * phentsize;
    if ((uint64_t)table_end > size) {
        a630_note("a630: Alpha 0.9.2: PAS metadata program-header table exceeds buffer\n");
        return false;
    }

    first_type = a630_a092_le32(data + phoff);
    first_offset = a630_a092_le32(data + phoff + 4u);
    first_filesz = a630_a092_le32(data + phoff + 16u);
    if (first_type == 1u || first_offset != 0u || first_filesz != table_end) {
        a630_note("a630: Alpha 0.9.2: Qualcomm metadata header extent is inconsistent\n");
        return false;
    }

    for (i = 1u; i < (unsigned)phnum; i++) {
        uint32_t ph = phoff + i * (uint32_t)phentsize;
        uint32_t flags = a630_a092_le32(data + ph + 24u);
        if ((flags & 0x07000000u) == 0x02000000u) {
            hash_count++;
            hash_bytes = a630_a092_le32(data + ph + 16u);
        }
    }
    if (hash_count != 1u || hash_bytes == 0u ||
        (uint64_t)table_end + hash_bytes != size) {
        a630_note("a630: Alpha 0.9.2: Qualcomm HASH metadata extent is inconsistent\n");
        return false;
    }

    if (program_headers_out != NULL) {
        *program_headers_out = phnum;
    }
    if (hash_bytes_out != NULL) {
        *hash_bytes_out = hash_bytes;
    }
    return true;
}

static const uint8_t *
a630_a092_find_mdt(uint64_t *size, int *disk_out)
{
#if defined(A630_ALPHA092_HOST_TEST)
    return a630_alpha092_host_image_file("fw", "a630_zap.mdt", size, disk_out);
#else
    if (size != NULL) {
        *size = sizeof(a630_a092_zap_mdt);
    }
    if (disk_out != NULL) {
        *disk_out = -1;
    }
    return a630_a092_zap_mdt;
#endif
}

static bool
 a630_a092_allocate_header_buffer(uint64_t size)
{
    uint64_t alloc_size;

    if (size == 0u || size > A630_A092_MDT_MAX_SIZE) {
        return false;
    }

    alloc_size = (size + PAGE_SIZE - 1u) &
        ~((uint64_t)PAGE_SIZE - 1u);
    a630_a092_header_alloc_size = alloc_size;

#if defined(A630_ALPHA092_HOST_TEST)
    if (!a630_alpha092_host_alloc_contig(
            alloc_size, &a630_a092_header_va)) {
        return false;
    }
    a630_a092_header_pa =
        a630_alpha092_host_kvtophys(a630_a092_header_va);
#else
    vm_offset_t va = 0;

    if (kmem_alloc_contig(
            kernel_map,
            &va,
            (vm_size_t)alloc_size,
            0,
            0,
            0,
            KMA_KOBJECT | KMA_ZERO | KMA_DATA,
            VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
        a630_note("a630: Alpha 0.9.2: contiguous PAS metadata allocation failed\n");
        return false;
    }

    a630_a092_header_va = (uint64_t)va;
    a630_a092_header_pa = kvtophys(va);
#endif

    if (a630_a092_header_va == 0u ||
        a630_a092_header_pa == 0u ||
        (a630_a092_header_pa & ((uint64_t)PAGE_SIZE - 1u)) != 0u) {
        a630_note("a630: Alpha 0.9.2: invalid PAS metadata buffer VA/PA\n");
        return false;
    }

    return true;
}

static void
 a630_a092_clean_header_buffer(void)
{
#if defined(A630_ALPHA092_HOST_TEST)
    a630_alpha092_host_clean_to_memory(
        a630_a092_header_va,
        a630_a092_header_alloc_size);
#else
    a630_a072_clean_to_memory(
        (vm_offset_t)a630_a092_header_va,
        (vm_size_t)a630_a092_header_alloc_size);
#endif
}

static bool
 a630_alpha092_zap_signature_probe(void)
{
    const uint8_t *mdt;
    uint64_t mdt_size = 0;
    uint64_t answer = ~0ull;
    uint32_t phnum = 0, hash_bytes = 0;
    int32_t status;
    bool init_available = false;

    if (a630_a092_attempted) {
        a630_note("a630: Alpha 0.9.2: Stage 13 was already attempted; returning cached result\n");
        return a630_a092_succeeded;
    }
    a630_a092_attempted = true;

    a630_note("a630: Alpha 0.9.2: Stage 13, authenticate embedded Enchilada ZAP metadata\n");
    a630_note("a630: Alpha 0.9.2: single-file MBN embedded; no APFS firmware lookup\n");

    if (a630_a091_scm_how == 0u) {
        a630_note("a630: Alpha 0.9.2: Stage 12 did not record an SCM calling convention\n");
        return false;
    }
    if (!a630_a091_call_available(a630_a091_scm_how,
        A630_A091_SCM_PAS_INIT_IMAGE, &init_available) || !init_available) {
        a630_note("a630: Alpha 0.9.2: TrustZone did not advertise PAS_INIT_IMAGE\n");
        return false;
    }

    mdt = a630_a092_find_mdt(&mdt_size, NULL);
    if (mdt == NULL) {
        a630_note("a630: Alpha 0.9.2: embedded ZAP metadata is unavailable\n");
        return false;
    }
    if (!a630_a092_validate_mdt(mdt, mdt_size, &phnum, &hash_bytes)) {
        return false;
    }

    a630_note("a630: Alpha 0.9.2: embedded Enchilada MBN metadata=%llu bytes, ELF32 PHDRs=%u, HASH=%u bytes\n",
        (unsigned long long)mdt_size, phnum, hash_bytes);

    if (!a630_a092_allocate_header_buffer(mdt_size)) {
        return false;
    }

    memset((void *)(uintptr_t)a630_a092_header_va, 0,
        (size_t)a630_a092_header_alloc_size);
    memcpy((void *)(uintptr_t)a630_a092_header_va, mdt,
        (size_t)mdt_size);

    a630_a092_header_size = mdt_size;
    a630_a092_clean_header_buffer();

    a630_note("a630: Alpha 0.9.2: calling PAS_INIT_IMAGE for GPU PAS 13, MDT PA=%#llx bytes=%llu using SCM ABI %#llx\n",
        (unsigned long long)a630_a092_header_pa,
        (unsigned long long)a630_a092_header_size,
        (unsigned long long)(a630_a091_scm_how & ~A630_A091_SCM_FAST));

    status = a630_a091_scm_call("GPU ZAP metadata signature",
        (a630_a091_scm_how & ~A630_A091_SCM_FAST) | A630_A091_SCM_PAS_INIT_IMAGE,
        A630_A092_SCM_VALUE_AND_BUFFER,
        A630_A092_PAS_GPU,
        a630_a092_header_pa,
        0u,
        &answer);

    if (status != 0 || answer != 0u) {
        a630_note("a630: Alpha 0.9.2: TrustZone rejected ZAP metadata (status=%d answer=%#llx); GMU/GX remain off\n",
            status, (unsigned long long)answer);
        return false;
    }

    a630_a092_succeeded = true;
    a630_note("a630: Alpha 0.9.2: TRUSTZONE ACCEPTED THE ENCHILADA ZAP METADATA SIGNATURE\n");
    a630_note("a630: Stage 13 complete; PAS_INIT_IMAGE accepted metadata only; segment loading, PAS_MEM_SETUP, GMU and GX remain unattempted\n");
    return true;
}

#if defined(A630_ALPHA092_HOST_TEST)
static void
a630_alpha092_host_reset_state(void)
{
    a630_a092_header_va = 0u;
    a630_a092_header_pa = 0u;
    a630_a092_header_size = 0u;
    a630_a092_header_alloc_size = 0u;
    a630_a092_attempted = false;
    a630_a092_succeeded = false;
    a630_a091_scm_how = A630_A091_SCM_FAST | A630_A091_SCM_64 | A630_A091_SCM_SIP;
}
#endif
