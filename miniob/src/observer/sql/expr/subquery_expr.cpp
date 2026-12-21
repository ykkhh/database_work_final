#include "sql/expr/subquery_expr.h"

#include <optional>

#include "common/lang/defer.h"
#include "session/session.h"
#include "sql/optimizer/logical_plan_generator.h"
#include "sql/optimizer/physical_plan_generator.h"
#include "sql/parser/expression_binder.h"
#include "sql/stmt/select_stmt.h"
#include "storage/trx/trx.h"

struct SubqueryExpr::Query
{
  unique_ptr<SelectSqlNode> parsed;
  unique_ptr<PhysicalOperator> plan;
  shared_ptr<OuterRow> outer = make_shared<OuterRow>();
  AttrType type = AttrType::UNDEFINED;
  std::optional<Value> cached;
};

RC OuterFieldExpr::get_value(const Tuple &, Value &value) const
{
  if (outer_->tuple == nullptr) {
    return RC::INTERNAL;
  }
  return outer_->tuple->find_cell(TupleCellSpec(field_.table_name(), field_.field_name()), value);
}

SubqueryExpr::SubqueryExpr(Mode mode, unique_ptr<SelectSqlNode> query, unique_ptr<Expression> argument)
    : mode_(mode), query_(make_shared<Query>()), argument_(std::move(argument))
{
  query_->parsed = std::move(query);
}

SubqueryExpr::SubqueryExpr(Mode mode, shared_ptr<Query> query, unique_ptr<Expression> argument)
    : mode_(mode), query_(std::move(query)), argument_(std::move(argument))
{}

SubqueryExpr::~SubqueryExpr() = default;

unique_ptr<Expression> SubqueryExpr::copy() const
{
  return unique_ptr<Expression>(new SubqueryExpr(mode_, query_, argument_ ? argument_->copy() : nullptr));
}

AttrType SubqueryExpr::value_type() const
{
  return mode_ == Mode::SCALAR ? query_->type : AttrType::BOOLEANS;
}

RC SubqueryExpr::bind(BinderContext &context)
{
  if (argument_) {
    ExpressionBinder binder(context);
    vector<unique_ptr<Expression>> bound;
    RC rc = binder.bind_expression(argument_, bound);
    if (OB_FAIL(rc) || bound.size() != 1) {
      return OB_FAIL(rc) ? rc : RC::INVALID_ARGUMENT;
    }
    argument_ = std::move(bound.front());
  }
  if (query_->plan) {
    return RC::SUCCESS;
  }

  auto *session = Session::current_session();
  if (session == nullptr) {
    return RC::INTERNAL;
  }
  Stmt *stmt = nullptr;
  RC rc = SelectStmt::create(session->get_current_db(), *query_->parsed, stmt, &context, query_->outer);
  if (OB_FAIL(rc)) {
    return rc;
  }
  unique_ptr<SelectStmt> select(static_cast<SelectStmt *>(stmt));
  auto &projections = select->query_expressions();
  const bool exists = mode_ == Mode::EXISTS || mode_ == Mode::NOT_EXISTS;
  if (!exists && projections.size() != 1) {
    return RC::INVALID_ARGUMENT;
  }
  if (!exists) {
    query_->type = projections.front()->value_type();
  }

  unique_ptr<LogicalOperator> logical;
  LogicalPlanGenerator logical_generator;
  rc = logical_generator.create(select.get(), logical);
  if (OB_FAIL(rc)) {
    return rc;
  }
  PhysicalPlanGenerator physical_generator;
  rc = physical_generator.create(*logical, query_->plan, session);
  if (OB_FAIL(rc)) {
    return rc;
  }
  query_->parsed.reset();

  // 非关联标量子查询只执行一次，并在客户端收到外层表头前检查行数。
  if (!query_->outer->referenced && (mode_ == Mode::SCALAR || exists)) {
    auto *trx = session->current_trx();
    rc = trx->start_if_need();
    if (OB_FAIL(rc)) {
      return rc;
    }
    rc = query_->plan->open(trx);
    if (OB_SUCC(rc)) {
      rc = evaluate(query_->cached.emplace(), nullptr);
    }
    const RC close_rc = query_->plan->close();
    if (OB_SUCC(rc)) {
      rc = close_rc;
    }
  }
  return rc;
}

RC SubqueryExpr::get_value(const Tuple &tuple, Value &value) const
{
  if (query_->cached) {
    value = *query_->cached;
    return RC::SUCCESS;
  }

  Value argument;
  if (argument_) {
    RC rc = argument_->get_value(tuple, argument);
    if (OB_FAIL(rc)) {
      return rc;
    }
  }

  auto *session = Session::current_session();
  if (session == nullptr || !query_->plan) {
    return RC::INTERNAL;
  }

  // 相关表达式通过本次子查询的绑定读取外层行，不需要复制外层记录。
  const Tuple *previous = query_->outer->tuple;
  query_->outer->tuple = &tuple;
  DEFER(query_->outer->tuple = previous);
  RC rc = query_->plan->open(session->current_trx());
  if (OB_SUCC(rc)) {
    rc = evaluate(value, argument_ ? &argument : nullptr);
  }
  const RC close_rc = query_->plan->close();
  return OB_FAIL(rc) ? rc : close_rc;
}

RC SubqueryExpr::evaluate(Value &value, const Value *argument) const
{
  PhysicalOperator &plan = *query_->plan;
  RC rc = plan.next();
  if (rc != RC::SUCCESS && rc != RC::RECORD_EOF) {
    return rc;
  }

  if (mode_ == Mode::EXISTS || mode_ == Mode::NOT_EXISTS) {
    value.set_boolean((rc == RC::SUCCESS) == (mode_ == Mode::EXISTS));
    return RC::SUCCESS;
  }
  if (mode_ == Mode::SCALAR) {
    if (rc == RC::RECORD_EOF) {
      value.set_null();
      return RC::SUCCESS;
    }
    rc = plan.current_tuple()->cell_at(0, value);
    if (OB_FAIL(rc)) {
      return rc;
    }
    rc = plan.next();
    return rc == RC::RECORD_EOF ? RC::SUCCESS : (OB_SUCC(rc) ? RC::INVALID_ARGUMENT : rc);
  }

  bool unknown = false;
  while (OB_SUCC(rc)) {
    Value candidate;
    rc = plan.current_tuple()->cell_at(0, candidate);
    if (OB_FAIL(rc)) {
      return rc;
    }
    if (candidate.is_null() || argument->is_null()) {
      unknown = true;
    } else {
      const auto left = argument->attr_type();
      const auto right = candidate.attr_type();
      if (left != right && !(is_numerical_type(left) && is_numerical_type(right))) {
        return RC::SCHEMA_FIELD_TYPE_MISMATCH;
      }
      if (argument->compare(candidate) == 0) {
        value.set_boolean(mode_ == Mode::IN);
        return RC::SUCCESS;
      }
    }
    rc = plan.next();
  }
  if (rc != RC::RECORD_EOF) {
    return rc;
  }

  if (unknown) {
    value.set_null();
  } else {
    value.set_boolean(mode_ == Mode::NOT_IN);
  }
  return RC::SUCCESS;
}
