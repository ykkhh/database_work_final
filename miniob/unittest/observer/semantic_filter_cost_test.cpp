#include "gtest/gtest.h"
#include "sql/optimizer/semantic_filter_plan.h"

namespace {
constexpr SemanticQuota standard{1024, 128, 4096};

// Compile-time checks also run on cross-build hosts that cannot launch the test binary.
constexpr auto wide = compare_semantic_batches(64, -1, standard);
static_assert(wide.chosen.width == 16 && wide.chosen.calls == 4 && wide.chosen.output_tokens == 800);
static_assert(wide.cold_budget_fit && wide.chosen.score < wide.alternatives[1].score);
static_assert(compare_semantic_batches(8, -1, standard).chosen.width == 4);
static_assert(compare_semantic_batches(64, 1, standard).chosen.width == 1);
static_assert(compare_semantic_batches(64, 0, {0, 0, 0}).chosen.calls == 0);
static_assert(!compare_semantic_batches(64, -1, {64, 3, 4096}).cold_budget_fit);
static_assert(compare_semantic_batches(64, -1, {64, 32, 60}).chosen.width == 4);
static_assert(!compare_semantic_batches(1, -1, {0, 0, 0}).cold_budget_fit);

TEST(SemanticFilterCost, CandidateCardinalityChangesTheChosenBatch)
{
  const auto wide = compare_semantic_batches(64, -1, standard);
  EXPECT_EQ(wide.chosen.width, 16U);
  EXPECT_EQ(wide.chosen.calls, 4U);
  EXPECT_EQ(wide.chosen.output_tokens, 800U);
  EXPECT_LT(wide.chosen.score, wide.alternatives[1].score);
  EXPECT_TRUE(wide.cold_budget_fit);
  EXPECT_EQ(compare_semantic_batches(8, -1, standard).chosen.width, 4U);
  EXPECT_EQ(compare_semantic_batches(1, -1, standard).chosen.width, 1U);
}

TEST(SemanticFilterCost, UnorderedLimitCapsReadAhead)
{
  const auto one = compare_semantic_batches(64, 1, standard);
  EXPECT_EQ(one.chosen.width, 1U);
  EXPECT_EQ(one.evaluated_rows, 2U);
  EXPECT_EQ(one.chosen.calls, 2U);
  const auto none = compare_semantic_batches(64, 0, {0, 0, 0});
  EXPECT_TRUE(none.cold_budget_fit);
  EXPECT_EQ(none.chosen.calls, 0U);
}

TEST(SemanticFilterCost, QuotaConstrainsWidthsAndColdFeasibility)
{
  const auto tight = compare_semantic_batches(64, -1, {64, 32, 60});
  EXPECT_EQ(tight.chosen.width, 4U);
  EXPECT_FALSE(tight.alternatives[2].eligible);
  EXPECT_FALSE(tight.cold_budget_fit);
  EXPECT_EQ(compare_semantic_batches(64, -1, {3, 32, 4096}).chosen.width, 1U);
  EXPECT_FALSE(compare_semantic_batches(64, -1, {64, 3, 4096}).cold_budget_fit);
  EXPECT_FALSE(compare_semantic_batches(1, -1, {0, 0, 0}).cold_budget_fit);
}
}  // namespace
