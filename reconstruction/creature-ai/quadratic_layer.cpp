#include "quadratic_layer.h"

#include <array>
#include <cfenv>
#include <cstring>
#include <limits>

#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif

namespace {
static_assert(sizeof(float) == sizeof(uint32_t) && std::numeric_limits<float>::is_iec559 &&
              std::numeric_limits<float>::digits == 24);
static_assert(std::numeric_limits<double>::is_iec559 && std::numeric_limits<double>::digits == 53);

float decode(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

uint32_t encode(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

bool operand(uint32_t bits) {
    const uint32_t magnitude = bits & 0x7fffffff;
    return magnitude == 0 || (magnitude >= 0x00800000 && magnitude < 0x7f800000);
}

bool score_bin(float score) {
    const uint32_t magnitude = encode(score) & 0x7fffffff;
    return magnitude >= 0x01000000 && magnitude < 0x7f000000;
}
}

int mnm_ai_energy_layer(unsigned count, const uint32_t *values, const uint32_t *matrix,
                        uint32_t *result, uint32_t *inexact) {
    if (count == 0 || count > MNM_AI_LAYER_MAX || std::feclearexcept(FE_ALL_EXCEPT))
        return 0;

    std::array<double, MNM_AI_LAYER_MAX> activations;
    for (unsigned i = 0; i < count; ++i) {
        if (!operand(values[i]))
            return 0;
        activations[i] = decode(values[i]);
    }

    float score = 0;
    for (unsigned row = 0; row < count; ++row) {
        const double factor = activations[row];
        const uint32_t *weights = matrix + row * count;
        bool valid = true;
        for (unsigned col = 0; col < count; ++col) {
            const uint32_t weight = weights[col];
            const double product = static_cast<double>(decode(weight)) * activations[col];
            const double weighted = product * factor;
            score = static_cast<float>(weighted + static_cast<double>(score));
            valid &= operand(weight);
            valid &= score_bin(score);
        }
        if (!valid)
            return 0;
    }

    const int raised = std::fetestexcept(FE_ALL_EXCEPT);
    if (raised & (FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW | FE_UNDERFLOW))
        return 0;
    *result = encode(score);
    *inexact = (raised & FE_INEXACT) != 0;
    return 1;
}
