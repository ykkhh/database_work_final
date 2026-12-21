#include "sql/operator/semantic_filter_physical_operator.h"

#include <algorithm>
#include <list>
#include <mutex>
#include <unordered_map>
#include <chrono>

#include "session/session.h"
#include "sql/semantic/semantic_client.h"
#include "storage/db/db.h"

namespace {
string framed(const string &part)
{
  return std::to_string(part.size()) + ":" + part;
}

// Entries contain exact bytes, including the deployment/prompt identity and rule.
// Keep at most 512 entries; rule, model identity and input lengths are bounded.
class VerdictCache
{
public:
  bool get(const string &key, bool &matched)
  {
    std::lock_guard lock(mutex_);
    auto hit = index_.find(key);
    if (hit == index_.end()) {
      return false;
    }
    order_.splice(order_.begin(), order_, hit->second);
    matched = hit->second->second;
    return true;
  }

  void put(const string &key, bool matched)
  {
    std::lock_guard lock(mutex_);
    auto hit = index_.find(key);
    if (hit != index_.end()) {
      order_.splice(order_.begin(), order_, hit->second);
      hit->second->second = matched;
      return;
    }
    order_.emplace_front(key, matched);
    index_.emplace(key, order_.begin());
    if (order_.size() > 512) {
      index_.erase(order_.back().first);
      order_.pop_back();
    }
  }

private:
  std::mutex mutex_;
  std::list<std::pair<string, bool>> order_;
  std::unordered_map<string, decltype(order_)::iterator> index_;
};
VerdictCache verdicts;
}  // namespace

SemanticFilterPhysicalOperator::SemanticFilterPhysicalOperator(
    const Field &column, string rule, Session &session, SemanticFilterPlan plan)
    : session_(session), column_(column), rule_(std::move(rule)), plan_(std::move(plan))
{
  const Table *table = column.table();
  cache_scope_ = framed(table->db()->name()) + framed(table->name()) + framed(column.field_name()) + framed(rule_);
}

RC SemanticFilterPhysicalOperator::open(Trx *trx)
{
  auto &s = session_.semantic_stats();
  s = {};
  s.batch_size = plan_.batch_size;
  s.row_budget = plan_.quota.rows;
  s.call_budget = plan_.quota.calls;
  s.token_budget = plan_.quota.output_tokens;
  s.status = "running";
  eof_ = plan_.skip_input;
  cursor_ = 0;
  accepted_.clear();
  RC rc = children_.front()->open(trx);
  return OB_FAIL(rc) ? fail(rc, "scan_error") : rc;
}

RC SemanticFilterPhysicalOperator::fail(RC rc, const char *status)
{
  session_.semantic_stats().status = status;
  return rc;
}

RC SemanticFilterPhysicalOperator::fill_batch()
{
  auto &s = session_.semantic_stats();
  auto &child = *children_.front();
  struct Candidate {
    unique_ptr<ValueListTuple> tuple;
    int pending = -1;
    bool matched = false;
  };
  vector<Candidate> candidates;
  vector<SemanticInput> misses;
  vector<string> keys;
  string prefix;
  for (size_t i = 0; i < s.batch_size; ++i) {
    RC rc = child.next();
    if (rc == RC::RECORD_EOF) {
      eof_ = true;
      break;
    }
    if (OB_FAIL(rc)) {
      return fail(rc, "scan_error");
    }
    ++s.candidates;
    Tuple &tuple = *child.current_tuple();
    Value value;
    rc = column_.get_value(tuple, value);
    if (OB_FAIL(rc)) {
      return fail(rc, "scan_error");
    }
    if (value.is_null()) {
      ++s.null_rows;
      continue;
    }
    const string text = value.get_string();
    if (text.size() > SEMANTIC_MAX_TEXT_BYTES) {
      return fail(RC::SEMANTIC_TEXT_TOO_LONG, "text_too_long");
    }
    if (s.model.empty()) {
      rc = semantic_model_namespace(s.model);
      if (OB_FAIL(rc) || s.model.empty() || s.model.size() > 1024) {
        return fail(RC::SEMANTIC_PROVIDER_ERROR, "provider_error");
      }
    }
    if (prefix.empty()) {
      prefix = framed(s.model) + cache_scope_;
    }
    string key = prefix + text;
    Candidate row;
    if (plan_.read_cache && verdicts.get(key, row.matched)) {
      ++s.cache_hits;
      if (!row.matched) {
        continue;
      }
    } else {
      auto existing = std::find(keys.begin(), keys.end(), key);
      row.pending = static_cast<int>(existing - keys.begin());
      if (existing == keys.end()) {
        keys.push_back(std::move(key));
        misses.push_back({static_cast<uint32_t>(row.pending), text});
      } else {
        ++s.dedup_hits;
      }
    }

    row.tuple = make_unique<ValueListTuple>();
    rc = ValueListTuple::make(tuple, *row.tuple);
    if (OB_FAIL(rc)) {
      return fail(rc, "scan_error");
    }
    candidates.push_back(std::move(row));
  }

  SemanticBatchResult result;
  if (!misses.empty()) {
    if (s.provider_calls >= s.call_budget || misses.size() > s.row_budget - s.provider_rows ||
        s.charged_output_tokens >= s.token_budget) {
      return fail(RC::SEMANTIC_BUDGET_EXCEEDED, "budget_exceeded");
    }
    const uint64_t cap = std::min(SEMANTIC_MAX_BATCH_OUTPUT_TOKENS, s.token_budget - s.charged_output_tokens);
    ++s.provider_calls;
    s.provider_rows += misses.size();
    // Reserve before sending. A timeout or malformed reply may still have incurred the full charge.
    s.charged_output_tokens += cap;
    const auto started = std::chrono::steady_clock::now();
    RC rc = semantic_classify_batch(s.model, rule_, misses, cap, result);
    s.provider_elapsed_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if (rc == RC::SEMANTIC_BUDGET_EXCEEDED) {
      s.usage_known = false;
      return fail(rc, "budget_exceeded");
    }
    if (OB_FAIL(rc) || result.verdicts.size() != misses.size() || result.charged_output_tokens > cap) {
      s.usage_known = false;
      return fail(RC::SEMANTIC_PROVIDER_ERROR, "provider_error");
    }
    for (size_t i = 0; i < misses.size(); ++i) {
      if (result.verdicts[i].id != misses[i].id) {
        s.usage_known = false;
        return fail(RC::SEMANTIC_PROVIDER_ERROR, "provider_error");
      }
    }
    s.charged_output_tokens -= cap - result.charged_output_tokens;
    s.usage_known &= result.usage.known;
    s.input_tokens += result.usage.input_tokens;
    s.output_tokens += result.usage.output_tokens;
    for (size_t i = 0; i < misses.size(); ++i) {
      if (plan_.write_cache) verdicts.put(keys[i], result.verdicts[i].matched);
    }
  }
  for (auto &row : candidates) {
    if (row.pending >= 0 ? result.verdicts[row.pending].matched : row.matched) {
      ++s.matched;
      ++s.semantic_matches;
      accepted_.push_back(std::move(row.tuple));
    }
  }
  return RC::SUCCESS;
}

RC SemanticFilterPhysicalOperator::next()
{
  while (cursor_ == accepted_.size()) {
    if (eof_) {
      return RC::RECORD_EOF;
    }
    accepted_.clear();
    cursor_ = 0;
    RC rc = fill_batch();
    if (OB_FAIL(rc)) {
      return rc;
    }
  }
  ++cursor_;
  return RC::SUCCESS;
}

RC SemanticFilterPhysicalOperator::close()
{
  accepted_.clear();
  auto &s = session_.semantic_stats();
  RC rc = children_.front()->close();
  if (s.status == "running") {
    s.status = OB_SUCC(rc) ? "ok" : "scan_error";
  }
  return rc;
}
