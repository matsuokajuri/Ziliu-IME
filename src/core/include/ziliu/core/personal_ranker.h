#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Personal adjustment for Cassotis' short-word choice ranker.
//
// Cassotis ranks short-word candidate groups with a LightGBM lambdarank tree
// ensemble (nc_short_context_gbdt / nc_short_with_context_gbdt). The stock
// trees stay untouched; this model is a small boosted ensemble trained on the
// user's own selections whose output is ADDED to the stock score of every
// candidate ("continued boosting" from the stock model's scores). The Windows
// host loads it with --personal-ranker; the format below is parsed by the
// Pascal unit nc_personal_ranker.pas with the same rules.
//
// File format (UTF-8/ASCII, LF):
//   ziliu-personal-ranker v1
//   features 37
//   trees <T>                 0 <= T <= kMaximumTrees
//   tree <M>                  repeated T times, 1 <= M <= kMaximumNodes
//   s <feature> <threshold> <left> <right>   split: x[feature] <= threshold -> left
//   l <value>                                 leaf, |value| <= kMaximumLeaf
//   end
// Node 0 is the root; a split's children index nodes of the same tree with
// own < left, right < M. Anything else rejects the whole file.
namespace ziliu::core::ranker {

// 36 detail features of nc_char_lm_choose_short (feature order there) plus
// one: 1 when the group was ranked with a left context, else 0.
inline constexpr std::size_t kFeatureCount = 37;
inline constexpr std::size_t kMaximumTrees = 256;
inline constexpr std::size_t kMaximumNodes = 255;
inline constexpr double kMaximumLeaf = 4.0;
// The summed adjustment is clamped so a bad model can only nudge, not rule.
inline constexpr double kMaximumAdjustment = 3.0;

using Features = std::array<double, kFeatureCount>;

struct Node {
  bool leaf = true;
  std::uint32_t feature = 0;
  double threshold = 0.0;
  std::uint32_t left = 0;
  std::uint32_t right = 0;
  double value = 0.0;
  bool operator==(const Node&) const = default;
};

struct Tree {
  std::vector<Node> nodes;
  bool operator==(const Tree&) const = default;
};

struct Model {
  std::vector<Tree> trees;
  [[nodiscard]] double Score(std::span<const double> features) const;
  [[nodiscard]] bool empty() const noexcept { return trees.empty(); }
  bool operator==(const Model&) const = default;
};

[[nodiscard]] std::string Serialize(const Model& model);
[[nodiscard]] std::optional<Model> Parse(std::string_view text);

// One logged choice: the candidates Cassotis ranked, their stock scores and
// which one the user chose.
struct Group {
  std::vector<Features> features;
  std::vector<double> base;
  std::size_t chosen = 0;
};

struct TrainOptions {
  std::size_t maximum_trees = 60;
  std::size_t depth = 3;
  double shrinkage = 0.1;
  double l2 = 5.0;
  double minimum_hessian = 2.0;  // Per leaf.
  std::size_t minimum_rows = 20;  // Per leaf.
  std::size_t thresholds_per_feature = 32;
  double validation_fraction = 0.25;  // Newest groups, never trained on.
  std::size_t patience = 8;
};

struct Metrics {
  double loss = 0.0;  // Mean softmax cross-entropy of the chosen candidate.
  std::size_t top1 = 0;
  std::size_t groups = 0;
  bool operator==(const Metrics&) const = default;
};

struct TrainResult {
  Model model;  // Possibly empty: no tree improved the validation loss.
  std::size_t train_groups = 0;
  Metrics validation_before;  // Stock scores only.
  Metrics validation_after;   // Stock scores plus the model.
};

[[nodiscard]] Metrics Evaluate(std::span<const Group> groups, const Model& model);
// Groups must be in chronological order; the newest validation_fraction is
// held out and decides how many trees are kept (early stopping). Deterministic.
[[nodiscard]] TrainResult Train(std::span<const Group> groups, const TrainOptions& options = {});

}  // namespace ziliu::core::ranker
