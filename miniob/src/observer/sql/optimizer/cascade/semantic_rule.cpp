#include "sql/optimizer/cascade/semantic_rule.h"
#include "sql/optimizer/cascade/optimizer.h"
#include "sql/optimizer/physical_plan_generator.h"
#include "sql/optimizer/semantic_decision.h"
#include "sql/operator/semantic_filter_logical_operator.h"
#include "sql/operator/semantic_filter_physical_operator.h"
#include "sql/operator/table_get_logical_operator.h"
#include "sql/operator/table_scan_physical_operator.h"
#include "sql/operator/predicate_logical_operator.h"
#include "sql/operator/predicate_physical_operator.h"
#include "session/session.h"
#include "storage/db/db.h"
#include <iomanip>
#include <sstream>

namespace {
// The memo optimizes a fused single-table selection region. Outer ORDER/GROUP
// operators retain their established implementation; this is not join search.
struct Region {
  SemanticFilterLogicalOperator &semantic;
  Session &session;
  TableGetLogicalOperator *scan = nullptr;
  vector<const Expression *> predicates;
  vector<const Expression *> residual;
  string key;
  bool safe = true;
};

string expression_key(const Expression &expr)
{
  if (expr.type() == ExprType::FIELD) {
    const auto &field = static_cast<const FieldExpr &>(expr).field();
    return string(field.table_name()) + "." + field.field_name();
  }
  if (expr.type() == ExprType::VALUE) return static_cast<const ValueExpr &>(expr).get_value().to_string();
  if (expr.type() == ExprType::COMPARISON) {
    auto &comparison = const_cast<ComparisonExpr &>(static_cast<const ComparisonExpr &>(expr));
    return "(" + expression_key(*comparison.left()) + ":" + std::to_string(comparison.comp()) + ":" +
        expression_key(*comparison.right()) + ")";
  }
  return std::to_string(static_cast<int>(expr.type())) + ":" + expr.name();
}

bool safe_comparison(const Expression &expr)
{
  if (expr.type() != ExprType::COMPARISON) return false;
  auto &comparison = const_cast<ComparisonExpr &>(static_cast<const ComparisonExpr &>(expr));
  auto simple = [](const Expression &part) { return part.type() == ExprType::FIELD || part.type() == ExprType::VALUE; };
  // Exclude arithmetic, casts, functions, subqueries, OR and other expressions
  // whose errors/side effects could become observable after reordering.
  return simple(*comparison.left()) && simple(*comparison.right()) &&
      comparison.left()->value_type() == comparison.right()->value_type();
}

void collect_predicate(Expression &expr, vector<const Expression *> &out)
{
  if (expr.type() == ExprType::CONJUNCTION) {
    auto &conjunction = static_cast<ConjunctionExpr &>(expr);
    if (conjunction.conjunction_type() == ConjunctionExpr::Type::AND) {
      for (auto &child : conjunction.children()) collect_predicate(*child, out);
      return;
    }
  }
  out.push_back(&expr);
}

bool collect_region(LogicalOperator &node, Region &region)
{
  if (node.type() == LogicalOperatorType::TABLE_GET) {
    region.scan = &static_cast<TableGetLogicalOperator &>(node);
    for (auto &pred : region.scan->predicates()) collect_predicate(*pred, region.predicates);
    return true;
  }
  if (node.type() != LogicalOperatorType::PREDICATE || node.children().size() != 1) return false;
  for (auto &expr : node.expressions()) collect_predicate(*expr, region.residual);
  return collect_region(*node.children().front(), region);
}

unique_ptr<PhysicalOperator> filter(vector<const Expression *> expressions, unique_ptr<PhysicalOperator> child)
{
  if (expressions.empty()) return child;
  vector<unique_ptr<Expression>> copies;
  for (const auto *expr : expressions) copies.push_back(expr->copy());
  unique_ptr<Expression> condition;
  if (copies.size() == 1) condition = std::move(copies.front());
  else condition = make_unique<ConjunctionExpr>(ConjunctionExpr::Type::AND, copies);
  auto result = make_unique<PredicatePhysicalOperator>(std::move(condition));
  result->add_child(std::move(child));
  return result;
}

class CountRows final : public PhysicalOperator
{
public:
  CountRows(Session &session, bool input) : session_(session), input_(input) {}
  PhysicalOperatorType type() const override { return PhysicalOperatorType::PREDICATE; }
  string name() const override { return input_ ? "ObserveInput" : "ObserveSQLResult"; }
  RC open(Trx *trx) override { return children_.front()->open(trx); }
  RC next() override {
    RC rc = children_.front()->next();
    if (rc == RC::SUCCESS) {
      auto &s = session_.semantic_stats();
      ++(input_ ? s.sql_input_rows : s.sql_output_rows);
    }
    return rc;
  }
  RC close() override { return children_.front()->close(); }
  Tuple *current_tuple() override { return children_.front()->current_tuple(); }
  RC tuple_schema(TupleSchema &schema) const override { return children_.front()->tuple_schema(schema); }
private:
  Session &session_; bool input_;
};

unique_ptr<PhysicalOperator> observe(Session &session, bool input, unique_ptr<PhysicalOperator> child)
{
  auto result = make_unique<CountRows>(session, input);
  result->add_child(std::move(child));
  return result;
}

class SemanticPipelineLogical final : public LogicalOperator
{
public:
  explicit SemanticPipelineLogical(Region &region) : region(region) {}
  LogicalOperatorType type() const override { return LogicalOperatorType::SEMANTIC_FILTER; }
  OpType get_op_type() const override { return OpType::LOGICALSEMANTICPIPELINE; }
  unique_ptr<LogicalProperty> find_log_prop(const vector<LogicalProperty *> &) override {
    return make_unique<LogicalProperty>(0);
  }
  Region &region;
};

// Each implementation owns its entire physical region. Its memo expression has
// no external child groups, so its complete region cost is charged exactly once.
class SemanticPipelinePhysical final : public PhysicalOperator
{
public:
  SemanticPipelinePhysical(Session &session, SemanticDecisionCost cost, string explain, string key,
      uint64_t samples, uint64_t alternatives, bool refresh, int demand)
      : session_(session), cost_(cost), explanation_(std::move(explain)), key_(std::move(key)),
        samples_(samples), alternatives_(alternatives), refresh_(refresh), demand_(demand) {}
  PhysicalOperatorType type() const override { return PhysicalOperatorType::PREDICATE; }
  OpType get_op_type() const override { return OpType::SEMANTICPIPELINE; }
  string name() const override { return "SemanticDecision"; }
  string param() const override { return explanation_; }
  uint64_t hash() const override { return std::hash<string>()(cost_.id()); }
  bool operator==(const OperatorNode &other) const override {
    const auto *candidate = dynamic_cast<const SemanticPipelinePhysical *>(&other);
    return candidate && candidate->cost_.id() == cost_.id();
  }
  double calculate_cost(LogicalProperty *, const vector<LogicalProperty *> &, CostModel *) override { return cost_.total; }
  RC open(Trx *trx) override {
    completed_ = false;
    RC rc = children_.front()->open(trx);
    auto &s = session_.semantic_stats();
    s.plan_order = cost_.semantic_first ? "semantic_first" : "sql_first";
    s.cache_policy = refresh_ ? "refresh" : cost_.reuse_cache ? "reuse" : "bypass";
    s.feedback_source = samples_ ? "execution" : "prior";
    s.feedback_samples = samples_; s.candidate_plans = alternatives_;
    s.estimated_cost = cost_.expected; s.risk_penalty = cost_.risk;
    return rc;
  }
  RC next() override {
    RC rc = children_.front()->next();
    if (rc == RC::SUCCESS) ++session_.semantic_stats().emitted_rows;
    if (rc == RC::RECORD_EOF) completed_ = true;
    return rc;
  }
  RC close() override {
    RC rc = children_.front()->close();
    semantic_feedback_record(key_, session_.semantic_stats(), cost_.semantic_first, completed_ && demand_ < 0 && OB_SUCC(rc));
    return rc;
  }
  Tuple *current_tuple() override { return children_.front()->current_tuple(); }
  RC tuple_schema(TupleSchema &schema) const override { return children_.front()->tuple_schema(schema); }
private:
  Session &session_; SemanticDecisionCost cost_; string explanation_, key_;
  uint64_t samples_, alternatives_; bool refresh_, completed_ = false; int demand_;
};

string source_scope(const Region &region)
{
  const auto &column = region.semantic.column;
  auto frame = [](const string &s) { return std::to_string(s.size()) + ":" + s; };
  string key = frame(column.table()->db()->name()) + frame(column.table_name()) + frame(column.field_name()) +
      frame(region.semantic.rule);
  vector<string> filters;
  for (auto *expr : region.predicates) filters.push_back(expression_key(*expr));
  for (auto *expr : region.residual) filters.push_back(expression_key(*expr));
  std::sort(filters.begin(), filters.end());
  for (auto &expr : filters) key += frame(expr);
  return key;
}
} // namespace

LogicalSemanticPipelineToPhysical::LogicalSemanticPipelineToPhysical()
{
  type_ = RuleType::SEMANTIC_PIPELINE_TO_PHYSICAL;
  match_pattern_ = make_unique<Pattern>(OpType::LOGICALSEMANTICPIPELINE);
}

void LogicalSemanticPipelineToPhysical::transform(OperatorNode *input,
    vector<unique_ptr<OperatorNode>> *transformed, OptimizerContext *) const
{
  auto &region = static_cast<SemanticPipelineLogical *>(input)->region;
  auto &logical = region.semantic;
  auto &session = region.session;
  const auto quota = plan_semantic_filter(logical, session, false).quota;
  const auto analyzed = logical.column.table()->db()->catalog().get_table_stats(logical.column.table()->table_id()).row_nums;
  const auto sql_feedback = semantic_feedback_read(region.key + ":sql_first");
  const auto full_feedback = semantic_feedback_read(region.key + ":semantic_first");
  const auto pricing = semantic_shared_cost_profile(sql_feedback, full_feedback);
  struct Alternative { SemanticDecisionCost cost; SemanticDecisionInput input; SemanticFeedback feedback; };
  vector<Alternative> alternatives;
  const bool refresh = session.semantic_cache() == "refresh";
  for (bool first : {false, true}) {
    if (first && (!region.safe || logical.demand >= 0)) continue;
    const string order = first ? "semantic_first" : "sql_first";
    if (session.semantic_plan_order() != "auto" && session.semantic_plan_order() != order) continue;
    auto feedback = first ? full_feedback : sql_feedback;
    SemanticDecisionInput in;
    in.table_rows = full_feedback.table_rows >= 0 ? full_feedback.table_rows : analyzed > 0 ? analyzed : 128;
    in.sql_rows = sql_feedback.sql_rows >= 0 ? sql_feedback.sql_rows :
        (region.predicates.empty() && region.residual.empty() ? in.table_rows : in.table_rows / 4);
    in.selectivity = feedback.selectivity; in.selectivity_variance = feedback.selectivity_variance;
    in.cache_hit_rate = refresh ? 0 : feedback.cache_hit_rate;
    in.input_tokens_per_row = pricing.input_per_row; in.output_tokens_per_row = pricing.output_per_row;
    in.output_variance = pricing.output_variance; in.latency_per_call_ms = pricing.latency_per_call_ms;
    in.risk_weight = session.semantic_risk_weight(); in.demand = logical.demand;
    in.sql_cost_per_row = .02 * (region.predicates.size() + region.residual.size());
    in.forced_batch = session.semantic_batch_size(); in.forced_order = order;
    in.forced_cache = refresh ? "off" : session.semantic_cache(); in.reorder_safe = region.safe; in.quota = quota;
    for (auto &cost : semantic_decision_candidates(in)) alternatives.push_back({cost, in, feedback});
  }
  string cost_list;
  for (const auto &a : alternatives) {
    std::ostringstream item;
    item << std::fixed << std::setprecision(2) << (cost_list.empty() ? "" : "/") << a.cost.id()
         << "=" << a.cost.expected << "+" << a.cost.risk << "=" << a.cost.total;
    cost_list += item.str();
  }
  for (const auto &a : alternatives) {
    const auto &cost = a.cost;
    const string order = cost.semantic_first ? "semantic_first" : "sql_first";
    unique_ptr<PhysicalOperator> child;
    if (cost.semantic_first) {
      child = make_unique<TableScanPhysicalOperator>(region.scan->table(), region.scan->read_write_mode(), region.scan->alias());
      child = observe(session, true, std::move(child));
    } else {
      TableGetLogicalOperator scan(region.scan->table(), region.scan->read_write_mode(), region.scan->alias());
      vector<unique_ptr<Expression>> copies;
      for (auto *predicate : region.predicates) copies.push_back(predicate->copy());
      scan.set_predicates(std::move(copies));
      PhysicalPlanGenerator generator;
      if (OB_FAIL(generator.create(scan, child, &session))) continue;
      child = observe(session, true, std::move(child));
      child = filter(region.residual, std::move(child));
      child = observe(session, false, std::move(child));
    }
    std::ostringstream description;
    description << std::fixed << std::setprecision(4)
        << "optimizer=cascades_semantic, scope=single_table_selection, order=" << order
        << ", batch=" << cost.batch << ", cache=" << (refresh ? "refresh" : cost.reuse_cache ? "reuse" : "bypass")
        << ", expected_cost=" << cost.expected << ", risk_penalty=" << cost.risk << ", risk_weight=" << a.input.risk_weight
        << ", feedback_samples=" << a.feedback.samples << ", feedback_source=" << (a.feedback.samples ? "execution" : "prior")
        << ", feedback_model=last_observed_unverified, cache_estimate=not_a_guarantee"
        << ", cost_profile_source=" << (pricing.usage_samples ? "shared_execution" : "shared_prior")
        << ", cost_profile_samples=" << pricing.usage_samples << ", cost_distribution=last_observed_texts"
        << ", sql_input_scope=" << (cost.semantic_first ? "full_scan" : "scan_output")
        << ", equivalence=successful_deterministic_verdicts"
        << ", table_rows_est=" << a.input.table_rows << (full_feedback.table_rows >= 0 ? "[execution]" : analyzed > 0 ? "[ANALYZE]" : "[fallback]")
        << ", candidates_est=" << cost.rows << ", sql_selectivity_est=" << a.input.sql_rows / std::max(1.0, a.input.table_rows)
        << (sql_feedback.sql_rows >= 0 ? "[execution]" : "[prior]")
        << ", semantic_selectivity_est=" << a.input.selectivity << ", semantic_variance=" << a.input.selectivity_variance
        << ", calls_est=" << cost.calls << ", output_tokens_est=" << cost.output_tokens
        << ", output_budget=" << quota.output_tokens << ", row_budget=" << quota.rows << ", call_budget=" << quota.calls
        << ", cold_budget_fit=" << (cost.cold_budget_fit ? "yes" : "no")
        << ", candidate_plans=" << alternatives.size() << ", reorder=" << (region.safe && logical.demand < 0 ? "safe_comparisons" : "restricted")
        << ", candidate_costs=" << cost_list;
    if (logical.rule.starts_with("[Predicate @")) description << ", definition=" << logical.rule.substr(11, logical.rule.find(']') - 11);
    SemanticFilterPlan plan{quota, cost.batch, string(logical.column.table_name()) + "." + logical.column.field_name() + ", " + order,
        logical.demand == 0, cost.reuse_cache && !refresh, cost.reuse_cache || refresh};
    auto semantic = make_unique<SemanticFilterPhysicalOperator>(logical.column, logical.rule, session, std::move(plan));
    semantic->add_child(std::move(child));
    child = std::move(semantic);
    if (cost.semantic_first) {
      auto predicates = region.predicates;
      predicates.insert(predicates.end(), region.residual.begin(), region.residual.end());
      child = filter(std::move(predicates), std::move(child));
      child = observe(session, false, std::move(child));
    }
    auto candidate = make_unique<SemanticPipelinePhysical>(session, cost, description.str(), region.key + ":" + order,
        a.feedback.samples, alternatives.size(), refresh, logical.demand);
    candidate->add_child(std::move(child));
    transformed->push_back(std::move(candidate));
  }
}

RC optimize_semantic_pipeline(SemanticFilterLogicalOperator &logical, Session &session, unique_ptr<PhysicalOperator> &result)
{
  Region region{logical, session};
  if (logical.children().size() != 1 || !collect_region(*logical.children().front(), region) || !region.scan) return RC::UNSUPPORTED;
  for (auto *expr : region.predicates) region.safe &= safe_comparison(*expr);
  for (auto *expr : region.residual) region.safe &= safe_comparison(*expr);
  region.key = source_scope(region);
  if (session.semantic_plan_order() == "semantic_first" && (!region.safe || logical.demand >= 0)) return RC::UNSUPPORTED;
  SemanticPipelineLogical region_expression(region);
  Optimizer optimizer;
  result = optimizer.optimize(&region_expression);
  return result ? RC::SUCCESS : RC::INTERNAL;
}
