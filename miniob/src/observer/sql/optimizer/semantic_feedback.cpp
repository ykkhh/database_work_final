#include "sql/optimizer/semantic_decision.h"
#include "sql/semantic/semantic_stats.h"
#include <mutex>
#include <unordered_map>

namespace {
struct Entry { SemanticFeedback value; uint64_t provider_samples = 0; double mean = 0, m2 = 0; std::string model; };
std::mutex feedback_mutex;
std::unordered_map<std::string, Entry> feedback;
uint64_t cost_sequence = 0;
}

SemanticFeedback semantic_feedback_read(const std::string &key)
{
  std::lock_guard lock(feedback_mutex);
  auto found = feedback.find(key);
  return found == feedback.end() ? SemanticFeedback{} : found->second.value;
}

void semantic_feedback_record(const std::string &key, const SemanticStats &s, bool full_scan, bool completed)
{
  // Never train on failed/partial/LIMIT executions or an EXPLAIN.
  if (!completed || s.status != "ok" || !s.candidates || key.empty()) return;
  std::lock_guard lock(feedback_mutex);
  if (feedback.size() >= 256 && !feedback.contains(key)) feedback.erase(feedback.begin());
  auto &entry = feedback[key];
  if (!entry.model.empty() && entry.model != s.model) entry = {};
  entry.model = s.model;
  auto &f = entry.value;
  ++f.samples;
  const auto judged = s.candidates - s.null_rows;
  // Replaying the same cached rows must not manufacture independent samples.
  // Use the most recent complete population with Beta(1,1) smoothing.
  f.observations = judged;
  const double positive = 1 + s.semantic_matches, negative = 1 + judged - s.semantic_matches;
  const auto n = positive + negative;
  f.selectivity = positive / n;
  f.selectivity_variance = positive * negative / (n * n * (n + 1));
  if (s.plan_order == "sql_first") f.sql_rows = s.candidates;
  if (full_scan) f.table_rows = s.sql_input_rows;
  if (s.cache_policy == "reuse" && judged) f.cache_hit_rate = double(s.cache_hits) / judged;
  if (s.provider_rows && s.usage_known) {
    f.input_per_row = double(s.input_tokens) / s.provider_rows;
    f.output_per_row = double(s.output_tokens) / s.provider_rows;
    ++entry.provider_samples;
    f.usage_samples = entry.provider_samples;
    f.cost_sequence = ++cost_sequence;
    const double value = f.output_per_row;
    const double delta = value - entry.mean;
    entry.mean += delta / entry.provider_samples;
    entry.m2 += delta * (value - entry.mean);
    f.output_variance = entry.provider_samples > 1 ? entry.m2 / (entry.provider_samples - 1) : value * value;
  }
  if (s.provider_calls) f.latency_per_call_ms = s.provider_elapsed_ms / s.provider_calls;
}
