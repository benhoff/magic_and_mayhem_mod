#ifndef MNM_WORLD_DESCRIPTOR_CAPABILITY_V1_H
#define MNM_WORLD_DESCRIPTOR_CAPABILITY_V1_H

#include "world_continuous_v4.h"
#include "world_raster_descriptor_crc.h"

/* Optional host offer beside the continuous mapping. Older peers use the
 * unchanged mapping and ignore this file. The guest accepts the offer for
 * this session by submitting a version 6 batch. */
#define MNM_WORLD_DESCRIPTOR_CAP_SUFFIX ".descriptor-crc-v1"
#define MNM_WORLD_DESCRIPTOR_CAP_MAGIC "MNMDCR01"
#define MNM_WORLD_DESCRIPTOR_CAP_BYTES 24u

static inline void mnm_world_descriptor_cap_encode(unsigned char *p,
                                                   unsigned nonce_low,
                                                   unsigned nonce_high) {
  for (unsigned i = 0; i < 8; ++i)
    p[i] = (unsigned char)MNM_WORLD_DESCRIPTOR_CAP_MAGIC[i];
  mnm_ack_put(p, 2, MNM_WORLD_BATCH_DESCRIPTOR_CRC_V6);
  mnm_ack_put(p, 3, MNM_WORLD_DESCRIPTOR_CAP_BYTES);
  mnm_ack_put(p, 4, nonce_low);
  mnm_ack_put(p, 5, nonce_high);
}

static inline int mnm_world_descriptor_cap_valid(const unsigned char *p,
                                                 unsigned size,
                                                 unsigned nonce_low,
                                                 unsigned nonce_high) {
  if (size != MNM_WORLD_DESCRIPTOR_CAP_BYTES || !(nonce_low | nonce_high))
    return 0;
  unsigned char expected[MNM_WORLD_DESCRIPTOR_CAP_BYTES];
  mnm_world_descriptor_cap_encode(expected, nonce_low, nonce_high);
  for (unsigned i = 0; i < size; ++i)
    if (p[i] != expected[i])
      return 0;
  return 1;
}

#endif
