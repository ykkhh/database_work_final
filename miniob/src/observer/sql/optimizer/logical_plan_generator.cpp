/* Copyright (c) 2023 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Wangyunlai on 2023/08/16.
//

#include "sql/optimizer/logical_plan_generator.h"

#include "common/log/log.h"

#include "sql/operator/calc_logical_operator.h"
#include "sql/operator/delete_logical_operator.h"
#include "sql/operator/update_logical_operator.h"
#include "sql/operator/explain_logical_operator.h"
#include "sql/operator/insert_logical_operator.h"
#include "sql/operator/join_logical_operator.h"
#include "sql/operator/logical_operator.h"
#include "sql/operator/predicate_logical_operator.h"
#include "sql/operator/project_logical_operator.h"
#include "sql/operator/table_get_logical_operator.h"
#include "sql/operator/group_by_logical_operator.h"
#include "sql/operator/order_by_logical_operator.h"
#include "sql/operator/view_logical_operator.h"
#include "sql/operator/semantic_filter_logical_operator.h"

#include "sql/stmt/calc_stmt.h"
#include "sql/stmt/delete_stmt.h"
#include "sql/stmt/explain_stmt.h"
#include "sql/stmt/filter_stmt.h"
#include "sql/stmt/insert_stmt.h"
#include "sql/stmt/select_stmt.h"
#include "sql/stmt/stmt.h"

#include "sql/expr/expression_iterator.h"

using namespace std;
using namespace common;

RC LogicalPlanGenerator::create(Stmt *stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  RC rc = RC::SUCCESS;
  switch (stmt->type()) {
    case StmtType::CALC: {
      CalcStmt *calc_stmt = static_cast<CalcStmt *>(stmt);

      rc = create_plan(calc_stmt, logical_operator);
    } break;

    case StmtType::SELECT: {
      SelectStmt *select_stmt = static_cast<SelectStmt *>(stmt);

      rc = create_plan(select_stmt, logical_operator);
    } break;

    case StmtType::INSERT: {
      InsertStmt *insert_stmt = static_cast<InsertStmt *>(stmt);

      rc = create_plan(insert_stmt, logical_operator);
    } break;

    case StmtType::UPDATE: {
      rc = create_plan(static_cast<UpdateStmt *>(stmt), logical_operator);
    } break;
    case StmtType::DELETE: {
      DeleteStmt *delete_stmt = static_cast<DeleteStmt *>(stmt);

      rc = create_plan(delete_stmt, logical_operator);
    } break;

    case StmtType::EXPLAIN: {
      ExplainStmt *explain_stmt = static_cast<ExplainStmt *>(stmt);

      rc = create_plan(explain_stmt, logical_operator);
    } break;
    default: {
      rc = RC::UNIMPLEMENTED;
    }
  }
  return rc;
}

RC LogicalPlanGenerator::create_plan(CalcStmt *calc_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  logical_operator.reset(new CalcLogicalOperator(std::move(calc_stmt->expressions())));
  return RC::SUCCESS;
}

namespace {
void split_conjunction(unique_ptr<Expression> expression, vector<unique_ptr<Expression>> &predicates)
{
  if (expression->type() == ExprType::CONJUNCTION) {
    auto &conjunction = static_cast<ConjunctionExpr &>(*expression);
    if (conjunction.conjunction_type() == ConjunctionExpr::Type::AND) {
      for (auto &child : conjunction.children()) {
        split_conjunction(std::move(child), predicates);
      }
      return;
    }
  }
  predicates.push_back(std::move(expression));
}

bool visit_relation_names(Expression &expression, string &name)
{
  if (expression.type() == ExprType::FIELD) {
    const char *relation = static_cast<FieldExpr &>(expression).table_name();
    if (name.empty()) {
      name = relation;
    }
    return name == relation;
  }
  if (expression.type() == ExprType::SUBQUERY || expression.type() == ExprType::OUTER_FIELD) {
    return false;
  }
  return OB_SUCC(ExpressionIterator::iterate_child_expr(expression, [&](unique_ptr<Expression> &child) {
    return visit_relation_names(*child, name) ? RC::SUCCESS : RC::UNSUPPORTED;
  }));
}
}  // namespace

RC LogicalPlanGenerator::create_plan(SelectStmt *select_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  unique_ptr<LogicalOperator> *last_oper = nullptr;

  unique_ptr<LogicalOperator> table_oper(nullptr);
  last_oper = &table_oper;
  unique_ptr<LogicalOperator> predicate_oper;

  // 内连接可以在连接前筛掉只依赖单表的 WHERE 条件。
  unordered_map<string, vector<unique_ptr<Expression>>> local_predicates;
  FilterStmt *filter = select_stmt->filter_stmt();
  if (filter != nullptr && select_stmt->relations().size() > 1) {
    vector<unique_ptr<Expression>> predicates;
    vector<unique_ptr<Expression>> remaining;
    split_conjunction(std::move(filter->condition()), predicates);
    for (auto &predicate : predicates) {
      string relation;
      if (visit_relation_names(*predicate, relation) && !relation.empty()) {
        local_predicates[relation].push_back(std::move(predicate));
      } else {
        remaining.push_back(std::move(predicate));
      }
    }
    if (!remaining.empty()) {
      auto and_expr = make_unique<ConjunctionExpr>(ConjunctionExpr::Type::AND, remaining);
      predicate_oper = make_unique<PredicateLogicalOperator>(std::move(and_expr));
    }
  } else {
    RC rc = create_plan(filter, predicate_oper);
    if (OB_FAIL(rc)) {
      return rc;
    }
  }

  for (auto &relation : select_stmt->relations()) {
    const string name = relation.alias.empty() ? relation.table->name() : relation.alias;
    auto predicates = local_predicates.find(name);
    unique_ptr<LogicalOperator> table_get_oper;
    if (relation.view_query) {
      unique_ptr<LogicalOperator> source;
      RC rc = create_plan(relation.view_query.get(), source);
      if (OB_FAIL(rc)) {
        return rc;
      }
      auto view = make_unique<ViewLogicalOperator>(relation.table, relation.alias);
      view->add_child(std::move(source));
      table_get_oper = std::move(view);
      if (predicates != local_predicates.end()) {
        auto condition = make_unique<ConjunctionExpr>(ConjunctionExpr::Type::AND, predicates->second);
        auto predicate = make_unique<PredicateLogicalOperator>(std::move(condition));
        predicate->add_child(std::move(table_get_oper));
        table_get_oper = std::move(predicate);
      }
    } else {
      auto scan = make_unique<TableGetLogicalOperator>(relation.table, ReadWriteMode::READ_ONLY, relation.alias);
      if (predicates != local_predicates.end()) {
        scan->set_predicates(std::move(predicates->second));
      }
      table_get_oper = std::move(scan);
    }
    if (table_oper == nullptr) {
      table_oper = std::move(table_get_oper);
    } else {
      JoinLogicalOperator *join_oper = new JoinLogicalOperator;
      join_oper->add_child(std::move(table_oper));
      join_oper->add_child(std::move(table_get_oper));
      table_oper = unique_ptr<LogicalOperator>(join_oper);
      // 在每一层 JOIN 后立即应用 ON，避免先生成所有表的笛卡尔积。
      if (relation.join_filter) {
        auto on = make_unique<PredicateLogicalOperator>(std::move(relation.join_filter->condition()));
        on->add_child(std::move(table_oper));
        table_oper = std::move(on);
      }
    }
  }

  if (!table_oper) {
    table_oper = make_unique<CalcLogicalOperator>(vector<unique_ptr<Expression>>{});
  }

  if (predicate_oper) {
    if (*last_oper) {
      predicate_oper->add_child(std::move(*last_oper));
    }

    last_oper = &predicate_oper;
  }

  unique_ptr<LogicalOperator> group_by_oper;
  RC rc = create_group_by_plan(select_stmt, group_by_oper);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create group by logical plan. rc=%s", strrc(rc));
    return rc;
  }

  unique_ptr<LogicalOperator> semantic_oper;
  if (!select_stmt->semantic_rule().empty()) {
    // LIMIT 0 needs no classification, including below blocking aggregation or sorting.
    const bool bounded_input = select_stmt->limit() == 0 || (!group_by_oper && select_stmt->order().empty());
    const int demand = bounded_input ? select_stmt->limit() : -1;
    semantic_oper = make_unique<SemanticFilterLogicalOperator>(select_stmt->semantic_column(),
        select_stmt->semantic_rule(), filter != nullptr, demand);
    semantic_oper->add_child(std::move(*last_oper));
    last_oper = &semantic_oper;
  }

  if (group_by_oper) {
    if (*last_oper) {
      group_by_oper->add_child(std::move(*last_oper));
    }

    last_oper = &group_by_oper;
  }

  unique_ptr<LogicalOperator> having_oper;
  if (select_stmt->having()) {
    having_oper = make_unique<PredicateLogicalOperator>(std::move(select_stmt->having()));
    having_oper->add_child(std::move(*last_oper));
    last_oper = &having_oper;
  }

  unique_ptr<LogicalOperator> order_oper;
  if (!select_stmt->order().empty() || select_stmt->limit() >= 0) {
    order_oper = make_unique<OrderByLogicalOperator>(std::move(select_stmt->order()), select_stmt->limit());
    order_oper->add_child(std::move(*last_oper));
    last_oper = &order_oper;
  }

  unique_ptr<LogicalOperator> project_oper = make_unique<ProjectLogicalOperator>(std::move(select_stmt->query_expressions()));
  if (*last_oper) {
    project_oper->add_child(std::move(*last_oper));
  }

  last_oper = &project_oper;

  logical_operator = std::move(*last_oper);
  return RC::SUCCESS;
}

RC LogicalPlanGenerator::create_plan(FilterStmt *filter_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  if (filter_stmt != nullptr) {
    logical_operator = make_unique<PredicateLogicalOperator>(std::move(filter_stmt->condition()));
  }
  return RC::SUCCESS;
}

RC LogicalPlanGenerator::create_plan(InsertStmt *insert_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  Table        *table = insert_stmt->table();
  vector<Value> values(insert_stmt->values(), insert_stmt->values() + insert_stmt->value_amount());

  InsertLogicalOperator *insert_operator = new InsertLogicalOperator(table, values);
  logical_operator.reset(insert_operator);
  return RC::SUCCESS;
}

RC LogicalPlanGenerator::create_plan(DeleteStmt *delete_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  Table                      *table       = delete_stmt->table();
  FilterStmt                 *filter_stmt = delete_stmt->filter_stmt();
  unique_ptr<LogicalOperator> table_get_oper(new TableGetLogicalOperator(table, ReadWriteMode::READ_WRITE));

  unique_ptr<LogicalOperator> predicate_oper;

  RC rc = create_plan(filter_stmt, predicate_oper);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  unique_ptr<LogicalOperator> delete_oper(new DeleteLogicalOperator(table));

  if (predicate_oper) {
    predicate_oper->add_child(std::move(table_get_oper));
    delete_oper->add_child(std::move(predicate_oper));
  } else {
    delete_oper->add_child(std::move(table_get_oper));
  }

  logical_operator = std::move(delete_oper);
  return rc;
}

RC LogicalPlanGenerator::create_plan(UpdateStmt *stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  auto scan = make_unique<TableGetLogicalOperator>(stmt->table(), ReadWriteMode::READ_WRITE);
  unique_ptr<LogicalOperator> predicate;
  RC rc = create_plan(stmt->filter(), predicate);
  if (OB_FAIL(rc)) {
    return rc;
  }

  auto update = make_unique<UpdateLogicalOperator>(stmt->table(), std::move(stmt->assignments()));
  if (predicate) {
    predicate->add_child(std::move(scan));
    update->add_child(std::move(predicate));
  } else {
    update->add_child(std::move(scan));
  }
  logical_operator = std::move(update);
  return RC::SUCCESS;
}

RC LogicalPlanGenerator::create_plan(ExplainStmt *explain_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  unique_ptr<LogicalOperator> child_oper;

  Stmt *child_stmt = explain_stmt->child();

  RC rc = create(child_stmt, child_oper);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to create explain's child operator. rc=%s", strrc(rc));
    return rc;
  }

  logical_operator = unique_ptr<LogicalOperator>(new ExplainLogicalOperator);
  logical_operator->add_child(std::move(child_oper));
  return rc;
}

RC LogicalPlanGenerator::create_group_by_plan(SelectStmt *select_stmt, unique_ptr<LogicalOperator> &logical_operator)
{
  vector<unique_ptr<Expression>> &group_by_expressions = select_stmt->group_by();
  vector<Expression *> aggregate_expressions;
  vector<unique_ptr<Expression>> &query_expressions = select_stmt->query_expressions();
  function<RC(unique_ptr<Expression>&)> collector = [&](unique_ptr<Expression> &expr) -> RC {
    RC rc = RC::SUCCESS;
    if (expr->type() == ExprType::AGGREGATION) {
      expr->set_pos(aggregate_expressions.size() + group_by_expressions.size());
      aggregate_expressions.push_back(expr.get());
    }
    rc = ExpressionIterator::iterate_child_expr(*expr, collector);
    return rc;
  };

  function<RC(unique_ptr<Expression>&)> bind_group_by_expr = [&](unique_ptr<Expression> &expr) -> RC {
    RC rc = RC::SUCCESS;
    for (size_t i = 0; i < group_by_expressions.size(); i++) {
      auto &group_by = group_by_expressions[i];
      if (expr->type() == ExprType::AGGREGATION) {
        break;
      } else if (expr->equal(*group_by)) {
        expr->set_pos(i);
        continue;
      } else {
        rc = ExpressionIterator::iterate_child_expr(*expr, bind_group_by_expr);
      }
    }
    return rc;
  };

 bool found_unbound_column = false;
  function<RC(unique_ptr<Expression>&)> find_unbound_column = [&](unique_ptr<Expression> &expr) -> RC {
    RC rc = RC::SUCCESS;
    if (expr->type() == ExprType::AGGREGATION) {
      // do nothing
    } else if (expr->pos() != -1) {
      // do nothing
    } else if (expr->type() == ExprType::FIELD) {
      found_unbound_column = true;
    }else {
      rc = ExpressionIterator::iterate_child_expr(*expr, find_unbound_column);
    }
    return rc;
  };
  

  auto visit = [&](unique_ptr<Expression> &expression) {
    bind_group_by_expr(expression);
    find_unbound_column(expression);
    collector(expression);
  };
  for (auto &expression : query_expressions) {
    visit(expression);
  }
  if (select_stmt->having()) {
    visit(select_stmt->having());
  }
  for (auto &key : select_stmt->order()) {
    visit(key.expression);
  }

  if (group_by_expressions.empty() && aggregate_expressions.empty()) {
    // 既没有group by也没有聚合函数，不需要group by
    return RC::SUCCESS;
  }

  if (found_unbound_column) {
    LOG_WARN("column must appear in the GROUP BY clause or must be part of an aggregate function");
    return RC::INVALID_ARGUMENT;
  }

  // 如果只需要聚合，但是没有group by 语句，需要生成一个空的group by 语句

  auto group_by_oper = make_unique<GroupByLogicalOperator>(std::move(group_by_expressions),
                                                           std::move(aggregate_expressions));
  logical_operator = std::move(group_by_oper);
  return RC::SUCCESS;
}
