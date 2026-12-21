#include "sql/optimizer/semantic_filter_plan.h"

#include <charconv>
#include <cstdlib>
#include <sstream>
#include <string_view>

#include "session/session.h"
#include "sql/operator/semantic_filter_logical_operator.h"
#include "storage/db/db.h"

namespace {
uint64_t env_limit(const char *name, uint64_t fallback)
{
  const char *raw = std::getenv(name);
  if (!raw) {
    return fallback;
  }
  std::string_view text(raw);
  uint64_t n = 0;
  const auto parsed = std::from_chars(text.data(), text.data() + text.size(), n);
  if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
    return 0; // A malformed administrative limit must not grant additional quota.
  }
  return std::min<uint64_t>(n, 1000000);
}
}  // namespace

SemanticFilterPlan plan_semantic_filter(const SemanticFilterLogicalOperator &logical, const Session &session, bool indexed)
{
  // A statement may tighten but never enlarge the administrative environment
  // quota. Negative session values mean inherit; dispatch remains authoritative.
  const auto rows = env_limit("MINI_OB_SEMANTIC_ROW_BUDGET", 1024);
  const auto calls = env_limit("MINI_OB_SEMANTIC_CALL_BUDGET", 128);
  const SemanticQuota quota{
      session.semantic_budget_rows() < 0 ? rows : std::min(rows, static_cast<uint64_t>(session.semantic_budget_rows())),
      session.semantic_budget_calls() < 0 ? calls : std::min(calls, static_cast<uint64_t>(session.semantic_budget_calls())),
      static_cast<uint64_t>(session.semantic_budget_tokens())};
  const Table *table = logical.column.table();
  const auto analyzed = table->db()->catalog().get_table_stats(table->table_id()).row_nums;
  const uint64_t table_rows = analyzed > 0 ? analyzed : 128;
  const uint64_t divisor = indexed ? 8 : logical.prefiltered ? 4 : 1;
  const uint64_t candidates = (table_rows + divisor - 1) / divisor;
  const auto comparison = compare_semantic_batches(candidates, logical.demand, quota);
  const auto &chosen = comparison.chosen;

  std::ostringstream description;
  description << logical.column.table_name() << "." << logical.column.field_name()
              << ", sql_first, batch=" << chosen.width << ", table_rows_est=" << table_rows
              << (analyzed > 0 ? "[ANALYZE]" : "[fallback]") << ", candidates_est=" << candidates
              << ", sql_selectivity_est=1/" << divisor << "[heuristic], semantic_selectivity_est=0.5[prior]"
              << ", naive_row_calls_est=" << table_rows << "[cold_full_scan], calls_est=" << chosen.calls
              << ", output_tokens_est=" << chosen.output_tokens << ", output_budget=" << quota.output_tokens
              << ", row_budget=" << quota.rows << ", call_budget=" << quota.calls
              << ", cold_budget_fit=" << (comparison.cold_budget_fit ? "yes" : "no") << ", batch_costs=";
  for (const auto &candidate : comparison.alternatives) {
    description << (candidate.width == 1 ? "" : "/") << candidate.width << "=" << candidate.score
                << (candidate.eligible ? "" : "[ineligible]");
  }
  description << ", cache_hits_est=0[cold], cache=content-lru512";
  return {quota, chosen.width, description.str(), logical.demand == 0};
}
