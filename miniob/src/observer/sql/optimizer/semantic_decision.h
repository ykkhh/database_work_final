#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include "sql/optimizer/semantic_filter_plan.h"

// A resource score, NOT currency or a latency guarantee. Priors are replaced by
// completed execution observations. Lambda prices uncertainty in the same units.
struct SemanticDecisionInput
{
  double table_rows = 128, sql_rows = 32;
  double selectivity = .5, selectivity_variance = 1.0 / 12;
  double cache_hit_rate = 0;
  double input_tokens_per_row = 64, output_tokens_per_row = 12;
  double output_variance = 144, latency_per_call_ms = 100;
  double risk_weight = 1;
  double sql_cost_per_row = .02;
  int demand = -1, forced_batch = 0;
  std::string forced_order = "auto", forced_cache = "auto";
  bool reorder_safe = false;
  SemanticQuota quota{1024, 128, 4096};
};

struct SemanticDecisionCost
{
  bool semantic_first = false, reuse_cache = true;
  uint64_t batch = 1;
  double rows = 0, calls = 0, input_tokens = 0, output_tokens = 0;
  double expected = 0, risk = 0, total = 0;
  bool cold_budget_fit = true;
  std::string id() const
  {
    return std::string(semantic_first ? "semantic_first" : "sql_first") + ":b" +
        std::to_string(batch) + (reuse_cache ? ":reuse" : ":bypass");
  }
};

inline std::vector<SemanticDecisionCost> semantic_decision_candidates(const SemanticDecisionInput &in)
{
  std::vector<SemanticDecisionCost> result;
  for (bool semantic_first : {false, true}) {
    if (semantic_first && (!in.reorder_safe || in.demand >= 0)) continue;
    if (in.forced_order == "sql_first" && semantic_first) continue;
    if (in.forced_order == "semantic_first" && !semantic_first) continue;
    for (uint64_t batch : {1U, 4U, 16U}) {
      if (in.forced_batch && batch != static_cast<uint64_t>(in.forced_batch)) continue;
      // Preserve the existing bounded read-ahead contract for unordered LIMIT.
      if (!in.forced_batch && in.demand > 0 && batch > static_cast<uint64_t>(in.demand)) continue;
      for (bool reuse : {true, false}) {
        if (in.forced_cache == "on" && !reuse) continue;
        if (in.forced_cache == "off" && reuse) continue;
        SemanticDecisionCost c;
        c.semantic_first = semantic_first; c.reuse_cache = reuse; c.batch = batch;
        c.rows = std::max(0.0, semantic_first ? in.table_rows : in.sql_rows);
        if (in.demand >= 0) c.rows = std::min(c.rows, in.demand / std::max(.01, in.selectivity));
        const double misses = c.rows * (reuse ? 1 - std::clamp(in.cache_hit_rate, 0.0, 1.0) : 1);
        c.calls = std::ceil(misses / batch);
        c.input_tokens = misses * in.input_tokens_per_row + c.calls * 32;
        c.output_tokens = misses * in.output_tokens_per_row + c.calls * 8;
        const double sql_work = semantic_first ? in.table_rows * in.selectivity : in.table_rows;
        // A deterministic tie-break prefers reusable results when cost is equal.
        c.expected = c.input_tokens + c.output_tokens + .05 * c.calls * in.latency_per_call_ms +
            in.sql_cost_per_row * sql_work + .001 * batch + (reuse ? 0 : .0001) + (semantic_first ? .00001 : 0);
        c.risk = in.risk_weight * (std::sqrt(std::max(0.0, misses * in.output_variance)) +
            batch * std::sqrt(std::max(0.0, in.selectivity_variance)) * in.output_tokens_per_row);
        c.total = c.expected + c.risk;
        c.cold_budget_fit = misses <= in.quota.rows && c.calls <= in.quota.calls &&
            c.output_tokens <= in.quota.output_tokens;
        // Estimates never grant quota; dispatch enforces actual usage. Scalar
        // remains a legal choice with budget 0 because every row may be cached.
        if (!in.forced_batch && batch > 1 &&
            (batch > in.quota.rows || 12 * batch + 8 > in.quota.output_tokens)) continue;
        result.push_back(c);
      }
    }
  }
  return result;
}

struct SemanticFeedback
{
  uint64_t samples = 0, observations = 0;
  uint64_t usage_samples = 0, cost_sequence = 0;
  double sql_rows = -1, table_rows = -1;
  double selectivity = .5, selectivity_variance = 1.0 / 12, cache_hit_rate = 0;
  double input_per_row = 64, output_per_row = 12, output_variance = 144, latency_per_call_ms = 100;
};

// Price both execution orders with the same latest measured provider profile.
// Keep cardinality/selectivity conditional on each order; mixing those populations
// would incorrectly assume the SQL condition and semantic predicate independent.
inline SemanticFeedback semantic_shared_cost_profile(const SemanticFeedback &sql, const SemanticFeedback &full)
{
  return full.cost_sequence > sql.cost_sequence ? full : sql;
}

class SemanticStats;
SemanticFeedback semantic_feedback_read(const std::string &key);
void semantic_feedback_record(const std::string &key, const SemanticStats &stats, bool full_scan, bool completed);
