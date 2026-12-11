#include "ziliu/core/personal_ranker.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numeric>

namespace ziliu::core::ranker {
namespace {

constexpr std::string_view kMagic = "ziliu-personal-ranker v1";
constexpr std::size_t kMaximumFileBytes = 1024 * 1024;

std::string Number(double value) {
  char buffer[40];
  std::snprintf(buffer, sizeof(buffer), "%.17g", value);
  return buffer;
}

std::vector<std::string_view> Words(std::string_view line) {
  std::vector<std::string_view> words;
  std::size_t start = 0;
  while (start < line.size()) {
    const auto space = line.find(' ', start);
    const auto end = space == line.npos ? line.size() : space;
    if (end == start) return {};  // Exactly one space between words.
    words.push_back(line.substr(start, end - start));
    if (space == line.npos) break;
    start = space + 1;
    if (start == line.size()) return {};
  }
  return words;
}

template <typename T>
std::optional<T> ParseNumber(std::string_view text) {
  T value{};
  if (text.empty()) return std::nullopt;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
  if constexpr (std::is_floating_point_v<T>) {
    if (!std::isfinite(value)) return std::nullopt;
  }
  return value;
}

double Clamp(double value, double limit) { return std::clamp(value, -limit, limit); }

double TreeValue(const Tree& tree, std::span<const double> features) {
  std::uint32_t at = 0;
  for (std::size_t guard = 0; guard <= tree.nodes.size(); ++guard) {
    const Node& node = tree.nodes[at];
    if (node.leaf) return node.value;
    at = features[node.feature] <= node.threshold ? node.left : node.right;
  }
  return 0.0;  // Unreachable for validated trees (children always move forward).
}

// Softmax cross-entropy of the chosen candidate and whether it ranks first.
std::pair<double, bool> GroupLoss(const Group& group, std::span<const double> adjust) {
  double maximum = -std::numeric_limits<double>::infinity();
  std::size_t best = 0;
  for (std::size_t i = 0; i < group.base.size(); ++i) {
    const double score = group.base[i] + adjust[i];
    if (score > maximum) {
      maximum = score;
      best = i;
    }
  }
  double sum = 0.0;
  for (std::size_t i = 0; i < group.base.size(); ++i) {
    sum += std::exp(group.base[i] + adjust[i] - maximum);
  }
  const double chosen = group.base[group.chosen] + adjust[group.chosen] - maximum;
  return {std::log(sum) - chosen, best == group.chosen};
}

bool ValidGroup(const Group& group) {
  if (group.base.size() < 2 || group.base.size() != group.features.size() ||
      group.chosen >= group.base.size()) {
    return false;
  }
  for (std::size_t i = 0; i < group.base.size(); ++i) {
    if (!std::isfinite(group.base[i])) return false;
    for (const double value : group.features[i]) {
      if (!std::isfinite(value)) return false;
    }
  }
  return true;
}

struct Row {
  std::size_t group;
  std::size_t index;
};

class Builder {
 public:
  Builder(const std::vector<Row>& rows, std::span<const Group> groups,
          const TrainOptions& options)
      : rows_(rows), groups_(groups), options_(options) {
    // Candidate thresholds: midpoints between quantiles of each feature.
    bins_.assign(rows.size() * kFeatureCount, 0);
    thresholds_.resize(kFeatureCount);
    std::vector<double> values(rows.size());
    for (std::size_t f = 0; f < kFeatureCount; ++f) {
      for (std::size_t r = 0; r < rows.size(); ++r) values[r] = Value(r, f);
      std::vector<double> sorted = values;
      std::sort(sorted.begin(), sorted.end());
      sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
      auto& cuts = thresholds_[f];
      const std::size_t gaps = sorted.size() > 1 ? sorted.size() - 1 : 0;
      const std::size_t wanted = std::min(options.thresholds_per_feature, gaps);
      for (std::size_t k = 0; k < wanted; ++k) {
        // Spread `wanted` cuts evenly over the gaps between distinct values.
        const std::size_t gap = wanted == gaps ? k : (k * gaps + gaps / 2) / wanted;
        const double cut = 0.5 * (sorted[gap] + sorted[gap + 1]);
        if (cuts.empty() || cut > cuts.back()) cuts.push_back(cut);
      }
      for (std::size_t r = 0; r < rows.size(); ++r) {
        bins_[r * kFeatureCount + f] = static_cast<std::uint16_t>(
            std::lower_bound(cuts.begin(), cuts.end(), values[r]) - cuts.begin());
      }
    }
  }

  Tree Build(const std::vector<double>& gradient, const std::vector<double>& hessian) {
    Tree tree;
    std::vector<std::size_t> all(rows_.size());
    std::iota(all.begin(), all.end(), std::size_t{0});
    Grow(&tree, all, gradient, hessian, 0);
    return tree;
  }

 private:
  double Value(std::size_t row, std::size_t feature) const {
    return groups_[rows_[row].group].features[rows_[row].index][feature];
  }

  std::uint32_t Grow(Tree* tree, const std::vector<std::size_t>& members,
                     const std::vector<double>& gradient, const std::vector<double>& hessian,
                     std::size_t depth) {
    double g = 0.0;
    double h = 0.0;
    for (const auto r : members) {
      g += gradient[r];
      h += hessian[r];
    }
    const auto index = static_cast<std::uint32_t>(tree->nodes.size());
    tree->nodes.push_back(Node{});
    const double parent = g * g / (h + options_.l2);

    double best_gain = 1e-9;
    std::size_t best_feature = 0;
    std::size_t best_bin = 0;
    if (depth < options_.depth && members.size() >= 2 * options_.minimum_rows &&
        tree->nodes.size() + 2 <= kMaximumNodes) {
      for (std::size_t f = 0; f < kFeatureCount; ++f) {
        const auto& cuts = thresholds_[f];
        if (cuts.empty()) continue;
        std::vector<double> hg(cuts.size() + 1, 0.0), hh(cuts.size() + 1, 0.0);
        std::vector<std::size_t> hc(cuts.size() + 1, 0);
        for (const auto r : members) {
          const auto bin = bins_[r * kFeatureCount + f];
          hg[bin] += gradient[r];
          hh[bin] += hessian[r];
          ++hc[bin];
        }
        double lg = 0.0, lh = 0.0;
        std::size_t lc = 0;
        for (std::size_t b = 0; b < cuts.size(); ++b) {
          lg += hg[b];
          lh += hh[b];
          lc += hc[b];
          const double rg = g - lg, rh = h - lh;
          const std::size_t rc = members.size() - lc;
          if (lc < options_.minimum_rows || rc < options_.minimum_rows ||
              lh < options_.minimum_hessian || rh < options_.minimum_hessian) {
            continue;
          }
          const double gain =
              lg * lg / (lh + options_.l2) + rg * rg / (rh + options_.l2) - parent;
          if (gain > best_gain) {
            best_gain = gain;
            best_feature = f;
            best_bin = b;
          }
        }
      }
    }
    if (best_gain <= 1e-9) {
      Node& leaf = tree->nodes[index];
      leaf.leaf = true;
      leaf.value = Clamp(-options_.shrinkage * g / (h + options_.l2), 1.0);
      return index;
    }
    std::vector<std::size_t> left, right;
    for (const auto r : members) {
      (bins_[r * kFeatureCount + best_feature] <= best_bin ? left : right).push_back(r);
    }
    const double threshold = thresholds_[best_feature][best_bin];
    const auto l = Grow(tree, left, gradient, hessian, depth + 1);
    const auto rr = Grow(tree, right, gradient, hessian, depth + 1);
    Node& split = tree->nodes[index];
    split.leaf = false;
    split.feature = static_cast<std::uint32_t>(best_feature);
    split.threshold = threshold;
    split.left = l;
    split.right = rr;
    return index;
  }

  const std::vector<Row>& rows_;
  std::span<const Group> groups_;
  const TrainOptions& options_;
  std::vector<std::uint16_t> bins_;
  std::vector<std::vector<double>> thresholds_;
};

}  // namespace

double Model::Score(std::span<const double> features) const {
  if (features.size() != kFeatureCount) return 0.0;
  double sum = 0.0;
  for (const auto& tree : trees) sum += TreeValue(tree, features);
  return Clamp(sum, kMaximumAdjustment);
}

std::string Serialize(const Model& model) {
  std::string out = std::string(kMagic) + "\nfeatures " + std::to_string(kFeatureCount) +
                    "\ntrees " + std::to_string(model.trees.size()) + "\n";
  for (const auto& tree : model.trees) {
    out += "tree " + std::to_string(tree.nodes.size()) + "\n";
    for (const auto& node : tree.nodes) {
      if (node.leaf) {
        out += "l " + Number(node.value) + "\n";
      } else {
        out += "s " + std::to_string(node.feature) + " " + Number(node.threshold) + " " +
               std::to_string(node.left) + " " + std::to_string(node.right) + "\n";
      }
    }
  }
  out += "end\n";
  return out;
}

std::optional<Model> Parse(std::string_view text) {
  if (text.size() > kMaximumFileBytes) return std::nullopt;
  std::vector<std::string_view> lines;
  for (std::size_t start = 0; start < text.size();) {
    const auto newline = text.find('\n', start);
    if (newline == text.npos) return std::nullopt;  // Must end with a newline.
    lines.push_back(text.substr(start, newline - start));
    start = newline + 1;
  }
  std::size_t at = 0;
  const auto next = [&]() -> std::optional<std::vector<std::string_view>> {
    if (at >= lines.size()) return std::nullopt;
    auto words = Words(lines[at++]);
    if (words.empty()) return std::nullopt;
    return words;
  };
  if (lines.empty() || lines[at++] != kMagic) return std::nullopt;
  const auto features = next();
  if (!features || features->size() != 2 || (*features)[0] != "features" ||
      ParseNumber<std::size_t>((*features)[1]) != kFeatureCount) {
    return std::nullopt;
  }
  const auto trees = next();
  std::optional<std::size_t> tree_count;
  if (!trees || trees->size() != 2 || (*trees)[0] != "trees" ||
      !(tree_count = ParseNumber<std::size_t>((*trees)[1])) || *tree_count > kMaximumTrees) {
    return std::nullopt;
  }
  Model model;
  for (std::size_t t = 0; t < *tree_count; ++t) {
    const auto header = next();
    std::optional<std::size_t> node_count;
    if (!header || header->size() != 2 || (*header)[0] != "tree" ||
        !(node_count = ParseNumber<std::size_t>((*header)[1])) || *node_count == 0 ||
        *node_count > kMaximumNodes) {
      return std::nullopt;
    }
    Tree tree;
    for (std::size_t n = 0; n < *node_count; ++n) {
      const auto words = next();
      if (!words) return std::nullopt;
      Node node;
      if ((*words)[0] == "l" && words->size() == 2) {
        const auto value = ParseNumber<double>((*words)[1]);
        if (!value || std::abs(*value) > kMaximumLeaf) return std::nullopt;
        node.value = *value;
      } else if ((*words)[0] == "s" && words->size() == 5) {
        const auto feature = ParseNumber<std::uint32_t>((*words)[1]);
        const auto threshold = ParseNumber<double>((*words)[2]);
        const auto left = ParseNumber<std::uint32_t>((*words)[3]);
        const auto right = ParseNumber<std::uint32_t>((*words)[4]);
        if (!feature || *feature >= kFeatureCount || !threshold || !left || !right ||
            *left <= n || *right <= n || *left >= *node_count || *right >= *node_count) {
          return std::nullopt;
        }
        node.leaf = false;
        node.feature = *feature;
        node.threshold = *threshold;
        node.left = *left;
        node.right = *right;
      } else {
        return std::nullopt;
      }
      tree.nodes.push_back(node);
    }
    model.trees.push_back(std::move(tree));
  }
  if (at + 1 != lines.size() || lines[at] != "end") return std::nullopt;
  return model;
}

Metrics Evaluate(std::span<const Group> groups, const Model& model) {
  Metrics metrics;
  std::vector<double> adjust;
  for (const auto& group : groups) {
    if (!ValidGroup(group)) continue;
    adjust.assign(group.base.size(), 0.0);
    for (std::size_t i = 0; i < group.base.size(); ++i) {
      adjust[i] = model.Score(group.features[i]);
    }
    const auto [loss, first] = GroupLoss(group, adjust);
    metrics.loss += loss;
    metrics.top1 += first ? 1 : 0;
    ++metrics.groups;
  }
  if (metrics.groups != 0) metrics.loss /= static_cast<double>(metrics.groups);
  return metrics;
}

TrainResult Train(std::span<const Group> input, const TrainOptions& options) {
  std::vector<Group> groups;
  for (const auto& group : input) {
    if (ValidGroup(group)) groups.push_back(group);
  }
  TrainResult result;
  const auto validation = static_cast<std::size_t>(
      std::ceil(static_cast<double>(groups.size()) * options.validation_fraction));
  const std::size_t split = groups.size() - std::min(validation, groups.size());
  const std::span<const Group> train(groups.data(), split);
  const std::span<const Group> valid(groups.data() + split, groups.size() - split);
  result.train_groups = train.size();
  result.validation_before = Evaluate(valid, {});
  result.validation_after = result.validation_before;
  if (train.empty() || valid.empty()) return result;

  std::vector<Row> rows;
  for (std::size_t g = 0; g < train.size(); ++g) {
    for (std::size_t i = 0; i < train[g].base.size(); ++i) rows.push_back({g, i});
  }
  Builder builder(rows, train, options);
  std::vector<double> adjust(rows.size(), 0.0), gradient(rows.size()), hessian(rows.size());
  Model model;
  double best_loss = result.validation_before.loss;
  std::size_t best_trees = 0;
  std::size_t since_best = 0;
  for (std::size_t round = 0; round < options.maximum_trees; ++round) {
    // Listwise softmax gradients and diagonal Hessians per group.
    for (std::size_t r = 0, g = 0; g < train.size(); ++g) {
      const auto& group = train[g];
      double maximum = -std::numeric_limits<double>::infinity();
      for (std::size_t i = 0; i < group.base.size(); ++i) {
        maximum = std::max(maximum, group.base[i] + Clamp(adjust[r + i], kMaximumAdjustment));
      }
      double sum = 0.0;
      for (std::size_t i = 0; i < group.base.size(); ++i) {
        sum += std::exp(group.base[i] + Clamp(adjust[r + i], kMaximumAdjustment) - maximum);
      }
      for (std::size_t i = 0; i < group.base.size(); ++i, ++r) {
        const double p =
            std::exp(group.base[i] + Clamp(adjust[r], kMaximumAdjustment) - maximum) / sum;
        gradient[r] = p - (i == group.chosen ? 1.0 : 0.0);
        hessian[r] = std::max(p * (1.0 - p), 1e-6);
      }
    }
    Tree tree = builder.Build(gradient, hessian);
    if (tree.nodes.size() == 1 && tree.nodes[0].value == 0.0) break;
    for (std::size_t r = 0; r < rows.size(); ++r) {
      adjust[r] += TreeValue(tree, train[rows[r].group].features[rows[r].index]);
    }
    model.trees.push_back(std::move(tree));
    const double loss = Evaluate(valid, model).loss;
    if (loss < best_loss - 1e-9) {
      best_loss = loss;
      best_trees = model.trees.size();
      since_best = 0;
    } else if (++since_best >= options.patience) {
      break;
    }
  }
  model.trees.resize(best_trees);
  result.model = std::move(model);
  result.validation_after = Evaluate(valid, result.model);
  return result;
}

}  // namespace ziliu::core::ranker
