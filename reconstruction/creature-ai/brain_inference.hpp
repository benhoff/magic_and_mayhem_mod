#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <vector>
namespace mnm::reconstruction::combat {
// Owned numeric model; independent of asset IO and original packed containers.
struct BrainInferenceLayer {
  float observations = 0, outside = 0;
  std::vector<std::array<float, 12>> nodes;
  std::vector<float> matrix;
};
struct BrainInferenceModel {
  unsigned key = 0, dimension = 0;
  std::vector<BrainInferenceLayer> layers;
};
struct CompiledBrainInference {
  struct RowSpan {
    unsigned begin = 0, end = 0;
  };
  struct NonZeroEntry {
    unsigned column = 0;
    double weight = 0.0;
  };
  struct Layer {
    float observations = 0.0f, outside = 0.0f;
    std::vector<std::array<float, 12>> nodes;
    std::vector<RowSpan> rows;
    std::vector<NonZeroEntry> entries;
  };
  unsigned dimension = 0;
  unsigned activeLayers = 0;
  std::vector<Layer> layers;
};
void validateBrainInference(const BrainInferenceModel &);
CompiledBrainInference compileBrainInference(const BrainInferenceModel &);
std::vector<float> inferOwnerTaskCompiled(const CompiledBrainInference &,
                                          const std::int32_t *features,
                                          std::size_t count);
std::vector<float> inferOwnerTask(const BrainInferenceModel &,
                                  const std::vector<std::int32_t> &features);
// Exact 0x004766b0 Brain::Infer store lifecycle (1-2KB #47 G01 & G02):
//   - Missing model key (0x004767c2): lazily allocates & inserts a default
//     untrained model matching features.size() and defaultLayerCount.
//   - Feature-dimension mismatch (0x0047674c): resets & rebuilds the model
//     for the current feature dimension instead of throwing.
struct BrainInferenceStoreOutcome {
  std::vector<float> probabilities;
  bool lazyInserted = false;
  bool rebuiltOnDimensionMismatch = false;
};
BrainInferenceStoreOutcome inferOwnerTaskWithModelStore(
    unsigned modelKey, const std::vector<std::int32_t> &features,
    std::map<unsigned, BrainInferenceModel> &models,
    unsigned defaultLayerCount = 3u);
// 414ff0 followed by 40edb0, with a present commander and explicit task
// percent.
float ownerTaskValue(const std::array<float, 3> &probabilities,
                     const std::array<float, 3> &weights, int percent = 100);
} // namespace mnm::reconstruction::combat
