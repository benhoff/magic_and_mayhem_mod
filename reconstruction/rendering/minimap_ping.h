#pragma once
#include <stdint.h>

/* No-CD 0x556380 draws a midpoint circle in minimap coordinates. The
 * original halves the vertical radius and clips each point to the diamond. */
typedef int (*MnmPingPoint)(void* context, int32_t x, int32_t y);

/* An interior ring needs only a row binding for y +/- phase/2. Every
 * ordered write (including duplicates) fits the unclipped bounding box. */
static inline uint32_t mnm_minimap_ping_interior_count(int32_t x, int32_t y,
                                                       int32_t phase, int32_t radius) {
    static const uint8_t writes[] = {4, 4, 12, 16, 24, 28, 32, 40, 44, 52, 56, 64, 68, 72, 80, 84};
    if (x < -256 || x > 256 || y < 0 || y > 256 ||
        phase < 0 || phase > 15 || radius < 0 || radius > 256)
        return 0;
    const int32_t dy = y - radius;
    const int32_t widestX = (x < 0 ? -x : x) + phase;
    const int32_t narrowest = 2 * (radius - (dy < 0 ? -dy : dy) - phase / 2);
    return widestX < narrowest ? writes[phase] : 0;
}

static inline int mnm_ping_point(MnmPingPoint point, void* context,
                                 int32_t radius, int32_t x, int32_t y) {
    const int32_t dy = y - radius;
    const int32_t width = 2 * (radius - (dy < 0 ? -dy : dy));
    return x <= -width || x >= width || point(context, x, y);
}

static inline int mnm_minimap_ping(int32_t x, int32_t y, int32_t phase, int32_t radius,
                                  MnmPingPoint point, void* context) {
    if (x < -256 || x > 256 || y < 0 || y > 256 ||
        phase < 0 || phase > 15 || radius < 0 || radius > 256)
        return 0;
    if (!mnm_ping_point(point, context, radius, x, y + phase / 2) ||
        !mnm_ping_point(point, context, radius, x, y - phase / 2) ||
        !mnm_ping_point(point, context, radius, x + phase, y) ||
        !mnm_ping_point(point, context, radius, x - phase, y))
        return 0;

    int32_t remaining = phase;
    int32_t error = 0;
    for (int32_t step = 1; step <= remaining; ++step) {
        error += 2 * step - 1;
        if (2 * error > 2 * remaining - 1) {
            error -= 2 * remaining - 1;
            --remaining;
        }
        if (step > remaining) break;
        if (!mnm_ping_point(point, context, radius, x + step, y + remaining / 2) ||
            !mnm_ping_point(point, context, radius, x - step, y + remaining / 2) ||
            !mnm_ping_point(point, context, radius, x + step, y - remaining / 2) ||
            !mnm_ping_point(point, context, radius, x - step, y - remaining / 2))
            return 0;
        if (step < remaining &&
            (!mnm_ping_point(point, context, radius, x + remaining, y + step / 2) ||
             !mnm_ping_point(point, context, radius, x - remaining, y + step / 2) ||
             !mnm_ping_point(point, context, radius, x + remaining, y - step / 2) ||
             !mnm_ping_point(point, context, radius, x - remaining, y - step / 2)))
            return 0;
    }
    return 1;
}
