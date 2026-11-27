#ifndef MNM_CONT_CRC32C_H
#define MNM_CONT_CRC32C_H
#if defined(__aarch64__) && defined(__linux__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#include <arm_acle.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#endif
/* Standard reflected CRC-32C (Castagnoli), init/final xor0xffffffff. This is
 * corruption detection, not authentication. Byte order is fixed regardless of
 * host alignment. The portable implementation is also the independent oracle.
 */
static inline unsigned mnm_cont_crc32c_portable(const unsigned char *p,
                                                unsigned n) {
  unsigned h = ~0u;
  while (n--) {
    h ^= *p++;
    for (unsigned k = 0; k < 8; ++k)
      h = (h >> 1) ^ (0x82f63b78u & (0u - (h & 1u)));
  }
  return ~h;
}
#if defined(__i386__) || (defined(__aarch64__) && defined(__linux__) && \
                         __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
enum { MNM_CRC32C_LANE_BYTES = 2048 };

/* Each column is one input bit advanced across 2048 zero bytes in the
 * reflected Castagnoli recurrence. The same transform joins either pair
 * of adjacent lanes. Lane 0 inherits the previous state; lanes 1 and 2
 * start at zero so the transform can XOR them into the continuing state. */
static inline unsigned mnm_cont_crc32c_advance_lane(unsigned state) {
  static const unsigned columns[32] = {
      0xf7506984u, 0xeb4ca5f9u, 0xd3753d03u, 0xa3060cf7u,
      0x43e06f1fu, 0x87c0de3eu, 0x0a6dca8du, 0x14db951au,
      0x29b72a34u, 0x536e5468u, 0xa6dca8d0u, 0x48552751u,
      0x90aa4ea2u, 0x24b8ebb5u, 0x4971d76au, 0x92e3aed4u,
      0x202b2b59u, 0x405656b2u, 0x80acad64u, 0x04b52c39u,
      0x096a5872u, 0x12d4b0e4u, 0x25a961c8u, 0x4b52c390u,
      0x96a58720u, 0x28a778b1u, 0x514ef162u, 0xa29de2c4u,
      0x40d7b379u, 0x81af66f2u, 0x06b2bb15u, 0x0d65762au,
  };
  unsigned result = 0;
  for (unsigned bit = 0; bit < 32; ++bit) {
    result ^= columns[bit] & (0u - (state & 1u));
    state >>= 1;
  }
  return result;
}
#endif

#if defined(__aarch64__) && defined(__linux__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
/* The host transport verifies multi-megabyte World envelopes. Use separate
 * dependency chains on large inputs and the same Castagnoli join as PE32. */
__attribute__((target("+crc")))
static inline unsigned mnm_cont_crc32c_arm64(const unsigned char *p, unsigned n) {
  unsigned h = ~0u;
  while (n >= 3 * MNM_CRC32C_LANE_BYTES) {
    unsigned middle = 0, last = 0;
    for (unsigned offset = 0; offset < MNM_CRC32C_LANE_BYTES; offset += 8) {
      unsigned long long first_word, middle_word, last_word;
      __builtin_memcpy(&first_word, p + offset, sizeof(first_word));
      __builtin_memcpy(&middle_word, p + offset + MNM_CRC32C_LANE_BYTES,
                       sizeof(middle_word));
      __builtin_memcpy(&last_word, p + offset + 2 * MNM_CRC32C_LANE_BYTES,
                       sizeof(last_word));
      h = __crc32cd(h, first_word);
      middle = __crc32cd(middle, middle_word);
      last = __crc32cd(last, last_word);
    }
    h = mnm_cont_crc32c_advance_lane(mnm_cont_crc32c_advance_lane(h) ^ middle) ^ last;
    p += 3 * MNM_CRC32C_LANE_BYTES;
    n -= 3 * MNM_CRC32C_LANE_BYTES;
  }
  while (n >= 8) {
    unsigned long long word;
    __builtin_memcpy(&word, p, sizeof(word));
    h = __crc32cd(h, word);
    p += 8;
    n -= 8;
  }
  while (n--)
    h = __crc32cb(h, *p++);
  return ~h;
}
#endif

#if defined(__i386__)
static inline unsigned mnm_cont_crc32c_lanes(unsigned state, const unsigned char *p) {
  unsigned middle = 0, last = 0;
  for (unsigned offset = 0; offset < MNM_CRC32C_LANE_BYTES; offset += 4) {
    /* The packed alias gives the instructions three unaligned DWORD inputs
     * straight from the checked extent, without spills to a scratch stack. */
    struct __attribute__((packed, may_alias)) Word { unsigned value; };
    const struct Word *lane = (const struct Word *)(p + offset);
    enum { LANE_WORDS = MNM_CRC32C_LANE_BYTES / 4 };
    __asm__("crc32l %3, %0; crc32l %4, %1; crc32l %5, %2"
            : "+&r"(state), "+&r"(middle), "+r"(last)
            : "m"(lane[0].value), "m"(lane[LANE_WORDS].value),
              "m"(lane[2 * LANE_WORDS].value));
  }
  return mnm_cont_crc32c_advance_lane(mnm_cont_crc32c_advance_lane(state) ^ middle) ^ last;
}
#endif
#if defined(__i386__) || defined(__x86_64__)
static inline unsigned mnm_cont_crc32c_hardware(const unsigned char *p,
                                                unsigned n) {
  unsigned h = ~0u;
#if defined(__x86_64__)
  unsigned long long wide = h;
  while (n >= 8) {
    unsigned long long w = 0;
    __builtin_memcpy(&w, p, sizeof(w));
    __asm__("crc32q %1, %0" : "+r"(wide) : "r"(w));
    p += 8;
    n -= 8;
  }
  h = (unsigned)wide;
#else
  while (n >= 3 * MNM_CRC32C_LANE_BYTES) {
    h = mnm_cont_crc32c_lanes(h, p);
    p += 3 * MNM_CRC32C_LANE_BYTES;
    n -= 3 * MNM_CRC32C_LANE_BYTES;
  }
#endif
  while (n >= 4) {
    const unsigned w = p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 |
                       (unsigned)p[3] << 24;
    __asm__("crc32l %1, %0" : "+r"(h) : "r"(w));
    p += 4;
    n -= 4;
  }
  while (n--)
    __asm__("crc32b %1, %0" : "+r"(h) : "r"(*p++));
  return ~h;
}
#endif
static inline int mnm_cont_crc32c_accelerated(void) {
#if defined(__i386__) || defined(__x86_64__)
  static unsigned capability;
  unsigned ready = __atomic_load_n(&capability, __ATOMIC_ACQUIRE);
  if (!ready) {
    unsigned a = 1, b, c, d;
    __asm__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    ready = c & (1u << 20) ? 2u : 1u;
    __atomic_store_n(&capability, ready, __ATOMIC_RELEASE);
  }
  return ready == 2;
#elif defined(__aarch64__) && defined(__linux__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  static unsigned capability;
  unsigned ready = __atomic_load_n(&capability, __ATOMIC_ACQUIRE);
  if (!ready) {
    ready = getauxval(AT_HWCAP) & HWCAP_CRC32 ? 2u : 1u;
    __atomic_store_n(&capability, ready, __ATOMIC_RELEASE);
  }
  return ready == 2;
#else
  return 0;
#endif
}

static inline unsigned mnm_cont_crc32c(const unsigned char *p, unsigned n) {
#if defined(__i386__) || defined(__x86_64__)
  if (mnm_cont_crc32c_accelerated())
    return mnm_cont_crc32c_hardware(p, n);
#elif defined(__aarch64__) && defined(__linux__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  if (mnm_cont_crc32c_accelerated())
    return mnm_cont_crc32c_arm64(p, n);
#endif
  return mnm_cont_crc32c_portable(p, n);
}
#endif
