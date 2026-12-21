/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Longda on 2021/4/13.
//

#include <algorithm>
#include <string.h>

#include "optimize_stage.h"

#include "common/conf/ini.h"
#include "common/io/io.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "event/session_event.h"
#include "event/sql_event.h"
#include "sql/expr/expression_iterator.h"
#include "sql/operator/logical_operator.h"
#include "sql/operator/group_by_logical_operator.h"
#include "sql/operator/table_get_logical_operator.h"
#include "sql/stmt/stmt.h"
#include "sql/optimizer/cascade/optimizer.h"
#include "sql/optimizer/optimizer_utils.h"

using namespace std;
using namespace common;

static bool contains_semantic(LogicalOperator &oper)
{
  return oper.type() == LogicalOperatorType::SEMANTIC_FILTER || std::ranges::any_of(oper.children(),
      [](const auto &child) { return contains_semantic(*child); });
}

RC OptimizeStage::handle_request(SQLStageEvent *sql_event)
{
  unique_ptr<LogicalOperator> logical_operator;

  RC rc = create_logical_plan(sql_event, logical_operator);
  if (rc != RC::SUCCESS) {
    if (rc != RC::UNIMPLEMENTED) {
      LOG_WARN("failed to create logical plan. rc=%s", strrc(rc));
    }
    return rc;
  }

  ASSERT(logical_operator, "logical operator is null");

  // TODO: unify the RBO and CBO
  rc = rewrite(logical_operator);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to rewrite plan. rc=%s", strrc(rc));
    return rc;
  }

  // TODO: better way
  logical_operator->generate_general_child();
  Optimizer optimizer;
  // TODO: error handle
  unique_ptr<PhysicalOperator> physical_operator;
  // Semantic selection regions are optimized in their own Cascades memo by
  // PhysicalPlanGenerator. Outer ORDER/GROUP implementations are not yet in the
  // legacy whole-query Cascades ruleset, so compose them around that winner.
  if (sql_event->session_event()->session()->use_cascade() && logical_operator->type() != LogicalOperatorType::UPDATE &&
      !contains_semantic(*logical_operator)) {
    physical_operator = optimizer.optimize(logical_operator.get());
    if (!physical_operator) {
      rc = RC::INTERNAL;
      LOG_WARN("failed to optimize logical plan. rc=%s", strrc(rc));
      return rc;
    }
    string phys_plan_str = OptimizerUtils::dump_physical_plan(physical_operator);

    LOG_INFO("cascade physical plan:\n%s", phys_plan_str.c_str());
  } else {
    rc = generate_physical_plan(logical_operator, physical_operator, sql_event->session_event()->session());
    if (rc != RC::SUCCESS) {
      if (rc == RC::UNSUPPORTED && contains_semantic(*logical_operator) &&
          sql_event->session_event()->session()->semantic_plan_order() == "semantic_first") {
        sql_event->session_event()->sql_result()->set_state_string(
            "semantic_plan_order=semantic_first requires simple same-type comparisons and no LIMIT; "
            "use auto or sql_first for this query");
      }
      LOG_WARN("failed to generate physical plan. rc=%s", strrc(rc));
      return rc;
    }
  }

  sql_event->set_operator(std::move(physical_operator));

  return rc;
}

RC OptimizeStage::optimize(unique_ptr<LogicalOperator> &oper)
{
  // do nothing
  return RC::SUCCESS;
}

namespace {
bool requires_row_expression(Expression &expression)
{
  if (expression.type() == ExprType::SUBQUERY || expression.type() == ExprType::OUTER_FIELD) {
    return true;
  }
  if (expression.type() == ExprType::CONJUNCTION &&
      static_cast<ConjunctionExpr &>(expression).conjunction_type() == ConjunctionExpr::Type::OR) {
    return true;
  }
  if (expression.type() == ExprType::ARITHMETIC &&
      static_cast<ArithmeticExpr &>(expression).arithmetic_type() == ArithmeticExpr::Type::DIV) {
    return true;
  }
  bool requires_row = false;
  ExpressionIterator::iterate_child_expr(expression, [&](unique_ptr<Expression> &child) {
    requires_row |= child != nullptr && requires_row_expression(*child);
    return RC::SUCCESS;
  });
  return requires_row;
}

bool supports_chunk_execution(LogicalOperator &plan)
{
  if (!LogicalOperator::can_generate_vectorized_operator(plan.type()) || plan.type() == LogicalOperatorType::JOIN) {
    return false;
  }
  if (plan.type() == LogicalOperatorType::TABLE_GET) {
    const auto &meta = static_cast<TableGetLogicalOperator &>(plan).table()->table_meta();
    return meta.storage_format() == StorageFormat::PAX_FORMAT && !meta.has_nullable_fields() && !meta.has_text_fields();
  }
  if (std::ranges::any_of(plan.expressions(), [](const auto &expr) { return requires_row_expression(*expr); })) {
    return false;
  }
  if (plan.type() == LogicalOperatorType::GROUP_BY) {
    auto &group = static_cast<GroupByLogicalOperator &>(plan);
    for (Expression *expression : group.aggregate_expressions()) {
      auto *aggregate = static_cast<AggregateExpr *>(expression);
      if (aggregate->aggregate_type() != AggregateExpr::Type::SUM ||
          (aggregate->child()->value_type() != AttrType::INTS && aggregate->child()->value_type() != AttrType::FLOATS)) {
        return false;
      }
    }
  }
  return std::ranges::all_of(plan.children(), [](const auto &child) { return supports_chunk_execution(*child); });
}
}  // namespace

RC OptimizeStage::generate_physical_plan(
    unique_ptr<LogicalOperator> &logical_operator, unique_ptr<PhysicalOperator> &physical_operator, Session *session)
{
  RC rc = RC::SUCCESS;
  if (session->get_execution_mode() == ExecutionMode::CHUNK_ITERATOR && supports_chunk_execution(*logical_operator)) {
    LOG_TRACE("use chunk iterator");
    session->set_used_chunk_mode(true);
    rc    = physical_plan_generator_.create_vec(*logical_operator, physical_operator, session);
  } else {
    LOG_TRACE("use tuple iterator");
    session->set_used_chunk_mode(false);
    rc = physical_plan_generator_.create(*logical_operator, physical_operator, session);
  }
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to create physical operator. rc=%s", strrc(rc));
  }
  return rc;
}

RC OptimizeStage::rewrite(unique_ptr<LogicalOperator> &logical_operator)
{
  RC rc = RC::SUCCESS;

  bool change_made = false;
  do {
    change_made = false;
    rc          = rewriter_.rewrite(logical_operator, change_made);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to do expression rewrite on logical plan. rc=%s", strrc(rc));
      return rc;
    }
  } while (change_made);

  return rc;
}

RC OptimizeStage::create_logical_plan(SQLStageEvent *sql_event, unique_ptr<LogicalOperator> &logical_operator)
{
  Stmt *stmt = sql_event->stmt();
  if (nullptr == stmt) {
    return RC::UNIMPLEMENTED;
  }

  return logical_plan_generator_.create(stmt, logical_operator);
}
