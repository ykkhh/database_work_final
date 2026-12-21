#pragma once

#include <cstdint>
#include <string>

struct SemanticStats
{
  uint64_t candidates = 0, matched = 0, cache_hits = 0, dedup_hits = 0, null_rows = 0;
  uint64_t provider_rows = 0, provider_calls = 0, batch_size = 0;
  uint64_t row_budget = 0, call_budget = 0, token_budget = 0;
  uint64_t input_tokens = 0, output_tokens = 0, charged_output_tokens = 0;
  bool usage_known = true;
  std::string optimizer = "cascades_semantic", plan_order = "sql_first", cache_policy = "reuse", feedback_source = "prior";
  uint64_t sql_input_rows = 0, sql_output_rows = 0, semantic_matches = 0, emitted_rows = 0;
  uint64_t feedback_samples = 0, candidate_plans = 0;
  double estimated_cost = 0, risk_penalty = 0, provider_elapsed_ms = 0;
  std::string model;
  std::string status = "idle";
};
