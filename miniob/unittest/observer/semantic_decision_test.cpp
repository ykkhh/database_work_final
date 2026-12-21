#include "gtest/gtest.h"
#include "sql/optimizer/semantic_decision.h"
#include "sql/semantic/semantic_stats.h"

namespace {
const SemanticDecisionCost &winner(const std::vector<SemanticDecisionCost> &plans)
{
  return *std::min_element(plans.begin(), plans.end(), [](const auto &a, const auto &b) { return a.total < b.total; });
}

TEST(SemanticDecision, EnumeratesOrderBatchAndCacheAndSqlSelectivityChangesWinner)
{
  SemanticDecisionInput in;
  in.table_rows = 1000; in.sql_rows = 10; in.reorder_safe = true;
  auto plans = semantic_decision_candidates(in);
  ASSERT_EQ(plans.size(), 12U);
  EXPECT_FALSE(winner(plans).semantic_first);
  EXPECT_EQ(winner(plans).batch, 16U);
  // At equal candidate counts, doing a very selective semantic predicate first
  // saves SQL comparisons. This is a real alternative, not a fixed SQL-first rule.
  in.table_rows = in.sql_rows = 1000;
  in.selectivity = .01;
  plans = semantic_decision_candidates(in);
  EXPECT_TRUE(winner(plans).semantic_first);
}

TEST(SemanticDecision, RiskWeightCanChangeBatchInsteadOfOnlyChangingTheLabel)
{
  SemanticDecisionInput in;
  in.sql_rows = 16; in.forced_cache = "off"; in.risk_weight = 0;
  auto plans = semantic_decision_candidates(in);
  EXPECT_EQ(winner(plans).batch, 16U);
  in.risk_weight = 100;
  plans = semantic_decision_candidates(in);
  EXPECT_LT(winner(plans).batch, 16U);
  EXPECT_GT(winner(plans).risk, 0);
}

TEST(SemanticDecision, UnsafeAndLimitedRegionsCannotBecomeSemanticFirst)
{
  SemanticDecisionInput in;
  in.forced_order = "semantic_first";
  EXPECT_TRUE(semantic_decision_candidates(in).empty());
  in.reorder_safe = true; in.demand = 5;
  EXPECT_TRUE(semantic_decision_candidates(in).empty());
  in.forced_order = "auto";
  for (const auto &plan : semantic_decision_candidates(in)) {
    EXPECT_FALSE(plan.semantic_first);
    EXPECT_LE(plan.batch, 5U);
  }
}

TEST(SemanticDecision, AblationPoliciesAndCacheChangeExecutedProperties)
{
  SemanticDecisionInput in;
  in.reorder_safe = true; in.forced_order = "semantic_first"; in.forced_batch = 1; in.forced_cache = "off";
  auto plans = semantic_decision_candidates(in);
  ASSERT_EQ(plans.size(), 1U);
  EXPECT_TRUE(plans.front().semantic_first);
  EXPECT_FALSE(plans.front().reuse_cache);
  EXPECT_EQ(plans.front().calls, in.table_rows);
  in.forced_cache = "auto"; in.cache_hit_rate = 1;
  plans = semantic_decision_candidates(in);
  EXPECT_TRUE(winner(plans).reuse_cache);
  EXPECT_EQ(winner(plans).calls, 0);
}

TEST(SemanticDecision, OrdersUseOneMeasuredProviderPriceWithoutMixingTheirSelectivity)
{
  SemanticFeedback sql, full;
  sql.selectivity = .8;
  full.selectivity = .25; full.input_per_row = 9; full.output_per_row = 8;
  full.usage_samples = 1; full.cost_sequence = 1;
  const auto pricing = semantic_shared_cost_profile(sql, full);
  EXPECT_EQ(pricing.input_per_row, 9);
  EXPECT_EQ(sql.selectivity, .8);
  EXPECT_EQ(full.selectivity, .25);
  SemanticDecisionInput in;
  in.reorder_safe = true; in.table_rows = 4; in.sql_rows = 3;
  in.input_tokens_per_row = pricing.input_per_row; in.output_tokens_per_row = pricing.output_per_row;
  EXPECT_FALSE(winner(semantic_decision_candidates(in)).semantic_first);
}

TEST(SemanticDecision, FeedbackIgnoresFailuresAndDoesNotCountCacheReplayAsNewSamples)
{
  const std::string key = "unit:semantic-feedback:complete-only";
  SemanticStats stats;
  stats.model = "deployment-one"; stats.candidates = 10; stats.semantic_matches = 2;
  stats.plan_order = "sql_first"; stats.status = "provider_error";
  semantic_feedback_record(key, stats, false, true);
  EXPECT_EQ(semantic_feedback_read(key).samples, 0U);
  stats.status = "ok";
  semantic_feedback_record(key, stats, false, false);
  EXPECT_EQ(semantic_feedback_read(key).samples, 0U);
  semantic_feedback_record(key, stats, false, true);
  const auto cold = semantic_feedback_read(key);
  EXPECT_EQ(cold.sql_rows, 10);
  EXPECT_LT(cold.selectivity, .5);
  stats.cache_hits = 10;
  semantic_feedback_record(key, stats, false, true);
  const auto hot = semantic_feedback_read(key);
  EXPECT_DOUBLE_EQ(hot.selectivity_variance, cold.selectivity_variance);
  EXPECT_EQ(hot.observations, cold.observations);
  EXPECT_EQ(hot.cache_hit_rate, 1);
  stats.model = "deployment-two";
  semantic_feedback_record(key, stats, false, true);
  EXPECT_EQ(semantic_feedback_read(key).samples, 1U);
}
} // namespace
