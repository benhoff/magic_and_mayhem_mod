#include "../../protocols/include/mnm/ai_evaluator_v1.h"
#include "quadratic_layer.h"

#include <algorithm>
#include <array>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif

namespace {
static_assert(MNM_AI_EVAL_DIMENSION == MNM_AI_LAYER_MAX);
static_assert(sizeof(float) == sizeof(uint32_t) && std::numeric_limits<float>::is_iec559 &&
              std::numeric_limits<float>::digits == 24);
static_assert(std::numeric_limits<double>::is_iec559 && std::numeric_limits<double>::digits == 53);

template <typename Result, typename Source>
Result bits(Source source) {
    static_assert(sizeof(Result) == sizeof(Source));
    Result result;
    std::memcpy(&result, &source, sizeof(result));
    return result;
}

bool invalid_fp(int flags) {
    return flags & (FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW | FE_UNDERFLOW);
}

bool activations(const MnmAiEvalLayerV1 &layer, const unsigned *features,
                 unsigned count, std::array<unsigned, MNM_AI_EVAL_DIMENSION> &values,
                 unsigned &inexact) {
    const float outside = bits<float>(layer.outside);
    if (!std::isfinite(outside) || std::feclearexcept(FE_ALL_EXCEPT))
        return false;
    for (unsigned i = 0; i < count; ++i) {
        const auto *node = layer.nodes + i * MNM_AI_EVAL_NODE_WORDS;
        const float location = bits<float>(node[0]);
        const float scale = bits<float>(node[1]);
        if (!std::isfinite(location) || !std::isfinite(scale) || scale <= 0)
            return false;
        const double centered = static_cast<double>(bits<int32_t>(features[i])) - location;
        const double scaled = (centered / scale) * 10.0;
        if (!std::isfinite(scaled) || scaled <= -0x1p31 || scaled >= 0x1p31)
            return false;
        const int bin = static_cast<int>(scaled);
        inexact |= scaled != static_cast<double>(bin);
        values[i] = bin < 0 ? bits<unsigned>(-outside) : bin >= 10 ? layer.outside : node[bin + 2];
    }
    const int flags = std::fetestexcept(FE_ALL_EXCEPT);
    inexact |= (flags & FE_INEXACT) != 0;
    return !invalid_fp(flags);
}

bool normalize(MnmAiEvaluatorV1 &eval, unsigned count, float minimum) {
    std::array<float, MNM_AI_EVAL_LAYERS> exp;
    double sum = 0;
    for (unsigned i = 0; i < count; ++i) {
        const double shifted = (static_cast<double>(bits<float>(eval.energy[i])) - minimum) * 0.5;
        const double weight = shifted >= 20 ? 0 : std::exp(-shifted);
        exp[i] = static_cast<float>(weight);
        sum += weight;
    }
    if (!std::isfinite(sum) || sum <= 0)
        return false;
    for (unsigned i = 0; i < count; ++i)
        eval.probability[i] = bits<unsigned>(static_cast<float>(exp[i] / sum));
    return true;
}
}

void mnm_ai_evaluate(MnmAiEvaluatorV1 *eval) {
    eval->accepted = 0;
    eval->normalized = 0;
    if (eval->slot >= MNM_AI_EVAL_SLOTS)
        return;
    const auto &model = eval->models[eval->slot];
    if (!model.dimension || model.dimension > MNM_AI_EVAL_DIMENSION ||
        model.layers < 2 || model.layers > MNM_AI_EVAL_LAYERS)
        return;
    float minimum = bits<float>(0x501502f9u);
    unsigned inexact = 0;
    std::array<unsigned, MNM_AI_EVAL_DIMENSION> values;
    for (unsigned i = 0; i < model.layers; ++i) {
        const auto &layer = model.layer[i];
        unsigned layer_inexact;
        if (!activations(layer, eval->features, model.dimension, values, inexact) ||
            !mnm_ai_energy_layer(model.dimension, values.data(), layer.weights,
                                 &eval->energy[i], &layer_inexact))
            return;
        inexact |= layer_inexact;
        minimum = std::min(minimum, bits<float>(eval->energy[i]));
    }
    eval->minimum = bits<unsigned>(minimum);
    eval->inexact = inexact;
    // The guest uses original normalization until it has an exact witness
    // for these results and the incoming x87 sticky flags.
    eval->normalized = normalize(*eval, model.layers, minimum);
    eval->accepted = 1;
}
