// Platform-independent pieces of the monthly update: the personal ranker
// format and trainer, the user-dictionary patch format and the evaluation
// case loader. Deterministic; no engine, disk or network.
#include "ziliu/core/evaluation.h"
#include "ziliu/core/personal_ranker.h"
#include "ziliu/core/user_patch.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

namespace ranker = ziliu::core::ranker;
namespace patch = ziliu::core::user_patch;
namespace evaluation = ziliu::core::evaluation;

int failures = 0;

void Expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

ranker::Model SampleModel() {
  ranker::Model model;
  ranker::Tree tree;
  tree.nodes = {ranker::Node{false, 6, 0.5, 1, 2, 0.0}, ranker::Node{true, 0, 0, 0, 0, -0.75},
                ranker::Node{true, 0, 0, 0, 0, 0.25}};
  model.trees.push_back(tree);
  ranker::Tree leaf;
  leaf.nodes = {ranker::Node{true, 0, 0, 0, 0, 0.125}};
  model.trees.push_back(leaf);
  return model;
}

void TestRankerFormat() {
  const auto model = SampleModel();
  const auto text = ranker::Serialize(model);
  const auto parsed = ranker::Parse(text);
  Expect(parsed.has_value() && *parsed == model, "ranker round trip");
  ranker::Features x{};
  x[6] = 0;
  Expect(model.Score(x) == -0.625, "split goes left when <= threshold");
  x[6] = 3;
  Expect(model.Score(x) == 0.375, "split goes right otherwise");
  Expect(ranker::Parse("ziliu-personal-ranker v1\nfeatures 37\ntrees 0\nend\n").has_value(),
         "empty model accepted");

  const auto reject = [&](std::string bad, const char* message) {
    Expect(!ranker::Parse(bad).has_value(), message);
  };
  auto replace = [&](std::string from, std::string to) {
    std::string copy = text;
    copy.replace(copy.find(from), from.size(), to);
    return copy;
  };
  reject("", "empty file rejected");
  reject(text.substr(0, text.size() - 1), "missing final newline rejected");
  reject(replace("ziliu-personal-ranker v1", "ziliu-personal-ranker v2"), "version rejected");
  reject(replace("features 37", "features 36"), "feature count rejected");
  reject(replace("s 6 ", "s 37 "), "feature index out of range rejected");
  reject(replace(" 1 2\n", " 0 2\n"), "backward child (cycle) rejected");
  reject(replace(" 1 2\n", " 1 3\n"), "child outside the tree rejected");
  reject(replace("l -0.75", "l 5"), "oversized leaf rejected");
  reject(replace("l -0.75", "l nan"), "NaN rejected");
  reject(replace("l -0.75", "l  -0.75"), "double space rejected");
  reject(text + "extra\n", "trailing content rejected");
  reject(replace("trees 2", "trees 3"), "missing tree rejected");

  ranker::Model big;
  ranker::Tree strong;
  strong.nodes = {ranker::Node{true, 0, 0, 0, 0, 4.0}};
  big.trees.assign(3, strong);
  Expect(big.Score(ranker::Features{}) == ranker::kMaximumAdjustment, "adjustment clamped");
  Expect(big.Score(std::vector<double>(5, 0.0)) == 0.0, "wrong feature count scores 0");
}

// The stock ranker always prefers candidate 0; the user picks the candidate
// whose feature 25 (word frequency) is highest. That is learnable.
std::vector<ranker::Group> SyntheticGroups(bool learnable) {
  std::vector<ranker::Group> groups;
  unsigned seed = 12345;
  const auto next = [&] {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) & 0x7fff;
  };
  for (int g = 0; g < 600; ++g) {
    ranker::Group group;
    std::size_t best = 0;
    double best_frequency = -1;
    for (std::size_t i = 0; i < 5; ++i) {
      ranker::Features x{};
      x[6] = static_cast<double>(i);
      x[25] = static_cast<double>(next() % 1000);
      if (x[25] > best_frequency) {
        best_frequency = x[25];
        best = i;
      }
      group.features.push_back(x);
      group.base.push_back(1.0 - 0.2 * static_cast<double>(i));
    }
    group.chosen = learnable ? best : static_cast<std::size_t>(next() % 5);
    groups.push_back(std::move(group));
  }
  return groups;
}

void TestTraining() {
  const auto groups = SyntheticGroups(true);
  const auto result = ranker::Train(groups);
  Expect(!result.model.empty(), "a learnable signal produces trees");
  Expect(result.validation_after.loss < result.validation_before.loss, "held-out loss improves");
  Expect(result.validation_after.top1 > result.validation_before.top1, "held-out top1 improves");
  Expect(result.train_groups == 450 && result.validation_before.groups == 150,
         "newest quarter held out");
  const auto again = ranker::Train(groups);
  Expect(again.model == result.model, "training is deterministic");
  Expect(ranker::Parse(ranker::Serialize(result.model)) == result.model,
         "trained model survives the file format");

  const auto noise = ranker::Train(SyntheticGroups(false));
  Expect(noise.validation_after.loss <= noise.validation_before.loss,
         "random choices never make the kept model worse on held-out data");

  std::vector<ranker::Group> invalid(3);
  invalid[0].base = {std::numeric_limits<double>::quiet_NaN(), 1.0};
  invalid[0].features.resize(2);
  const auto empty = ranker::Train(invalid);
  Expect(empty.model.empty() && empty.train_groups == 0, "invalid groups are dropped");
}

void TestPatch() {
  const std::string good =
      "ziliu-user-dict-patch\tv1\n"
      "# comment\n"
      "add\tyou'xiang\t邮箱\t3\n"
      "\n"
      "set\tziliu\t字流\t50\n"
      "remove\tyouxiang\t又想\t\n";
  const auto parsed = patch::Parse(good);
  Expect(parsed.ok() && parsed.operations.size() == 3, "valid patch parsed");
  if (parsed.operations.size() == 3) {
    Expect(parsed.operations[0] ==
               patch::Operation{patch::OpKind::kAdd, "you'xiang", "邮箱", 3},
           "add operation");
    const auto summary = patch::Summarize(parsed.operations);
    Expect(summary.add == 1 && summary.set == 1 && summary.remove == 1, "summary counts");
    Expect(patch::ToHostInstructions(parsed.operations) ==
               "A\tyou'xiang\t邮箱\t3\nR\tziliu\t字流\nA\tziliu\t字流\t50\nR\tyouxiang\t又想\n",
           "host instructions: set is remove then add");
  }
  Expect(patch::Parse("\xEF\xBB\xBFziliu-user-dict-patch\tv1\r\nadd\tni\t你\t1\r\n").ok(),
         "BOM and CRLF accepted");

  const auto bad = [&](std::string body, const char* message) {
    const auto result = patch::Parse("ziliu-user-dict-patch\tv1\n" + body);
    Expect(!result.ok() && result.operations.empty(), message);
  };
  Expect(!patch::Parse("add\tni\t你\t1\n").ok(), "missing header rejected");
  Expect(!patch::Parse("ziliu-user-dict-patch\tv2\n").ok(), "other version rejected");
  bad("run\tni\t你\t1\n", "unknown operation rejected");
  bad("add\tNi\t你\t1\n", "uppercase pinyin rejected");
  bad("add\t'ni\t你\t1\n", "leading separator rejected");
  bad("add\tni''hao\t你好\t1\n", "double separator rejected");
  bad("add\t" + std::string(49, 'a') + "\t你\t1\n", "overlong pinyin rejected");
  bad("add\tni\tni\t1\n", "Latin word rejected");
  bad("add\tni\t你1\t1\n", "digit in word rejected");
  bad("add\tni\t你，\t1\n", "punctuation in word rejected");
  bad("add\tni\t" + std::string(17 * 3, '\0') + "\t1\n", "NUL rejected");
  bad("add\tni\t你\t0\n", "zero weight rejected");
  bad("add\tni\t你\t51\n", "weight above 50 rejected");
  bad("add\tni\t你\t01\n", "leading zero rejected");
  bad("add\tni\t你\n", "missing field rejected");
  bad("add\tni\t你\t1\textra\n", "extra field rejected");
  bad("remove\tni\t你\t1\n", "remove with weight rejected");
  bad("add\tni\t你\t1\nset\tni\t你\t2\n", "duplicate pair rejected");
  bad("add\tni\t\xff\t1\n", "invalid UTF-8 rejected");
  std::string many;
  for (int i = 0; i < 2001; ++i) many += "add\tni\t你" + std::string(i % 2 ? "好" : "") + "\t1\n";
  bad(many, "duplicates or too many lines rejected");

  Expect(patch::IsPatchFileName("user-dict-patch-20261201.v1.tsv"), "patch file name accepted");
  Expect(!patch::IsPatchFileName("user-dict-patch-2026120.v1.tsv") &&
             !patch::IsPatchFileName("user-dict-patch-2026120a.v1.tsv") &&
             !patch::IsPatchFileName("user-dict-patch-20261201.v1.tsv.exe"),
         "other names ignored");
}

void TestEvaluationCases() {
  const auto loaded = evaluation::LoadCases(
      "# comment\nid\tcategory\tleft_context\tpinyin\texpected\r\nw01\tword\t\tnihao\t你好\n");
  Expect(loaded.error.empty() && loaded.cases.size() == 1 && loaded.cases[0].expected == L"你好",
         "cases loaded");
  Expect(!evaluation::LoadCases("w01\tword\t\tnihao\t你好\n").error.empty(), "header required");
  Expect(!evaluation::LoadCases("id\tcategory\tleft_context\tpinyin\texpected\nw\tw\t\tNI\tx\n")
              .error.empty(),
         "invalid pinyin rejected");
  const auto stub = ziliu::core::CreateStubEngine();
  evaluation::Prepare(*stub);
  const auto outcome = evaluation::Run(*stub, L"", L"nihao", L"你好");
  Expect(outcome.rank == 0 && !outcome.declined, "stub first choice found");
  Expect(stub->Snapshot().empty(), "evaluation leaves no pending input");
}

}  // namespace

int main() {
  TestRankerFormat();
  TestTraining();
  TestPatch();
  TestEvaluationCases();
  if (failures != 0) {
    std::cerr << failures << " monthly update test(s) failed\n";
    return EXIT_FAILURE;
  }
  std::cout << "monthly update tests passed\n";
  return EXIT_SUCCESS;
}
