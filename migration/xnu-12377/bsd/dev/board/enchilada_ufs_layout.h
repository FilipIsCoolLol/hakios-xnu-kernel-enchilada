/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure description of the legacy Enchilada Darwin data-volume offset.
 * This helper performs no I/O and grants no permission to access storage.
 */
#ifndef HAKIOS_ENCHILADA_UFS_LAYOUT_H
#define HAKIOS_ENCHILADA_UFS_LAYOUT_H
#include <stdbool.h>
#include <stdint.h>

#define ENCHILADA_DARWIN_BLOCK_BYTES UINT64_C(4096)
#define ENCHILADA_DATA_FIRST_BLOCK UINT64_C(2042368)
#define ENCHILADA_DATA_FIRST_BYTE (ENCHILADA_DATA_FIRST_BLOCK * ENCHILADA_DARWIN_BLOCK_BYTES)

/* A requested legacy data layout must never fall back to another layout on
 * a board/boundary mismatch. Partition identity is checked separately by the
 * loader and the UFS driver; this does not authorize access. */
static inline bool
enchilada_hfs_layout_valid(bool correct_board, bool storage_present,
                          uint64_t write_first, uint64_t partition_blocks)
{
    return correct_board && storage_present &&
        write_first == ENCHILADA_DATA_FIRST_BLOCK &&
        partition_blocks > ENCHILADA_DATA_FIRST_BLOCK &&
        partition_blocks <= UINT64_MAX / ENCHILADA_DARWIN_BLOCK_BYTES;
}

enum enchilada_hfs_mode {
    ENCHILADA_HFS_NONE,
    ENCHILADA_HFS_ENABLED,
    ENCHILADA_HFS_REJECTED,
};

/* Preserve an explicit experimental mode. The old compact boot switch
 * implies HFS only on Enchilada; malformed/conflicting switches fail closed. */
static inline unsigned
enchilada_hfs_argument(bool explicit_mode, unsigned mode, int compact_boot, bool correct_board)
{
    if (explicit_mode) return mode;
    if (correct_board && (compact_boot == 1 || compact_boot == 2)) return (unsigned)compact_boot;
    return 0;
}

/* A legacy boundary must never silently use the upstream APFS layout. */
static inline enum enchilada_hfs_mode
enchilada_hfs_select(unsigned requested, bool correct_board, bool storage_present,
                     uint64_t write_first, uint64_t partition_blocks)
{
    if (requested != 0)
        return requested == 1 && enchilada_hfs_layout_valid(correct_board, storage_present,
                   write_first, partition_blocks) ? ENCHILADA_HFS_ENABLED : ENCHILADA_HFS_REJECTED;
    if (correct_board && storage_present && write_first == ENCHILADA_DATA_FIRST_BLOCK)
        return ENCHILADA_HFS_REJECTED;
    return ENCHILADA_HFS_NONE;
}

/* Translate an HFS+ data-volume byte range into Darwin-partition-relative
 * bytes. The caller must independently verify the actual partition identity,
 * size, device geometry and write authorization before performing any I/O. */
static inline bool
enchilada_data_range(uint64_t partition_bytes, uint64_t offset, uint64_t length,
                     uint64_t *partition_offset)
{
    if (partition_offset == 0 || partition_bytes < ENCHILADA_DATA_FIRST_BYTE)
        return false;
    uint64_t data_bytes = partition_bytes - ENCHILADA_DATA_FIRST_BYTE;
    if (offset > data_bytes || length > data_bytes - offset)
        return false;
    *partition_offset = ENCHILADA_DATA_FIRST_BYTE + offset;
    return true;
}
#endif
