#pragma once

/* Nonce-bound companion to a resident World. Native owns the frame directory
 * and canonical indexed SPR bytes. The World owner appends immutable RGB565
 * palette tables and release-publishes their count. All words are little endian. */
#define MNM_WB_MAGIC "MNMWBA02"
#define MNM_WB_SUFFIX ".body-assets"
#define MNM_WB_PALETTE_COUNT 24u
#define MNM_WB_READY 28u
#define MNM_WB_FAMILIES 32u
#define MNM_WB_MAX_FAMILIES 32u
#define MNM_WB_FAMILY_BYTES 8u /* first global frame, frame count */
#define MNM_WB_FRAMES (MNM_WB_FAMILIES+MNM_WB_MAX_FAMILIES*MNM_WB_FAMILY_BYTES)
#define MNM_WB_FRAME_BYTES 12u /* offset, size, frame CRC advanced over a palette */
#define MNM_WB_MAX_FRAMES 16384u
#define MNM_WB_PALETTE_BYTES 512u
#define MNM_WB_MAX_PALETTES 1024u
#define MNM_WB_PALETTES (MNM_WB_FRAMES+MNM_WB_FRAME_BYTES*MNM_WB_MAX_FRAMES)
#define MNM_WB_DATA (MNM_WB_PALETTES+MNM_WB_PALETTE_BYTES*MNM_WB_MAX_PALETTES)
#define MNM_WB_BYTES (MNM_WB_DATA+24u*1024u*1024u)
#define MNM_WB_MAX_FRAME_BYTES 16384u

/* The raster's source field is normally an earlier record sequence. A
 * negotiated asset reference uses this flag and two zero-based ordinals. */
#define MNM_WB_REFERENCE 0x80000000u
#define MNM_WB_FRAME_MASK (MNM_WB_MAX_FRAMES-1u)
#define MNM_WB_PALETTE_SHIFT 14u
#define MNM_WB_PALETTE_MASK ((MNM_WB_MAX_PALETTES-1u)<<MNM_WB_PALETTE_SHIFT)
#define MNM_WB_REFERENCE_MASK (MNM_WB_REFERENCE|MNM_WB_FRAME_MASK|MNM_WB_PALETTE_MASK)
#define MNM_WB_QUARTER_CALL 0x500584u
#define MNM_WB_HALF_CALL 0x5005a2u
#define MNM_WB_THREE_QUARTER_CALL 0x5005c0u
/* The configured mode-one child uses its own asset slot. Kind 31 shares its
 * indexed raster with other callers, so the guest binds the original append. */
#define MNM_WB_EXCALIBUR_SLOT 31u
#define MNM_WB_EXCALIBUR_KIND 31u
#define MNM_WB_EXCALIBUR_APPEND 0x4fab3cu
#define MNM_WB_EXCALIBUR_CALL 0x500512u
#define MNM_WB_EXCALIBUR_PATH "Sprites/effects2.spr"
#define MNM_WB_EXCALIBUR_VIEW_SHIFT 24u
#define MNM_WB_EXCALIBUR_VIEW_MASK (3u<<MNM_WB_EXCALIBUR_VIEW_SHIFT)

/* By linearity, the payload CRC equals this shifted frame CRC XOR the
 * ordinary CRC of its palette. The host computes the shift once per frame. */
static inline unsigned mnm_world_body_shift_crc(unsigned crc) {
    for (unsigned bit=0;bit<8*MNM_WB_PALETTE_BYTES;++bit)
        crc=(crc>>1)^(0x82f63b78u&(0u-(crc&1u)));
    return crc;
}
