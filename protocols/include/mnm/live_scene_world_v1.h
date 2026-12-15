#pragma once

/* One PE32 owner publishes before view-zero traversal. The resident source
 * owner copies the exact generation before acknowledging its World request.
 * All fields and rows are little-endian words. No process addresses cross.
 */
#define MNM_LSW_MAGIC "MNMLSW01"
#define MNM_LSW_SUFFIX ".scene"
#define MNM_LSW_ENABLE "MNM_LIVE_SCENE_MANIFEST"
#define MNM_LSW_VERSION 1u
#define MNM_LSW_TERRAIN_VERSION 2u
#define MNM_LSW_CREATURE_VERSION 3u
#define MNM_LSW_TERRAIN_DELTA_VERSION 4u
#define MNM_LSW_CREATURE_DELTA_VERSION 5u
#define MNM_LSW_SHADOW_VERSION 6u
#define MNM_LSW_CELL_CREATURE_VERSION 7u
#define MNM_LSW_CELL_CREATURE_SHADOW_VERSION 8u
#define MNM_LSW_OWNER_ICON_VERSION 9u
#define MNM_LSW_OWNER_ICON_SHADOW_VERSION 10u
#define MNM_LSW_PARTICLE_VERSION 11u
#define MNM_LSW_PARTICLE_SHADOW_VERSION 12u
#define MNM_LSW_MIXED_VERSION 13u
#define MNM_LSW_MIXED_SHADOW_VERSION 14u
#define MNM_LSW_SHADOW_CLIP_VERSION 15u
#define MNM_LSW_SHADOW_CLIP_WITNESS_VERSION 16u
#define MNM_LSW_PARTICLE_RASTER_VERSION 17u
#define MNM_LSW_CREATURE_PALETTE_VERSION 18u
#define MNM_LSW_PARTICLE_BLEND_VERSION 19u
#define MNM_LSW_CREATURE_HIT_VERSION 20u
#define MNM_LSW_ARTIFACT_VERSION 21u
#define MNM_LSW_CREATURE_WAVE_VERSION 22u
#define MNM_LSW_TERRAIN_TINT_VERSION 23u
#define MNM_LSW_EXTENSIBLE_VERSION 24u
#define MNM_LSW_CELL_CREATURES "MNM_LIVE_SCENE_CELL_CREATURES"
#define MNM_LSW_SHADOW "MNM_LIVE_SCENE_SHADOW"
#define MNM_LSW_FOREST_PRESENT "MNM_LIVE_SCENE_FOREST_PRESENT"
#define MNM_LSW_COMPARE_FRAMES "MNM_LIVE_SCENE_COMPARE_FRAMES"
#define MNM_LSW_PE32_DRAW_BYPASS "MNM_LIVE_SCENE_PE32_DRAW_BYPASS"
#define MNM_LSW_PE32_PRODUCER_BYPASS "MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS"
#define MNM_LSW_CREATURE_BATCH "MNM_LIVE_SCENE_CREATURE_BATCH"
#define MNM_LSW_TERRAIN_BATCH "MNM_LIVE_SCENE_TERRAIN_BATCH"
/* Version 2 references committed terrain only. The record ends at the
 * header. Entity count, edits and complete terrain art digest are zero.
 * The native adopter checks exact used art against the one-way stream. */
#define MNM_LSW_BUILD 0x40209ca7u
#define MNM_LSW_HEADER 180u
#define MNM_LSW_BYTES_AT 12u
#define MNM_LSW_BUILD_AT 16u
#define MNM_LSW_SERIAL 20u
#define MNM_LSW_SESSION 24u
#define MNM_LSW_WORLD 32u
#define MNM_LSW_MAP 40u
#define MNM_LSW_TERRAIN 44u /* acknowledged terrain-ring sequence */
#define MNM_LSW_TICK 48u
#define MNM_LSW_LIGHT 52u
#define MNM_LSW_SURFACE 56u /* width and height */
#define MNM_LSW_VIEWPORT 64u /* signed edges */
#define MNM_LSW_CAMERA 80u /* same 17 words as MNM_WT_CAMERA */
#define MNM_LSW_ENTITIES 148u
#define MNM_LSW_EDITS 152u
#define MNM_LSW_TERRAIN_FRAMES 156u
#define MNM_LSW_LIGHTING 160u /* layer ramp, shade quantum, force visibility */
#define MNM_LSW_TERRAIN_ART 172u /* revision of the normalized terrain frame catalog */
#define MNM_LSW_STATUS 176u /* zero on complete publication */
#define MNM_LSW_INACTIVE 1u
#define MNM_LSW_CAMERA_UNAVAILABLE 2u
#define MNM_LSW_TERRAIN_UNAVAILABLE 3u
#define MNM_LSW_ART_UNAVAILABLE 4u
#define MNM_LSW_LIGHT_UNAVAILABLE 5u
#define MNM_LSW_ENTITIES_UNAVAILABLE 6u
#define MNM_LSW_EDIT_UNAVAILABLE 7u
#define MNM_LSW_QUEUE_MISMATCH 8u

#define MNM_LSW_ACTORS 256u
#define MNM_LSW_EFFECTS 2048u
#define MNM_LSW_MAX_ENTITIES (MNM_LSW_ACTORS + MNM_LSW_EFFECTS)
#define MNM_LSW_ENTITY_BYTES 84u
#define MNM_LSW_ENTITY_FAMILY 0u /* 0 creature, 1 missile/effect */
#define MNM_LSW_ENTITY_SLOT 4u
#define MNM_LSW_ENTITY_ALLOCATION 8u
#define MNM_LSW_ENTITY_TYPE 12u /* stable asset profile key with family and owner */
#define MNM_LSW_ENTITY_OWNER 16u
#define MNM_LSW_ENTITY_HEALTH 20u
#define MNM_LSW_ENTITY_CELL 24u
#define MNM_LSW_ENTITY_FINE 36u
#define MNM_LSW_ENTITY_WIDTH 48u
#define MNM_LSW_ENTITY_FRAME 52u
#define MNM_LSW_ENTITY_OFFSET 56u
#define MNM_LSW_ENTITY_FRAME_BYTES 64u
#define MNM_LSW_ENTITY_FRAME_HASH 68u /* FNV-1a, excluding the SPR palette pointer */

#define MNM_LSW_ENTITY_VISUAL 72u
#define MNM_LSW_ENTITY_ART 76u /* complete normalized frame catalog revision */
#define MNM_LSW_ENTITY_FRAMES 80u
#define MNM_LSW_DISPLAY_FRAME 0u
#define MNM_LSW_DISPLAY_ABSENT 1u
#define MNM_LSW_DISPLAY_UNSUPPORTED 2u

/* Version 4 adds sorted cell deltas after the header. Version 5 uses
 * that same prefix, followed by the version 3 creature record layout.
 * Deltas are frame-local and relative to the acknowledged map revision. */

/* Version 3 keeps the committed terrain header. Each following record
 * belongs to one successfully emitted ordinary body in the same World.
 * The entity count denotes these records. The edit count stays zero. */
#define MNM_LSW_CREATURE_WORDS 26u
#define MNM_LSW_CREATURE_BYTES (MNM_LSW_CREATURE_WORDS*4u)
enum {
    MNM_LSC_SEQUENCE, MNM_LSC_SLOT, MNM_LSC_ALLOCATION, MNM_LSC_FAMILY,
    MNM_LSC_FRAME, MNM_LSC_KIND, MNM_LSC_X, MNM_LSC_Y, MNM_LSC_DEPTH,
    MNM_LSC_CELL_X, MNM_LSC_CELL_Y, MNM_LSC_CELL_Z,
    MNM_LSC_FINE_X, MNM_LSC_FINE_Y, MNM_LSC_FINE_Z,
    MNM_LSC_RESIDUAL_X, MNM_LSC_RESIDUAL_Y, MNM_LSC_ANCHOR_X, MNM_LSC_ANCHOR_Y,
    MNM_LSC_LAYER, MNM_LSC_OFFSET_X, MNM_LSC_OFFSET_Y, MNM_LSC_PRIORITY,
    MNM_LSC_RASTER_DELTA_X, MNM_LSC_RASTER_DELTA_Y, MNM_LSC_TERRAIN_TIE
};

#define MNM_LSW_MAX_EDITS 65536u
#define MNM_LSW_EDIT_BYTES 12u /* ordinal, definition, flags8 | flags10 << 16 */
/* Versions 7/8 extend the v1 source with an occupant slot on each edit and
 * a trailer of pre-traversal creature state. These records contain no
 * queue coordinates or original admission decisions. */
#define MNM_LSW_CELL_EDIT_BYTES 16u
#define MNM_LSW_CELL_CREATURE_HEADER 24u
enum {
    MNM_LSW_CC_COUNT, MNM_LSW_CC_SECONDARY_COUNT, MNM_LSW_CC_PLAYER,
    MNM_LSW_CC_FOG, MNM_LSW_CC_ART_VIEW, MNM_LSW_CC_OWN_SHADE_FLOOR
};
enum {
    MNM_LSW_CC_SLOT, MNM_LSW_CC_FLAGS, MNM_LSW_CC_RESIDUAL_X, MNM_LSW_CC_RESIDUAL_Y,
    MNM_LSW_CC_ROUTE_X, MNM_LSW_CC_ROUTE_Y, MNM_LSW_CC_ROUTE_Z, MNM_LSW_CC_FACING,
    MNM_LSW_CC_AIRBORNE, MNM_LSW_CC_KIND, MNM_LSW_CC_SHADOW_KIND,
    MNM_LSW_CC_SHADE_BIAS, MNM_LSW_CC_SHADE_DAMAGE, MNM_LSW_CC_COMBAT_LAYER, MNM_LSW_CC_WORDS
};
#define MNM_LSW_CC_VISIBLE 1u
#define MNM_LSW_CC_MARK_OCCUPIED 2u
#define MNM_LSW_CC_SHADOW_BELOW 4u
#define MNM_LSW_CC_MOVING 8u
#define MNM_LSW_CC_UNSUPPORTED_POSE 16u
#define MNM_LSW_CC_COMBAT 32u
#define MNM_LSW_CC_ALL_FLAGS 63u
/* Version 18 adds the original creature body palette selection to flags. */
#define MNM_LSW_CC_BLUE_PALETTE 64u
#define MNM_LSW_CC_ROW_BYTES (4u*MNM_LSW_CC_WORDS)
/* Version 9 extends the cell header and each actor row. Secondary slots
 * still follow the actor rows. Version 10 adds the separate v6 witness. */
#define MNM_LSW_OI_HEADER_BYTES 16u
enum { MNM_LSW_OI_ART, MNM_LSW_OI_FRAMES, MNM_LSW_OI_SHADE_FLOOR, MNM_LSW_OI_FORCE };
#define MNM_LSW_OI_ROW_BYTES 16u
enum { MNM_LSW_OI_FLAGS, MNM_LSW_OI_SELECTOR, MNM_LSW_OI_ATTACH_X, MNM_LSW_OI_ATTACH_Y };
#define MNM_LSW_OI_SELECTED 1u
#define MNM_LSW_OI_ACTION_THREE 2u
#define MNM_LSW_OI_UNAVAILABLE 4u
#define MNM_LSW_OI_ALL_FLAGS 7u
/* Version 11 appends the World particle pool in current slot order. Raw
 * fine position, class extents and owned raster values are source facts.
 * Version 12 appends the independent original consumer witness. */
#define MNM_LSW_PT_MAX 1792u
#define MNM_LSW_PT_HEADER_BYTES 36u
#define MNM_LSW_PT_RNG_WORDS 250u
#define MNM_LSW_PT_RNG_BYTES (4u*MNM_LSW_PT_RNG_WORDS)
enum {
    MNM_LSW_PT_COUNT, MNM_LSW_PT_LEFT, MNM_LSW_PT_TOP, MNM_LSW_PT_RIGHT, MNM_LSW_PT_BOTTOM,
    MNM_LSW_PT_FLY_ART, MNM_LSW_PT_FLY_FRAMES, MNM_LSW_PT_RNG_FIRST, MNM_LSW_PT_RNG_SECOND
};
enum {
    MNM_LSW_PT_X, MNM_LSW_PT_Y, MNM_LSW_PT_Z, MNM_LSW_PT_WIDTH, MNM_LSW_PT_HEIGHT,
    MNM_LSW_PT_RASTER, MNM_LSW_PT_VISIBLE, MNM_LSW_PT_WORDS
};
#define MNM_LSW_PT_ROW_BYTES (4u*MNM_LSW_PT_WORDS)
#define MNM_LSW_PT_UNSUPPORTED 0u
#define MNM_LSW_PT_FLY 1u
#define MNM_LSW_PT_SILENT 2u
#define MNM_LSW_PT_COLOUR_COPY 3u
#define MNM_LSW_PT_ADDITIVE 4u
/* V19 blends the same row-major RGB565 plane with the destination. */
#define MNM_LSW_PT_QUARTER_DESTINATION 5u
#define MNM_LSW_PT_HALF 6u
#define MNM_LSW_PT_QUARTER_SOURCE 7u
#define MNM_LSW_PT_EXTENDED 8u
/* V17 extends each row with four little-endian raster words. Both tags
 * admit 1–2 pixels per axis. Copy uses row-major RGB565 pixels, additive
 * uses three low-16-bit channel increments. Unused words are zero. */
#define MNM_LSW_PT_RASTER_WORDS 4u
#define MNM_LSW_PT_RASTER_ROW_BYTES (MNM_LSW_PT_ROW_BYTES + 2u*MNM_LSW_PT_RASTER_WORDS)


/* The shadow version appends a consumer-entry witness after the v1 snapshot.
 * The scene planner receives only the v1 inputs. Witness values are signed
 * DWORDs except for the count. Queue rows contain depth, anchor X/Y and kind. */
#define MNM_LSW_SHADOW_HEADER 28u
#define MNM_LSW_SHADOW_ROW 16u
#define MNM_LSW_SHADOW_ROWS 12000u
#define MNM_LSW_SHADOW_FRAMES 32u
enum {
    MNM_LSW_SHADOW_COUNT, MNM_LSW_SHADOW_MOUSE_X, MNM_LSW_SHADOW_MOUSE_Y,
    MNM_LSW_SHADOW_PICK_X, MNM_LSW_SHADOW_PICK_Y, MNM_LSW_SHADOW_PICK_Z,
    MNM_LSW_SHADOW_PICK_DEPTH
};
#define MNM_LSW_BYTES (MNM_LSW_HEADER + MNM_LSW_MAX_ENTITIES * MNM_LSW_ENTITY_BYTES + \
                       MNM_LSW_MAX_EDITS * MNM_LSW_EDIT_BYTES)
#define MNM_LSW_SHADOW_BYTES (MNM_LSW_BYTES + MNM_LSW_SHADOW_HEADER + \
                              MNM_LSW_SHADOW_ROWS * MNM_LSW_SHADOW_ROW)
#define MNM_LSW_CELL_CREATURE_BYTES (MNM_LSW_BYTES + MNM_LSW_MAX_EDITS*4u + \
    MNM_LSW_CELL_CREATURE_HEADER + MNM_LSW_ACTORS*(MNM_LSW_CC_ROW_BYTES+4u))
#define MNM_LSW_CELL_CREATURE_SHADOW_BYTES (MNM_LSW_CELL_CREATURE_BYTES + \
    MNM_LSW_SHADOW_HEADER + MNM_LSW_SHADOW_ROWS*MNM_LSW_SHADOW_ROW)
#define MNM_LSW_OWNER_ICON_BYTES (MNM_LSW_CELL_CREATURE_BYTES + \
    MNM_LSW_OI_HEADER_BYTES + MNM_LSW_ACTORS*MNM_LSW_OI_ROW_BYTES)
#define MNM_LSW_OWNER_ICON_SHADOW_BYTES (MNM_LSW_OWNER_ICON_BYTES + \
    MNM_LSW_SHADOW_HEADER + MNM_LSW_SHADOW_ROWS*MNM_LSW_SHADOW_ROW)

#define MNM_LSW_PARTICLE_BYTES (MNM_LSW_OWNER_ICON_BYTES + \
    MNM_LSW_PT_HEADER_BYTES + MNM_LSW_PT_RNG_BYTES + MNM_LSW_PT_MAX*MNM_LSW_PT_ROW_BYTES)
/* Mixed inputs append a u32 linked-list ordinal per active effect, in
 * entity-row order. Unlinked effects use UINT32_MAX. Mixed shadow packets
 * append the original pre-sort rows after the same-count consumer rows. */
#define MNM_LSW_MIXED_BYTES (MNM_LSW_PARTICLE_BYTES + 4u*MNM_LSW_EFFECTS)
#define MNM_LSW_MIXED_SHADOW_BYTES (MNM_LSW_MIXED_BYTES + \
    MNM_LSW_SHADOW_HEADER + 2u*MNM_LSW_SHADOW_ROWS*MNM_LSW_SHADOW_ROW)

/* Version 15 appends the creature clip layer after the effect ordinals.
 * UINT32_MAX marks the software consumer, which skips this clip step. */
#define MNM_LSW_SHADOW_CLIP_BYTES (MNM_LSW_MIXED_BYTES + 4u)
#define MNM_LSW_SHADOW_CLIP_WITNESS_BYTES (MNM_LSW_MIXED_SHADOW_BYTES + 4u)
#define MNM_LSW_PARTICLE_RASTER_BYTES (MNM_LSW_SHADOW_CLIP_BYTES + \
    MNM_LSW_PT_MAX*(MNM_LSW_PT_RASTER_ROW_BYTES-MNM_LSW_PT_ROW_BYTES))

/* Version 20 appends one word after the clip layer. The World queue entry
 * replaces UINT32_MAX with zero (no creature) or the picked creature slot + 1. */
#define MNM_LSW_CREATURE_HIT_BYTES (MNM_LSW_PARTICLE_RASTER_BYTES + 4u)

/* Version 21 inserts a count and signed exclusive light threshold after
 * the clip layer, followed by displayed artifacts in cell/chain order.
 * The last two words are the artifact and creature hits (slot + 1 or 0).
 * A threshold of -129 disables the light gate for signed byte samples. */
#define MNM_LSW_ARTIFACTS 2048u
#define MNM_LSW_ARTIFACT_HEADER 8u
enum { MNM_LSW_AF_SLOT, MNM_LSW_AF_CELL, MNM_LSW_AF_KIND, MNM_LSW_AF_LIFT,
    MNM_LSW_AF_FRAME, MNM_LSW_AF_X, MNM_LSW_AF_Y, MNM_LSW_AF_BYTES,
    MNM_LSW_AF_HASH, MNM_LSW_AF_ART, MNM_LSW_AF_FRAMES, MNM_LSW_AF_WORDS };
#define MNM_LSW_ARTIFACT_ROW (4u*MNM_LSW_AF_WORDS)
#define MNM_LSW_ARTIFACT_BYTES (MNM_LSW_CREATURE_HIT_BYTES + MNM_LSW_ARTIFACT_HEADER + \
    MNM_LSW_ARTIFACTS*MNM_LSW_ARTIFACT_ROW + 4u)

/* V22 appends two signed secondary printer kinds after EACH owner icon
 * actor row. -1 means absent. Phase is the existing World tick. */
#define MNM_LSW_CC_SECONDARY_BYTES 8u
#define MNM_LSW_CREATURE_WAVE_BYTES (MNM_LSW_ARTIFACT_BYTES + MNM_LSW_ACTORS*MNM_LSW_CC_SECONDARY_BYTES)

/* V23 inserts three little-endian binary64 RGB coefficients after the
 * clip layer, before the artifact header. Both pointer hits remain last. */
#define MNM_LSW_TINT_BYTES 24u
#define MNM_LSW_TERRAIN_TINT_BYTES (MNM_LSW_CREATURE_WAVE_BYTES + MNM_LSW_TINT_BYTES)

/* V24 is the extensible tagged-section envelope: after the V23 tint block and
 * artifact rows, and immediately before the final two pointer-hit words, write
 * a u32 section count followed by TLV sections:
 *   [u32 tag][u32 payloadBytes][u32 flags][u8 payload[payloadBytes]]
 * Bit 0 of flags marks a required section; decoders refuse unknown required
 * tags and skip unknown optional tags. Future features add new tags without
 * bumping the packet version. */
#define MNM_LSW_EXT_COUNT_BYTES 4u
#define MNM_LSW_EXT_HEADER_BYTES 12u
enum { MNM_LSW_EXT_TAG, MNM_LSW_EXT_SIZE, MNM_LSW_EXT_FLAGS, MNM_LSW_EXT_HEADER_WORDS };
#define MNM_LSW_EXT_REQUIRED 1u
#define MNM_LSW_EXT_ALL_FLAGS 1u
#define MNM_LSW_EXT_MAX_SECTIONS 64u
#define MNM_LSW_EXT_MAX_BYTES 262144u

/* Tag 1 (required): global effect-blend toggle (0x6de6e1 != 0) plus per-effect
 * pre-traversal draw state in active-effect entity order. */
#define MNM_LSW_EXT_EFFECT_DRAW 1u
#define MNM_LSW_EFFECT_DRAW_HEADER 4u
#define MNM_LSW_EFFECT_BLEND_ENABLED 1u
enum { MNM_LSW_EF_KIND, MNM_LSW_EF_FLAGS, MNM_LSW_EF_WORDS };
#define MNM_LSW_EFFECT_DRAW_ROW (4u*MNM_LSW_EF_WORDS)
#define MNM_LSW_EF_LIT 1u
#define MNM_LSW_EF_VISIBLE 2u
#define MNM_LSW_EF_ALWAYS_VISIBLE 4u
#define MNM_LSW_EF_HEIGHT_CLIPPED 8u
#define MNM_LSW_EF_ALL_FLAGS 15u

/* Tag 2 (required): SM09 creature visual descriptors (afterimages, target
 * markers, selection corners, task icon, and vertical health bar). */
#define MNM_LSW_EXT_CREATURE_VISUAL 2u
#define MNM_LSW_CREATURE_VISUAL_HEADER 4u
#define MNM_LSW_CV_SUPPRESS_AFTERIMAGES 1u
enum {
    MNM_LSW_CV_FLAGS, MNM_LSW_CV_TASK,
    MNM_LSW_CV_ATTACH2_X, MNM_LSW_CV_ATTACH2_Y,
    MNM_LSW_CV_C0_X, MNM_LSW_CV_C0_Y,
    MNM_LSW_CV_C1_X, MNM_LSW_CV_C1_Y,
    MNM_LSW_CV_C2_X, MNM_LSW_CV_C2_Y,
    MNM_LSW_CV_C3_X, MNM_LSW_CV_C3_Y,
    MNM_LSW_CV_BAR_W, MNM_LSW_CV_BAR_H, MNM_LSW_CV_BAR_FILL,
    MNM_LSW_CV_WORDS
};
#define MNM_LSW_CREATURE_VISUAL_ROW (4u*MNM_LSW_CV_WORDS)
#define MNM_LSW_CV_HASTE 1u
#define MNM_LSW_CV_FLAG8C 2u
#define MNM_LSW_CV_TARGETED 4u
#define MNM_LSW_CV_ALLIED 8u
#define MNM_LSW_CV_HAS_BAR 16u
#define MNM_LSW_CV_HAS_ATTACH2 32u
#define MNM_LSW_CV_ALL_FLAGS 63u

/* Tag 3 (required): extended creature state (full 0..6 palette index, water
 * sink delta +0xcff, Levitate jitter flag, +0x821 shade reset, box-selection
 * eligibility, and primary history frame when +0x855 overrides display). */
#define MNM_LSW_EXT_CREATURE_EXT 3u
#define MNM_LSW_CREATURE_EXT_HEADER 4u
enum {
    MNM_LSW_CE_PALETTE, MNM_LSW_CE_WATER_SINK, MNM_LSW_CE_FLAGS,
    MNM_LSW_CE_HISTORY_FRAME, MNM_LSW_CE_WORDS
};
#define MNM_LSW_CREATURE_EXT_ROW (4u*MNM_LSW_CE_WORDS)
#define MNM_LSW_CE_LEVITATE_JITTER 1u
#define MNM_LSW_CE_RESET_SECONDARY_SHADE 2u
#define MNM_LSW_CE_ALIVE_OR_RAISE_DEAD 4u
#define MNM_LSW_CE_ALL_FLAGS 7u

/* Tag 4 (required): extended kind-8 particle records (Cure.spr 0x5c74fc,
 * Subvert.spr 0x5c7514, fading gibs 0x5c752c, and arbitrary-extent colour
 * and additive rectangles up to 64x64). */
#define MNM_LSW_EXT_PARTICLE_EXT 4u
enum {
    MNM_LSW_PE_CURE_ART, MNM_LSW_PE_CURE_FRAMES,
    MNM_LSW_PE_SUBVERT_ART, MNM_LSW_PE_SUBVERT_FRAMES,
    MNM_LSW_PE_COUNT, MNM_LSW_PE_HEADER_WORDS
};
#define MNM_LSW_PARTICLE_EXT_HEADER (4u*MNM_LSW_PE_HEADER_WORDS)
enum {
    MNM_LSW_PE_SLOT, MNM_LSW_PE_KIND, MNM_LSW_PE_FLAGS,
    MNM_LSW_PE_W0, MNM_LSW_PE_W1, MNM_LSW_PE_W2, MNM_LSW_PE_W3, MNM_LSW_PE_W4,
    MNM_LSW_PE_SHADE, MNM_LSW_PE_PALETTE, MNM_LSW_PE_PHASE,
    MNM_LSW_PE_PAYLOAD_WORDS, MNM_LSW_PE_ROW_WORDS
};
#define MNM_LSW_PARTICLE_EXT_ROW (4u*MNM_LSW_PE_ROW_WORDS)
#define MNM_LSW_PE_KIND_CURE 1u
#define MNM_LSW_PE_KIND_SUBVERT 2u
#define MNM_LSW_PE_KIND_FADING_GIB 3u
#define MNM_LSW_PE_KIND_COLOUR 4u
#define MNM_LSW_PE_KIND_ADDITIVE 5u
#define MNM_LSW_PE_MAX_DIM 64u

/* Tag 5 (required): kind-9 World trails (0x6cd792 / 0x6ddd30 Lines.spr). */
#define MNM_LSW_EXT_TRAILS 5u
#define MNM_LSW_TRAILS_MAX 1024u
enum { MNM_LSW_TR_ART, MNM_LSW_TR_FRAMES, MNM_LSW_TR_COUNT, MNM_LSW_TR_HEADER_WORDS };
#define MNM_LSW_TRAILS_HEADER (4u*MNM_LSW_TR_HEADER_WORDS)
enum {
    MNM_LSW_TR_X0, MNM_LSW_TR_Y0, MNM_LSW_TR_Z0,
    MNM_LSW_TR_X1, MNM_LSW_TR_Y1, MNM_LSW_TR_Z1,
    MNM_LSW_TR_FRAME, MNM_LSW_TR_SHADE, MNM_LSW_TR_PALETTE,
    MNM_LSW_TR_ROW_WORDS
};
#define MNM_LSW_TRAILS_ROW (4u*MNM_LSW_TR_ROW_WORDS)

/* Tag 6 (required): World scene controls (visibility pass gate 0x5e140c +
 * MAP+0x66ca/0x66ce, padded clip 0x6e1f70/0x6e1f74, high-res flag 0x6de6d5,
 * and rectangle box-selection 0x6903e8 == 3 + 0x690438..0x690444). */
#define MNM_LSW_EXT_SCENE_CONTROLS 6u
enum {
    MNM_LSW_SC_FLAGS, MNM_LSW_SC_CLIP_PAD_X, MNM_LSW_SC_CLIP_PAD_Y,
    MNM_LSW_SC_BOX_LEFT, MNM_LSW_SC_BOX_TOP, MNM_LSW_SC_BOX_RIGHT, MNM_LSW_SC_BOX_BOTTOM,
    MNM_LSW_SC_RESERVED, MNM_LSW_SC_WORDS
};
#define MNM_LSW_SCENE_CONTROLS_BYTES (4u*MNM_LSW_SC_WORDS)
#define MNM_LSW_SC_RUN_VISIBILITY 1u
#define MNM_LSW_SC_BOX_SELECT 2u
#define MNM_LSW_SC_HIGH_RES 4u
#define MNM_LSW_SC_ALL_FLAGS 7u

/* Tag 7 (required): active creature status overlays (0x4fa9c2..0x4fb590):
 * Haste/buff/poison/burn/sleep/shield/mounted/carried-item attachments. */
#define MNM_LSW_EXT_CREATURE_OVERLAYS 7u
#define MNM_LSW_CREATURE_OVERLAYS_MAX 1024u
#define MNM_LSW_CREATURE_OVERLAY_HEADER 4u
enum {
    MNM_LSW_CO_SLOT, MNM_LSW_CO_ART, MNM_LSW_CO_FRAMES, MNM_LSW_CO_FRAME,
    MNM_LSW_CO_FRAME_BYTES, MNM_LSW_CO_FRAME_HASH,
    MNM_LSW_CO_OFFSET_X, MNM_LSW_CO_OFFSET_Y,
    MNM_LSW_CO_PRIORITY, MNM_LSW_CO_KIND, MNM_LSW_CO_FLAGS, MNM_LSW_CO_RESERVED,
    MNM_LSW_CO_ROW_WORDS
};
#define MNM_LSW_CREATURE_OVERLAY_ROW (4u*MNM_LSW_CO_ROW_WORDS)
#define MNM_LSW_CO_NO_WRAP 1u
#define MNM_LSW_CO_AFTER_OWNER 2u
#define MNM_LSW_CO_EMIT_SHADOW 4u
#define MNM_LSW_CO_ALL_FLAGS 7u

#define MNM_LSW_EXTENSIBLE_BYTES (MNM_LSW_TERRAIN_TINT_BYTES + MNM_LSW_EXT_COUNT_BYTES + \
    MNM_LSW_EXT_MAX_BYTES)

#define MNM_LSW_PARTICLE_SHADOW_BYTES (MNM_LSW_PARTICLE_BYTES + \
    MNM_LSW_SHADOW_HEADER + MNM_LSW_SHADOW_ROWS*MNM_LSW_SHADOW_ROW)

static inline unsigned mnm_lsw_frame_hash(const unsigned char* data, unsigned size) {
    unsigned hash=2166136261u;
    for (unsigned i=0; i<size; ++i)
        hash=(hash^(i>=28 && i<32?0:data[i]))*16777619u;
    return hash;
}
