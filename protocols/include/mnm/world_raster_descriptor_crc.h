#ifndef MNM_WORLD_RASTER_DESCRIPTOR_CRC_H
#define MNM_WORLD_RASTER_DESCRIPTOR_CRC_H

#include "world_continuous_checksum.h"

/* Owned World batch version 6 changes only the per-raster digest. The batch
 * table digest still covers all 16-byte descriptors. The CRC input is the
 * canonical little-endian 96-byte draw header followed by its payload CRC. */
#define MNM_WORLD_BATCH_DESCRIPTOR_CRC_V6 6u

static inline unsigned mnm_world_descriptor_crc32c(const unsigned *fields,
                                                   unsigned payload_crc) {
  unsigned char bytes[100];
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#if defined(__clang__)
  __builtin_memcpy_inline(bytes, fields, 96);
#else
  __builtin_memcpy(bytes, fields, 96);
#endif
#else
  for (unsigned i = 0; i < 24; ++i)
    for (unsigned byte = 0; byte < 4; ++byte)
      bytes[i * 4 + byte] = (unsigned char)(fields[i] >> (byte * 8));
#endif
  for (unsigned byte = 0; byte < 4; ++byte)
    bytes[96 + byte] = (unsigned char)(payload_crc >> (byte * 8));
  return mnm_cont_crc32c(bytes, sizeof(bytes));
}

#endif
