#include "brain_inference.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
namespace mnm::reconstruction::combat {
namespace {
#if defined(__i386__) || defined(__x86_64__)
using InferenceReal = long double;
#else
// On non-x86 targets such as Linux ARM64, long double is software-emulated
// IEEE-754 binary128. Hardware binary64 holds every float32*float32 product
// exactly (48 <= 53 significand bits) and avoids soft-float emulation in the
// quadratic energy loop while preserving exact per-step float32 rounding.
using InferenceReal = double;
#endif
InferenceReal exponential(InferenceReal value) {
#if defined(__i386__) || defined(__x86_64__)
  // Same x87 exp reduction as the original (rounding mode is round-to-nearest).
  long double out;
  asm volatile("fldl2e; fmulp; fld %%st(0); frndint; fxch; fsub %%st(1), "
               "%%st(0); f2xm1; fld1; faddp; fscale; fstp %%st(1)"
               : "=t"(out)
               : "0"(value));
  return out;
#else
  return std::exp(value);
#endif
}
} // namespace
void validateBrainInference(const BrainInferenceModel &m) {
  if (!m.dimension || m.dimension > 128 || m.layers.empty() ||
      m.layers.size() > 64)
    throw std::invalid_argument("owner brain model dimensions");
  for (const auto &l : m.layers) {
    if (l.nodes.size() != m.dimension ||
        l.matrix.size() != m.dimension * m.dimension ||
        !std::isfinite(l.observations) || !std::isfinite(l.outside))
      throw std::invalid_argument("owner brain layer dimensions");
    std::uint32_t nonFiniteNode = 0u;
    std::uint32_t badScale = 0u;
    for (const auto &n : l.nodes) {
      for (float f : n) {
        std::uint32_t bits = 0u;
        std::memcpy(&bits, &f, sizeof(bits));
        nonFiniteNode |= static_cast<std::uint32_t>((bits & 0x7f800000u) == 0x7f800000u);
      }
      badScale |= static_cast<std::uint32_t>(n[1] <= 0.0f);
    }
    if (nonFiniteNode != 0u)
      throw std::invalid_argument("owner brain nonfinite node");
    if (badScale != 0u)
      throw std::invalid_argument("owner brain node scale");
    std::uint32_t nonFinite = 0u;
    for (float f : l.matrix) {
      std::uint32_t bits = 0u;
      std::memcpy(&bits, &f, sizeof(bits));
      nonFinite |= static_cast<std::uint32_t>((bits & 0x7f800000u) == 0x7f800000u);
    }
    if (nonFinite != 0u)
      throw std::invalid_argument("owner brain nonfinite matrix");
  }
}
CompiledBrainInference compileBrainInference(const BrainInferenceModel &m) {
  validateBrainInference(m);
  CompiledBrainInference compiled;
  compiled.dimension = m.dimension;
  compiled.layers.reserve(m.layers.size());
  for (const auto &l : m.layers) {
    if (l.observations > 0)
      ++compiled.activeLayers;
    CompiledBrainInference::Layer cl;
    cl.observations = l.observations;
    cl.outside = l.outside;
    cl.nodes = l.nodes;
    cl.binEquiv.resize(m.dimension);
    for (unsigned i = 0; i < m.dimension; ++i) {
      const auto &n = l.nodes[i];
      std::array<std::uint32_t, 12> bits{};
      auto floatBits = [](float f) {
        std::uint32_t b = 0;
        std::memcpy(&b, &f, sizeof(b));
        return b;
      };
      bits[0] = floatBits(-l.outside);
      for (unsigned b = 0; b < 10u; ++b)
        bits[b + 1u] = floatBits(n[b + 2u]);
      bits[11] = floatBits(l.outside);
      for (unsigned b = 0; b < 12u; ++b) {
        std::uint8_t cls = std::uint8_t(b);
        for (unsigned prev = 0; prev < b; ++prev) {
          if (bits[prev] == bits[b]) {
            cls = std::uint8_t(prev);
            break;
          }
        }
        cl.binEquiv[i][b] = cls;
      }
    }
    cl.rows.resize(m.dimension);
    // Exact CSR representation of non-zero entries in ascending (row, column) order.
    std::size_t nnz = 0;
    for (float w : l.matrix)
      if (w != 0.0f)
        ++nnz;
    if (nnz == std::size_t(m.dimension) * m.dimension) {
      cl.dense = true;
      cl.denseMatrix = l.matrix;
    } else {
      cl.entries.reserve(nnz);
      for (unsigned row = 0; row < m.dimension; ++row) {
        const unsigned begin = unsigned(cl.entries.size());
        const float *matrixRow = l.matrix.data() + std::size_t(row) * m.dimension;
        for (unsigned column = 0; column < m.dimension; ++column) {
          const float w = matrixRow[column];
          if (w != 0.0f)
            cl.entries.push_back({column, static_cast<double>(w)});
        }
        cl.rows[row] = {begin, unsigned(cl.entries.size())};
      }
    }
    compiled.layers.push_back(std::move(cl));
  }
  return compiled;
}
void quantizeCompiledBrainFeatures(const CompiledBrainInference &m,
                                   const std::int32_t *features,
                                   std::size_t count,
                                   std::uint8_t *eqBinsOut,
                                   float *valuesOut) {
  if (count != m.dimension || m.dimension == 0 || m.dimension > 128u ||
      m.layers.empty())
    throw std::invalid_argument("owner brain feature dimensions");
  const unsigned dim = m.dimension;
  for (std::size_t li = 0; li < m.layers.size(); ++li) {
    const auto &l = m.layers[li];
    std::uint8_t *bins = eqBinsOut ? (eqBinsOut + li * dim) : nullptr;
    float *vals = valuesOut + li * dim;
    for (unsigned i = 0; i < dim; ++i) {
      const auto &n = l.nodes[i];
      const InferenceReal scaled =
          (static_cast<InferenceReal>(features[i]) - n[0]) / n[1] * InferenceReal(10);
      if (!std::isfinite(scaled) || scaled <= InferenceReal(-0x1p31) ||
          scaled >= InferenceReal(0x1p31))
        throw std::invalid_argument("owner brain feature conversion bound");
      const int bin = int(scaled);
      const unsigned slot = bin < 0 ? 0u : (bin >= 10 ? 11u : unsigned(bin) + 1u);
      if (bins)
        bins[i] = l.binEquiv[i][slot];
      vals[i] = bin < 0     ? -l.outside
                : bin >= 10 ? l.outside
                            : n[unsigned(bin) + 2];
    }
  }
}
std::vector<float> inferOwnerTaskCompiledFromValues(
    const CompiledBrainInference &m, const float *layerValues) {
  if (m.dimension == 0 || m.dimension > 128u || m.layers.empty())
    throw std::invalid_argument("owner brain feature dimensions");
  if (m.activeLayers < 2u)
    return std::vector<float>(m.layers.size(), float(1.L / m.layers.size()));
  const unsigned dim = m.dimension;
  std::vector<float> scores;
  scores.reserve(m.layers.size());
  std::array<InferenceReal, 128> values{};
  std::array<unsigned, 128> nzIdx{};
  std::array<InferenceReal, 128> nzVal{};
  float minimum = 1e10f;
  for (std::size_t li = 0; li < m.layers.size(); ++li) {
    const auto &l = m.layers[li];
    const float *vals = layerValues + li * dim;
    unsigned nzCount = 0;
    for (unsigned i = 0; i < dim; ++i) {
      const InferenceReal v = static_cast<InferenceReal>(vals[i]);
      values[i] = v;
      if (v != InferenceReal(0)) {
        nzIdx[nzCount] = i;
        nzVal[nzCount] = v;
        ++nzCount;
      }
    }
#if defined(__i386__) || defined(__x86_64__)
    volatile float score = 0;
#else
    float score = 0;
#endif
    if (l.dense) {
      const float *mat = l.denseMatrix.data();
      if (nzCount == dim) {
        for (unsigned row = 0; row < dim; ++row) {
          const InferenceReal rowValue = values[row];
          const float *mRow = mat + std::size_t(row) * dim;
          for (unsigned col = 0; col < dim; ++col) {
            score = float(
                static_cast<InferenceReal>(mRow[col]) * values[col] * rowValue +
                static_cast<InferenceReal>(score));
          }
        }
      } else {
        for (unsigned r = 0; r < nzCount; ++r) {
          const InferenceReal rowValue = nzVal[r];
          const float *mRow = mat + std::size_t(nzIdx[r]) * dim;
          for (unsigned c = 0; c < nzCount; ++c) {
            score = float(
                static_cast<InferenceReal>(mRow[nzIdx[c]]) * nzVal[c] * rowValue +
                static_cast<InferenceReal>(score));
          }
        }
      }
    } else {
      const auto *entries = l.entries.data();
      for (unsigned r = 0; r < nzCount; ++r) {
        const unsigned row = nzIdx[r];
        const InferenceReal rowValue = nzVal[r];
        const auto span = l.rows[row];
        for (unsigned k = span.begin; k < span.end; ++k) {
          const InferenceReal cv = values[entries[k].column];
          if (cv == InferenceReal(0))
            continue;
          score = float(
              static_cast<InferenceReal>(entries[k].weight) * cv * rowValue +
              static_cast<InferenceReal>(score));
        }
      }
    }
    if (!std::isfinite(float(score)))
      throw std::invalid_argument("owner brain energy overflow");
    minimum = std::min(minimum, float(score));
    scores.push_back(float(score));
  }
  InferenceReal sum = 0;
  for (auto &score : scores) {
    const InferenceReal shifted =
        (static_cast<InferenceReal>(score) - minimum) * InferenceReal(0.5);
    const InferenceReal exp = shifted >= InferenceReal(20) ? 0 : exponential(-shifted);
    score = float(exp);
    sum += exp;
  }
  if (!std::isfinite(sum) || sum <= 0)
    throw std::invalid_argument("owner brain normalization");
  for (auto &score : scores)
    score = float(static_cast<InferenceReal>(score) / sum);
  return scores;
}
std::vector<float> inferOwnerTaskCompiled(const CompiledBrainInference &m,
                                          const std::int32_t *features,
                                          std::size_t count) {
  if (count != m.dimension || m.dimension == 0 || m.dimension > 128u ||
      m.layers.empty())
    throw std::invalid_argument("owner brain feature dimensions");
  if (m.activeLayers < 2u)
    return std::vector<float>(m.layers.size(), float(1.L / m.layers.size()));
  std::vector<float> layerValues(m.layers.size() * m.dimension);
  quantizeCompiledBrainFeatures(m, features, count, nullptr, layerValues.data());
  return inferOwnerTaskCompiledFromValues(m, layerValues.data());
}
std::vector<float> inferOwnerTask(const BrainInferenceModel &m,
                                  const std::vector<std::int32_t> &features) {
  validateBrainInference(m);
  if (features.size() != m.dimension)
    throw std::invalid_argument("owner brain feature dimensions");
  if (std::count_if(m.layers.begin(), m.layers.end(),
                    [](const auto &l) { return l.observations > 0; }) < 2)
    return std::vector<float>(m.layers.size(), float(1.L / m.layers.size()));
  std::vector<float> scores;
  scores.reserve(m.layers.size());
  std::array<float, 128> values{};
  float minimum = 1e10f;
  for (const auto &l : m.layers) {
    for (unsigned i = 0; i < m.dimension; ++i) {
      const auto &n = l.nodes[i];
      const InferenceReal scaled =
          (static_cast<InferenceReal>(features[i]) - n[0]) / n[1] * InferenceReal(10);
      // 59bee0 truncates to a signed64 result, returning its low signed DWORD.
      // Native admission rejects ranges that cannot be interpreted safely.
      if (!std::isfinite(scaled) || scaled <= InferenceReal(-0x1p31) ||
          scaled >= InferenceReal(0x1p31))
        throw std::invalid_argument("owner brain feature conversion bound");
      int bin = int(scaled);
      values[i] = bin < 0     ? -l.outside
                  : bin >= 10 ? l.outside
                              : n[unsigned(bin) + 2];
    }
#if defined(__i386__) || defined(__x86_64__)
    volatile float score = 0;
#else
    float score = 0;
#endif
    for (unsigned row = 0; row < m.dimension; ++row) {
      const float rv = values[row];
      if (rv == 0.0f)
        continue;
      const InferenceReal rowValue = static_cast<InferenceReal>(rv);
      const float *matrixRow = l.matrix.data() + row * m.dimension;
      for (unsigned column = 0; column < m.dimension; ++column) {
        const float w = matrixRow[column];
        const float cv = values[column];
        if (w == 0.0f || cv == 0.0f)
          continue;
        score = float(
            static_cast<InferenceReal>(w) *
                static_cast<InferenceReal>(cv) * rowValue +
            static_cast<InferenceReal>(score));
      }
    }
    if (!std::isfinite(float(score)))
      throw std::invalid_argument("owner brain energy overflow");
    minimum = std::min(minimum, float(score));
    scores.push_back(float(score));
  }
  InferenceReal sum = 0;
  for (auto &score : scores) {
    const InferenceReal shifted =
        (static_cast<InferenceReal>(score) - minimum) * InferenceReal(0.5);
    const InferenceReal exp = shifted >= InferenceReal(20) ? 0 : exponential(-shifted);
    score = float(exp);
    sum += exp;
  }
  if (!std::isfinite(sum) || sum <= 0)
    throw std::invalid_argument("owner brain normalization");
  for (auto &score : scores)
    score = float(static_cast<InferenceReal>(score) / sum);
  return scores;
}
BrainInferenceStoreOutcome inferOwnerTaskWithModelStore(
    unsigned modelKey, const std::vector<std::int32_t> &features,
    std::map<unsigned, BrainInferenceModel> &models,
    unsigned defaultLayerCount) {
  if (features.empty() || features.size() > 128u || defaultLayerCount == 0u ||
      defaultLayerCount > 64u)
    throw std::invalid_argument("owner brain store feature/layer dimensions");
  auto makeDefaultModel = [&](unsigned key, unsigned dim, unsigned layers) {
    BrainInferenceModel m{};
    m.key = key;
    m.dimension = dim;
    m.layers.resize(layers);
    for (auto &layer : m.layers) {
      layer.observations = 0.0f;
      layer.outside = 0.0f;
      layer.nodes.resize(dim);
      for (auto &node : layer.nodes) {
        node.fill(0.0f);
        node[1] = 1.0f;
      }
      layer.matrix.assign(std::size_t(dim) * std::size_t(dim), 0.0f);
    }
    return m;
  };

  BrainInferenceStoreOutcome out{};
  auto it = models.find(modelKey);
  if (it == models.end()) {
    // Exact 0x004767c2: lazy insert default untrained model.
    it = models.emplace(
        modelKey, makeDefaultModel(modelKey, unsigned(features.size()), defaultLayerCount)).first;
    out.lazyInserted = true;
  } else if (it->second.dimension != features.size()) {
    // Exact 0x0047674c: rebuild/reset mismatched model rather than failing.
    const unsigned layers =
        it->second.layers.empty() ? defaultLayerCount : unsigned(it->second.layers.size());
    it->second = makeDefaultModel(modelKey, unsigned(features.size()), layers);
    out.rebuiltOnDimensionMismatch = true;
  }
  out.probabilities = inferOwnerTask(it->second, features);
  return out;
}
float ownerTaskValue(const std::array<float, 3> &p,
                     const std::array<float, 3> &w, int percent) {
  for (float f : p)
    if (!std::isfinite(f) || f < 0 || f > 1)
      throw std::invalid_argument("owner task probability");
  for (float f : w)
    if (!std::isfinite(f))
      throw std::invalid_argument("owner task weight");
  if (percent < 0 || percent > 10000)
    throw std::invalid_argument("owner task percentage");
  // The exact upper cap is pinned by the discovery table and direct test.
  float value =
      float(std::min(.999L, static_cast<long double>(w[2]) * p[2] -
                                static_cast<long double>(w[0]) * p[0]));
  if (percent != 100) {
    // Hexadecimal preserves the pinned float's value even under i386 C++
    // excess-precision constant folding (a decimal .01f cast is insufficient).
    const long double scaled =
        (static_cast<long double>(value) + 1.L) * percent * 0x1.47ae14p-7L -
        1.L;
    value = float(scaled);
    if (scaled >= 1)
      value = .999f;
    if (value < -1)
      value = -1;
  }
  return value;
}
} // namespace mnm::reconstruction::combat
