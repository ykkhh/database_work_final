#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

class Session;
class SemanticFilterLogicalOperator;

struct SemanticQuota
{
  uint64_t rows;
  uint64_t calls;
  uint64_t output_tokens;
};

struct SemanticBatchCost
{
  uint64_t width;
  uint64_t calls;
  uint64_t output_tokens;
  uint64_t score;
  bool eligible;
};

struct SemanticCostComparison
{
  std::array<SemanticBatchCost, 3> alternatives{};
  SemanticBatchCost chosen{};
  uint64_t evaluated_rows = 0;
  bool cold_budget_fit = false;
};

// Estimates assume a cold cache, a 50% semantic match prior and roughly 12 output
// tokens per verdict plus 8 per batch. Score adds 32 per call and 1 per buffered slot.
// Hard quotas and actual usage are checked separately by the iterator at each dispatch.
constexpr SemanticCostComparison compare_semantic_batches(uint64_t candidates, int limit, SemanticQuota quota)
{
  SemanticCostComparison plan;
  plan.evaluated_rows = limit < 0 ? candidates : std::min(candidates, 2 * static_cast<uint64_t>(limit));
  constexpr std::array<uint64_t, 3> widths{1, 4, 16};
  for (std::size_t i = 0; i < widths.size(); ++i) {
    const uint64_t width = widths[i];
    const uint64_t calls = (plan.evaluated_rows + width - 1) / width;
    const uint64_t output = 12 * plan.evaluated_rows + 8 * calls;
    // Scalar access remains possible for a fully cached query with no remaining quota.
    const bool eligible = width == 1 || (width <= candidates && width <= quota.rows &&
        (limit < 0 || width <= static_cast<uint64_t>(limit)) && 12 * width + 8 <= quota.output_tokens);
    auto &alternative = plan.alternatives[i];
    alternative = {width, calls, output, 32 * calls + output + width, eligible};
    if (eligible && (!plan.chosen.width || alternative.score < plan.chosen.score)) {
      plan.chosen = alternative;
    }
  }
  plan.cold_budget_fit = plan.chosen.calls <= quota.calls && plan.evaluated_rows <= quota.rows &&
      plan.chosen.output_tokens <= quota.output_tokens;
  return plan;
}

struct SemanticFilterPlan
{
  SemanticQuota quota;
  uint64_t batch_size;
  std::string explanation;
  bool skip_input = false;
  bool read_cache = true, write_cache = true;
};

SemanticFilterPlan plan_semantic_filter(const SemanticFilterLogicalOperator &logical, const Session &session, bool indexed);
