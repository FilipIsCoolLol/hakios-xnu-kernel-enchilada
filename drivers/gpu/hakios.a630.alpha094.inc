/*
 * HakiOS Enchilada Adreno 630, Alpha 0.9.4, Stage 15.
 *
 * Stage 15 is a minimal, fail-closed legacy HFI transport probe:
 *   15A: validate the Alpha 0.9.3 17-slot descriptor table and 3 active queues.
 *   15B: start HFI queues and poll HFI_CTRL_STATUS bit 0.
 *   15C: send HFI v1 INIT and FW_VERSION, validating legacy ACKs and sequence IDs.
 *
 * This patch deliberately does not issue BOOT_SLUMBER/GPU_SET OOB requests,
 * perform GX/MX rail votes, enable SPTPRAC, send PERF_TABLE/BW_TABLE/TEST,
 * load ZAP/SQE, or power GX. The full legacy A630 sequence normally has
 * Enchilada-specific RPMh and rail-vote prerequisites that have not yet been
 * independently validated. A failed probe is reported, not guessed around.
 *
 * Include this file after hakios.a630.alpha093.inc. It uses that module's
 * validated GMU mappings, HFI allocation, queue layout and MMIO helpers.
 */
#ifndef HAKIOS_A630_ALPHA094_INC
#define HAKIOS_A630_ALPHA094_INC

#define A630_A094_HFI_RING_WORDS        1024u
#define A630_A094_HFI_RING_BYTES        4096u
#define A630_A094_HFI_CMD_QUEUE         0u
#define A630_A094_HFI_RSP_QUEUE         1u
#define A630_A094_HFI_DEBUG_QUEUE       2u
#define A630_A094_HFI_MSG_INIT           0u
#define A630_A094_HFI_MSG_FW_VERSION     1u
#define A630_A094_HFI_MSG_ERROR          100u
#define A630_A094_HFI_ACK_ID             126u
#define A630_A094_HFI_ACK_TYPE           1u
#define A630_A094_HFI_CMD_TYPE           0u
#define A630_A094_HFI_FW_VERSION         ((1u << 28) | (1u << 19) | (1u << 17))
#define A630_A094_HFI_INIT_BOOT_STATE    0u /* Linux: GENERAL_7 == 1 means warm boot. */
#define A630_A094_HFI_MSG_TIMEOUT_MS     1000u
#define A630_A094_HFI_STATUS_TIMEOUT_US  10000u
#define A630_A094_HFI_CACHE_LINE         64u
#define A630_A094_HFI_MAX_MESSAGE_WORDS  19u

static uint32_t a630_a094_hfi_sequence;
static bool a630_a094_hfi_queues_started;
static bool a630_a094_hfi_handshake_complete;
static bool a630_a094_stage15_attempted;

static void
 a630_a094_cache_invalidate(vm_offset_t va, vm_size_t size)
{
#if !defined(A630_ALPHA093_COMPILE_TEST)
    vm_offset_t line;
    vm_offset_t start = va & ~(vm_offset_t)(A630_A094_HFI_CACHE_LINE - 1u);
    vm_offset_t end = (va + size + A630_A094_HFI_CACHE_LINE - 1u) &
        ~(vm_offset_t)(A630_A094_HFI_CACHE_LINE - 1u);
    for (line = start; line < end; line += A630_A094_HFI_CACHE_LINE) {
        __asm__ volatile("dc ivac, %0" : : "r"(line) : "memory");
    }
#else
    (void)va;
    (void)size;
#endif
    a630_a093_barrier();
}

static uint32_t
 a630_a094_hfi_header(uint32_t id, uint32_t words, uint32_t sequence)
{
    return ((sequence & 0x0fffu) << 20) |
        ((A630_A094_HFI_CMD_TYPE & 0x0fu) << 16) |
        ((words & 0xffu) << 8) | (id & 0xffu);
}

static bool
 a630_a094_validate_hfi_table(void)
{
    static const uint32_t queue_ids[3] = { 0u, 4u, 5u };
    static const uint32_t priorities[3] = { 10u, 10u, 40u };
    struct a630_a093_hfi_table *table;
    uint32_t expected_header_words;
    uint32_t queue_end;

    if (!a630_a093_space_ready || a630_a093_hfi.va == 0u ||
        a630_a093_hfi.size != A630_A093_GMU_HFI_SIZE ||
        a630_a093_hfi.iova != A630_A093_GMU_HFI_IOVA) {
        printf("a630: Alpha 0.9.4: HFI buffer precondition failed\n");
        return false;
    }

    expected_header_words = (uint32_t)(sizeof(struct a630_a093_hfi_table) / 4u);
    queue_end = a630_a093_hfi_queue_at(2u) + A630_A094_HFI_RING_BYTES;
    if (queue_end > a630_a093_hfi.size ||
        (a630_a093_hfi_queue_at(0u) & 0x0fu) != 0u ||
        (a630_a093_hfi_queue_at(1u) - a630_a093_hfi_queue_at(0u)) != A630_A094_HFI_RING_BYTES ||
        (a630_a093_hfi_queue_at(2u) - a630_a093_hfi_queue_at(1u)) != A630_A094_HFI_RING_BYTES) {
        printf("a630: Alpha 0.9.4: HFI queue region does not fit the 16 KiB allocation\n");
        return false;
    }

    a630_a094_cache_invalidate(a630_a093_hfi.va, a630_a093_hfi.size);
    table = (struct a630_a093_hfi_table *)(uintptr_t)a630_a093_hfi.va;
    if (table->version != 0u || table->words != expected_header_words ||
        table->first_queue != 6u ||
        table->queue_words != (uint32_t)(sizeof(struct a630_a093_hfi_queue) / 4u) ||
        table->queues != 3u || table->active_queues != 3u) {
        printf("a630: Alpha 0.9.4: HFI table header mismatch: version=%u words=%u first=%u qwords=%u queues=%u active=%u\n",
            table->version, table->words, table->first_queue, table->queue_words,
            table->queues, table->active_queues);
        return false;
    }

    for (uint32_t i = 0u; i < 3u; i++) {
        struct a630_a093_hfi_queue *queue = &table->queue[i];
        uint32_t expected_start = (uint32_t)(A630_A093_GMU_HFI_IOVA + a630_a093_hfi_queue_at(i));
        uint32_t expected_type = queue_ids[i] | (priorities[i] << 8);
        if (queue->status != 1u || queue->start != expected_start ||
            queue->type != expected_type || queue->words != A630_A094_HFI_RING_WORDS ||
            queue->message_words != 0u || queue->unused[1] != 1u ||
            queue->unused[2] != 1u || queue->unused[3] != 1u ||
            queue->read >= A630_A094_HFI_RING_WORDS ||
            queue->write >= A630_A094_HFI_RING_WORDS ||
            queue->read != 0u || queue->write != 0u) {
            printf("a630: Alpha 0.9.4: HFI queue %u invalid: status=%#x start=%#x type=%#x words=%u read=%u write=%u\n",
                i, queue->status, queue->start, queue->type, queue->words,
                queue->read, queue->write);
            return false;
        }
    }

    if (a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_QTBL_ADDR) !=
            (uint32_t)A630_A093_GMU_HFI_IOVA ||
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_QTBL_INFO) != 1u) {
        printf("a630: Alpha 0.9.4: GMU HFI table pointer readback mismatch\n");
        return false;
    }

    printf("a630: Alpha 0.9.4: Stage 15A HFI table valid, descriptors=17, active queues=3, IDs=0/4/5, ring=4 KiB each\n");
    printf("a630: Alpha 0.9.4: legacy queue offsets: %#x %#x %#x, end=%#x / %#x\n",
        a630_a093_hfi_queue_at(0u), a630_a093_hfi_queue_at(1u),
        a630_a093_hfi_queue_at(2u), queue_end, a630_a093_hfi.size);
    return true;
}

static void
 a630_a094_hfi_diagnostics(const char *reason)
{
    uint32_t fsr = 0u;
    if (a630_a093_smmu != 0u) {
        uint32_t cb1 = A630_A093_SMMU_CB_BASE + A630_A093_GMU_CB * PAGE_SIZE;
        fsr = a630_a093_read(a630_a093_smmu, cb1 + A630_A093_SMMU_CB_FSR);
    }
    printf("a630: Alpha 0.9.4: HFI diagnostic (%s): init=%#x status=%#x version=%#x gmu2host=%#x host2gmu=%#x fw_result=%#x\n",
        reason,
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_INIT),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_STATUS),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_VERSION),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_GMU2HOST_INTR_INFO),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_HOST2GMU_INTR_SET),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_CM3_FW_INIT_RESULT));
    printf("a630: Alpha 0.9.4: power state RPMh=%#x SPTPRAC=%#x GX_GDSCR=%#x CB1_FSR=%#x\n",
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_RPMH_POWER_STATE),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_SPTPRAC_STATUS),
        a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_GX_GDSCR), fsr);
}

static bool
 a630_a094_start_hfi_queues(void)
{
    uint32_t status;
    if (a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_INIT) != 0u ||
        (a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_STATUS) & 1u) != 0u) {
        printf("a630: Alpha 0.9.4: HFI control registers are not in the expected stopped state; refusing to reinitialize\n");
        a630_a094_hfi_diagnostics("pre-start state");
        return false;
    }

    printf("a630: Alpha 0.9.4: Stage 15B starting legacy HFI queues, HFI_CTRL_INIT=1\n");
    a630_a093_barrier();
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_INIT, 1u);
    a630_a093_barrier();

    for (uint32_t elapsed = 0u; elapsed < A630_A094_HFI_STATUS_TIMEOUT_US; elapsed += 100u) {
        status = a630_a093_read(a630_a093_gmu, A630_A093_GMU_HFI_CTRL_STATUS);
        if ((status & 1u) != 0u) {
            a630_a094_hfi_queues_started = true;
            printf("a630: Alpha 0.9.4: Stage 15B complete, HFI_CTRL_STATUS=%#x\n", status);
            return true;
        }
        delay_for_interval(100u, NSEC_PER_USEC);
    }

    a630_a094_hfi_diagnostics("queue-start timeout");
    printf("a630: Alpha 0.9.4: HFI queue startup timed out after %u us; no HFI messages sent\n",
        A630_A094_HFI_STATUS_TIMEOUT_US);
    return false;
}

static bool
 a630_a094_read_response(uint32_t expected_id, uint32_t expected_sequence,
    uint32_t *response_payload0)
{
    struct a630_a093_hfi_table *table =
        (struct a630_a093_hfi_table *)(uintptr_t)a630_a093_hfi.va;
    struct a630_a093_hfi_queue *queue = &table->queue[A630_A094_HFI_RSP_QUEUE];
    vm_offset_t ring_va = a630_a093_hfi.va + a630_a093_hfi_queue_at(A630_A094_HFI_RSP_QUEUE);
    volatile uint32_t *ring = (volatile uint32_t *)(uintptr_t)ring_va;

    a630_a094_cache_invalidate(a630_a093_hfi.va, sizeof(*table));
    a630_a094_cache_invalidate(ring_va, A630_A094_HFI_RING_BYTES);
    table = (struct a630_a093_hfi_table *)(uintptr_t)a630_a093_hfi.va;
    queue = &table->queue[A630_A094_HFI_RSP_QUEUE];

    for (uint32_t packets = 0u; packets < 32u; packets++) {
        uint32_t message[A630_A094_HFI_MAX_MESSAGE_WORDS] = { 0u };
        uint32_t read_index = queue->read;
        uint32_t write_index = queue->write;
        uint32_t header, words, index;
        bool is_ack;

        if (read_index >= A630_A094_HFI_RING_WORDS ||
            write_index >= A630_A094_HFI_RING_WORDS) {
            printf("a630: Alpha 0.9.4: response queue indices out of range, read=%u write=%u\n",
                read_index, write_index);
            return false;
        }
        if (read_index == write_index) return false;

        header = ring[read_index];
        words = (header >> 8) & 0xffu;
        if (words < 3u || words > A630_A094_HFI_MAX_MESSAGE_WORDS) {
            printf("a630: Alpha 0.9.4: malformed HFI response header=%#x words=%u\n", header, words);
            return false;
        }

        index = read_index;
        for (uint32_t i = 0u; i < words; i++) {
            message[i] = ring[index];
            index = (index + 1u) % A630_A094_HFI_RING_WORDS;
        }
        /* Legacy A630 queues do not align messages to four-dword boundaries. */
        queue->read = index;
        a630_a093_cache_clean((vm_offset_t)queue, sizeof(*queue));
        a630_a093_barrier();

        if ((header & 0xffu) == A630_A094_HFI_MSG_ERROR) {
            printf("a630: Alpha 0.9.4: GMU HFI error code=%u detail=%#x\n",
                message[1], message[2]);
            continue;
        }

        is_ack = ((header & 0xffu) == A630_A094_HFI_ACK_ID) ||
            (((header >> 16) & 0x0fu) == A630_A094_HFI_ACK_TYPE);
        if (!is_ack) {
            printf("a630: Alpha 0.9.4: ignoring HFI response id=%u type=%u words=%u\n",
                header & 0xffu, (header >> 16) & 0x0fu, words);
            continue;
        }

        if (((message[1] >> 20) & 0x0fffu) != expected_sequence ||
            (message[1] & 0xffu) != expected_id) {
            printf("a630: Alpha 0.9.4: unrelated HFI ACK ret_header=%#x expected id=%u seq=%u\n",
                message[1], expected_id, expected_sequence);
            continue;
        }
        if (message[2] != 0u) {
            printf("a630: Alpha 0.9.4: HFI request id=%u sequence=%u rejected, verdict=%#x\n",
                expected_id, expected_sequence, message[2]);
            return false;
        }
        if (response_payload0 != 0) {
            *response_payload0 = words > 3u ? message[3] : 0u;
        }
        printf("a630: Alpha 0.9.4: HFI ACK accepted, id=%u sequence=%u words=%u\n",
            expected_id, expected_sequence, words);
        return true;
    }
    return false;
}

static bool
 a630_a094_hfi_send(uint32_t id, uint32_t *message, uint32_t words,
    uint32_t *response_payload0)
{
    struct a630_a093_hfi_table *table =
        (struct a630_a093_hfi_table *)(uintptr_t)a630_a093_hfi.va;
    struct a630_a093_hfi_queue *queue = &table->queue[A630_A094_HFI_CMD_QUEUE];
    vm_offset_t ring_va = a630_a093_hfi.va + a630_a093_hfi_queue_at(A630_A094_HFI_CMD_QUEUE);
    volatile uint32_t *ring = (volatile uint32_t *)(uintptr_t)ring_va;
    uint32_t sequence, read_index, write_index, free_words, index;
    uint32_t timeout_us = A630_A094_HFI_MSG_TIMEOUT_MS * 1000u;

    if (!a630_a094_hfi_queues_started || message == 0 || words == 0u ||
        words > A630_A094_HFI_MAX_MESSAGE_WORDS) return false;

    a630_a094_cache_invalidate(a630_a093_hfi.va, sizeof(*table));
    table = (struct a630_a093_hfi_table *)(uintptr_t)a630_a093_hfi.va;
    queue = &table->queue[A630_A094_HFI_CMD_QUEUE];
    read_index = queue->read;
    write_index = queue->write;
    if (read_index >= A630_A094_HFI_RING_WORDS || write_index >= A630_A094_HFI_RING_WORDS) {
        printf("a630: Alpha 0.9.4: command queue indices out of range, read=%u write=%u\n",
            read_index, write_index);
        return false;
    }
    free_words = (read_index > write_index) ?
        (read_index - write_index - 1u) :
        (A630_A094_HFI_RING_WORDS - write_index + read_index - 1u);
    if (free_words < words) {
        printf("a630: Alpha 0.9.4: command queue has insufficient space, free=%u need=%u\n",
            free_words, words);
        return false;
    }

    sequence = (a630_a094_hfi_sequence + 1u) & 0x0fffu;
    if (sequence == 0u) sequence = 1u;
    a630_a094_hfi_sequence = sequence;
    message[0] = a630_a094_hfi_header(id, words, sequence);
    index = write_index;
    for (uint32_t i = 0u; i < words; i++) {
        ring[index] = message[i];
        index = (index + 1u) % A630_A094_HFI_RING_WORDS;
    }
    queue->write = index;
    a630_a093_cache_clean(ring_va, A630_A094_HFI_RING_BYTES);
    a630_a093_cache_clean((vm_offset_t)queue, sizeof(*queue));
    a630_a093_barrier();

    printf("a630: Alpha 0.9.4: sending HFI v1 id=%u sequence=%u words=%u\n",
        id, sequence, words);
    a630_a093_write(a630_a093_gmu, A630_A093_GMU_HOST2GMU_INTR_SET, 1u);
    a630_a093_barrier();

    for (uint32_t elapsed = 0u; elapsed < timeout_us; elapsed += 100u) {
        uint32_t interrupt = a630_a093_read(a630_a093_gmu, A630_A093_GMU_GMU2HOST_INTR_INFO);
        if ((interrupt & 1u) != 0u) {
            uint32_t payload0 = 0u;
            a630_a093_write(a630_a093_gmu, A630_A093_GMU_GMU2HOST_INTR_CLR, 1u);
            a630_a093_barrier();
            if (a630_a094_read_response(id, sequence, &payload0)) {
                if (response_payload0 != 0) *response_payload0 = payload0;
                return true;
            }
        }
        delay_for_interval(100u, NSEC_PER_USEC);
    }

    a630_a094_hfi_diagnostics("message ACK timeout");
    printf("a630: Alpha 0.9.4: HFI message id=%u sequence=%u timed out after %u ms\n",
        id, sequence, A630_A094_HFI_MSG_TIMEOUT_MS);
    return false;
}

static bool
 a630_a094_hfi_handshake(void)
{
    uint32_t init[5] = {
        0u,
        0u, /* seg_id */
        (uint32_t)A630_A093_GMU_DEBUG_IOVA,
        A630_A093_GMU_DEBUG_SIZE,
        A630_A094_HFI_INIT_BOOT_STATE
    };
    uint32_t version[2] = { 0u, A630_A094_HFI_FW_VERSION };
    uint32_t firmware_version = 0u;

    printf("a630: Alpha 0.9.4: Stage 15C HFI v1 INIT, boot_state=%u, debug IOVA=%#x size=%#x\n",
        A630_A094_HFI_INIT_BOOT_STATE, init[2], init[3]);
    if (!a630_a094_hfi_send(A630_A094_HFI_MSG_INIT, init, 5u, 0)) {
        printf("a630: Alpha 0.9.4: HFI INIT exchange failed; FW_VERSION not sent\n");
        return false;
    }

    if (!a630_a094_hfi_send(A630_A094_HFI_MSG_FW_VERSION, version, 2u, &firmware_version)) {
        printf("a630: Alpha 0.9.4: HFI FW_VERSION exchange failed\n");
        return false;
    }

    printf("a630: Alpha 0.9.4: GMU firmware HFI version response=%#x\n", firmware_version);
    a630_a094_hfi_handshake_complete = true;
    return true;
}

static void
 a630_a094_stage15(void)
{
    uint32_t requested = 0u;
    uint32_t gx_gdscr;
    uint32_t cb1_fsr;
    uint32_t cb1 = A630_A093_SMMU_CB_BASE + A630_A093_GMU_CB * PAGE_SIZE;

    if (!a630_a099a_stage_requested(15u)) return;
    requested = a630_a099a_stage17_request;
    if (a630_a094_stage15_attempted) {
        printf("a630: Alpha 0.9.4: Stage 15 already attempted this boot; refusing to repeat HFI init\n");
        return;
    }
    a630_a094_stage15_attempted = true;

    printf("a630: Enchilada Adreno 630 Alpha 0.9.4, requested stage=%u\n", requested);
    printf("a630: Alpha 0.9.4: Stage 15A validates HFI, 15B starts queues, 15C exchanges INIT and FW_VERSION\n");
    if (!a630_a093_gmu_running || !a630_a093_space_ready ||
        a630_a093_gmu == 0u || a630_a093_gpucc == 0u || a630_a093_smmu == 0u) {
        printf("a630: Alpha 0.9.4: Stage 15 requires a successful Alpha 0.9.3 Stage 14\n");
        return;
    }
    if ((a630_a093_read(a630_a093_gmu, A630_A093_GMU_CM3_SYSRESET) & 1u) != 0u) {
        printf("a630: Alpha 0.9.4: GMU CM3 is in reset; refusing HFI startup\n");
        return;
    }

    gx_gdscr = a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_GX_GDSCR);
    if ((gx_gdscr & A630_A093_POWER_ON) != 0u) {
        printf("a630: Alpha 0.9.4: GX is already powered (%#x); this HFI-only stage will not alter it\n", gx_gdscr);
        return;
    }
    printf("a630: Alpha 0.9.4: power preflight RPMh=%#x SPTPRAC=%#x GX_GDSCR=%#x; no rail vote or SPTPRAC write will be made\n",
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_RPMH_POWER_STATE),
        a630_a093_read(a630_a093_gmu, A630_A093_GMU_SPTPRAC_STATUS), gx_gdscr);
    cb1_fsr = a630_a093_read(a630_a093_smmu, cb1 + A630_A093_SMMU_CB_FSR);
    if ((cb1_fsr & ~0x600u) != 0u) {
        printf("a630: Alpha 0.9.4: CB1 SMMU fault before HFI startup, FSR=%#x\n", cb1_fsr);
        return;
    }

    if (!a630_a094_validate_hfi_table()) return;
    if (!a630_a094_start_hfi_queues()) return;
    if (!a630_a094_hfi_handshake()) {
        a630_a094_hfi_diagnostics("HFI handshake failed");
        printf("a630: Alpha 0.9.4: Stage 15 did not complete; GMU left running for diagnostics, GX remains OFF\n");
        return;
    }

    cb1_fsr = a630_a093_read(a630_a093_smmu, cb1 + A630_A093_SMMU_CB_FSR);
    gx_gdscr = a630_a093_read(a630_a093_gpucc, A630_A093_GPUCC_GX_GDSCR);
    if ((cb1_fsr & ~0x600u) != 0u || (gx_gdscr & A630_A093_POWER_ON) != 0u) {
        printf("a630: Alpha 0.9.4: post-HFI invariant failed, CB1_FSR=%#x GX_GDSCR=%#x\n",
            cb1_fsr, gx_gdscr);
        return;
    }

    printf("a630: Alpha 0.9.4: Stage 15 complete; HFI queues running, INIT and FW_VERSION acknowledged\n");
    printf("a630: Alpha 0.9.4: PERF_TABLE/BW_TABLE/TEST and rail votes deferred; GX remains OFF; no GPU work submitted\n");
}

#endif /* HAKIOS_A630_ALPHA094_INC */
