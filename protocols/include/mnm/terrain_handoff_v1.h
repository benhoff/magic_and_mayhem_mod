#pragma once

/* Append-only diagnostic stream. All fields are little-endian, even on
 * unaligned offsets. One original game thread writes committed records.
 *
 * Header (64 bytes), 256-byte zero-padded original map label, row ordinals,
 * layer ordinals, selected TTD fields, optional before cells, after cells,
 * and an eight-byte commit trailer with sequence and total size. Release
 * records have only the header and trailer, with no geometry payload.
 *
 * Cells are six u16 values from the original grid. The three references are
 * discrete indices/sentinels. No original addresses are serialized.
 *
 * Each 88-byte catalog row consists of collision bits [0,32), body frame
 * indices [32,48), first/second frame indices [48,80), classification
 * [80,84), geometry connections [84], support [85], and two reserved zeros.
 */
#define MNM_TH_MAGIC "MNMTH001"
#define MNM_TH_VERSION 1u
#define MNM_TH_HEADER 64u
#define MNM_TH_LABEL 256u
#define MNM_TH_CELL 12u
#define MNM_TH_CATALOG 88u
#define MNM_TH_CATALOG_CLASS 80u
#define MNM_TH_CATALOG_SUPPORT 85u
#define MNM_TH_TRAILER 8u
#define MNM_TH_MAX_FRAMES 32u
#define MNM_TH_MAX_BYTES (128u*1024u*1024u)
#define MNM_TH_MAX_DEFINITIONS 4096u
#define MNM_TH_MAX_XY 128u
#define MNM_TH_MAX_Z 32u

#define MNM_TH_DERIVE 1u
#define MNM_TH_INITIALIZED 2u
#define MNM_TH_RESTORED 3u
#define MNM_TH_DAMAGE 4u
#define MNM_TH_CLEAR 5u
#define MNM_TH_RESET 6u
#define MNM_TH_RELEASED 7u

#define MNM_TH_SIZE 12u
#define MNM_TH_SEQUENCE 16u
#define MNM_TH_GENERATION 20u
#define MNM_TH_KIND 24u
#define MNM_TH_WIDTH 28u
#define MNM_TH_HEIGHT 32u
#define MNM_TH_LAYERS 36u
#define MNM_TH_DEFINITIONS 40u
#define MNM_TH_LABEL_LENGTH 44u
#define MNM_TH_TICK 48u
#define MNM_TH_BEFORE_BYTES 52u

static inline unsigned mnm_th_has_before(unsigned kind) {
    return kind == MNM_TH_DERIVE || (kind >= MNM_TH_DAMAGE && kind <= MNM_TH_RESET);
}
