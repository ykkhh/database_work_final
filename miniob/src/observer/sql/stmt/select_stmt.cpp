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
// Created by Wangyunlai on 2022/6/6.
//

#include "sql/stmt/select_stmt.h"
#include "catalog/semantic_catalog.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "sql/stmt/filter_stmt.h"
#include "storage/db/db.h"
#include "storage/table/table.h"
#include "sql/parser/expression_binder.h"
#include "sql/expr/expression_iterator.h"
#include "common/lang/defer.h"
#include "common/lang/unordered_set.h"
#include "sql/parser/parse.h"
#include "sql/expr/semantic_match_expr.h"
#include "sql/semantic/semantic_client.h"

using namespace std;
using namespace common;

namespace {
// A marker under OR stays in the tree and the ordinary binder rejects it.
RC extract_semantic(unique_ptr<Expression> &expr, unique_ptr<SemanticMatchExpr> &match)
{
  if (!expr) {
    return RC::SUCCESS;
  }
  if (expr->type() == ExprType::SEMANTIC_MATCH) {
    if (match) {
      return RC::UNSUPPORTED;
    }
    match.reset(static_cast<SemanticMatchExpr *>(expr.release()));
  } else if (expr->type() == ExprType::CONJUNCTION) {
    auto &and_expr = static_cast<ConjunctionExpr &>(*expr);
    if (and_expr.conjunction_type() == ConjunctionExpr::Type::AND) {
      auto &children = and_expr.children();
      for (auto &child : children) {
        RC rc = extract_semantic(child, match);
        if (OB_FAIL(rc)) {
          return rc;
        }
      }
      std::erase_if(children, [](const auto &child) { return !child; });
      if (children.size() == 1) {
        auto only = std::move(children.front());
        expr = std::move(only);
      }
    }
  }
  return RC::SUCCESS;
}

RC expand_view(Db *db, const Table &view, unique_ptr<SelectStmt> &select)
{
  // 例如底表被删除后用相同名字创建了依赖原视图的新视图，这时必须拒绝循环展开。
  static thread_local unordered_set<const Table *> expanding;
  if (!expanding.insert(&view).second) {
    return RC::INVALID_ARGUMENT;
  }
  DEFER(expanding.erase(&view));

  ParsedSqlResult result;
  RC rc = parse(view.table_meta().view_definition().c_str(), &result);
  if (OB_FAIL(rc)) {
    return rc;
  }
  auto &nodes = result.sql_nodes();
  if (nodes.size() != 1 || nodes.front()->flag != SCF_SELECT) {
    return RC::INVALID_ARGUMENT;
  }

  Stmt *stmt = nullptr;
  rc = SelectStmt::create(db, nodes.front()->selection, stmt);
  if (OB_SUCC(rc)) {
    select.reset(static_cast<SelectStmt *>(stmt));
  }
  return rc;
}

RC substitute_projection_alias(unique_ptr<Expression> &expression, const vector<unique_ptr<Expression>> &projections)
{
  if (expression->type() == ExprType::UNBOUND_FIELD) {
    const auto &field = static_cast<const UnboundFieldExpr &>(*expression);
    if (field.table_name()[0] == '\0') {
      const Expression *match = nullptr;
      for (const auto &candidate : projections) {
        if (!candidate->alias().empty() && strcasecmp(candidate->alias().c_str(), field.field_name()) == 0) {
          if (match != nullptr) {
            return RC::SCHEMA_FIELD_MISSING;
          }
          match = candidate.get();
        }
      }
      if (match != nullptr) {
        expression = match->copy();
        expression->set_name(match->name());
      }
    }
    return RC::SUCCESS;
  }

  if (expression->type() == ExprType::UNBOUND_AGGREGATION) {
    return RC::SUCCESS;
  }

  return ExpressionIterator::iterate_child_expr(*expression, [&](unique_ptr<Expression> &child) {
    return substitute_projection_alias(child, projections);
  });
}
}  // namespace

SelectStmt::~SelectStmt()
{
  if (nullptr != filter_stmt_) {
    delete filter_stmt_;
    filter_stmt_ = nullptr;
  }
}

RC SelectStmt::create(Db *db, SelectSqlNode &select_sql, Stmt *&stmt,
    const BinderContext *outer, shared_ptr<OuterRow> outer_row)
{
  if (nullptr == db) {
    LOG_WARN("invalid argument. db is null");
    return RC::INVALID_ARGUMENT;
  }

  BinderContext binder_context(outer, std::move(outer_row));

  // collect tables in `from` statement
  vector<SelectRelation> relations;
  for (auto &relation : select_sql.relations) {
    const char *table_name = relation.name.c_str();
    Table *table = db->find_table(table_name);
    if (nullptr == table) {
      LOG_WARN("no such table. db=%s, table_name=%s", db->name(), table_name);
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }

    const string &name = relation.alias.empty() ? relation.name : relation.alias;
    if (binder_context.find_table(name.c_str()) != nullptr) {
      return RC::INVALID_ARGUMENT;
    }
    binder_context.add_table(table, relation.alias);
    FilterStmt *join_filter = nullptr;
    RC rc = FilterStmt::create(binder_context, relation.join_condition, join_filter);
    if (OB_FAIL(rc)) {
      return rc;
    }
    unique_ptr<SelectStmt> view_query;
    if (table->is_view()) {
      rc = expand_view(db, *table, view_query);
      if (OB_FAIL(rc)) {
        delete join_filter;
        return rc;
      }
      if (view_query->query_expressions().size() != static_cast<size_t>(table->table_meta().field_num())) {
        delete join_filter;
        return RC::SCHEMA_FIELD_MISSING;
      }
    }
    relations.push_back({table, relation.alias, unique_ptr<FilterStmt>(join_filter), std::move(view_query)});
  }

  // collect query fields in `select` statement
  vector<unique_ptr<Expression>> bound_expressions;
  ExpressionBinder expression_binder(binder_context);
  
  for (unique_ptr<Expression> &expression : select_sql.expressions) {
    RC rc = expression_binder.bind_expression(expression, bound_expressions);
    if (OB_FAIL(rc)) {
      LOG_INFO("bind expression failed. rc=%s", strrc(rc));
      return rc;
    }
  }

  if (bound_expressions.empty()) {
    return RC::INVALID_ARGUMENT;
  }

  if (relations.size() > 1) {
    for (const auto &expression : bound_expressions) {
      if (expression->type() == ExprType::FIELD && expression->alias().empty()) {
        const auto &field = static_cast<const FieldExpr &>(*expression);
        expression->set_alias(string(field.table_name()) + "." + field.field_name());
      }
    }
  }

  vector<unique_ptr<Expression>> group_by_expressions;
  for (unique_ptr<Expression> &expression : select_sql.group_by) {
    RC rc = expression_binder.bind_expression(expression, group_by_expressions);
    if (OB_FAIL(rc)) {
      LOG_INFO("bind expression failed. rc=%s", strrc(rc));
      return rc;
    }
  }

  unique_ptr<Expression> having;
  if (select_sql.having) {
    RC rc = substitute_projection_alias(select_sql.having, bound_expressions);
    if (OB_FAIL(rc)) {
      return rc;
    }
    vector<unique_ptr<Expression>> bound;
    rc = expression_binder.bind_expression(select_sql.having, bound);
    if (OB_FAIL(rc) || bound.size() != 1) {
      return OB_FAIL(rc) ? rc : RC::INVALID_ARGUMENT;
    }
    having = std::move(bound.front());
  }

  for (auto &key : select_sql.order) {
    RC rc = substitute_projection_alias(key.expression, bound_expressions);
    if (OB_FAIL(rc)) {
      return rc;
    }
    vector<unique_ptr<Expression>> bound;
    rc = expression_binder.bind_expression(key.expression, bound);
    if (OB_FAIL(rc) || bound.size() != 1) {
      return OB_FAIL(rc) ? rc : RC::INVALID_ARGUMENT;
    }
    key.expression = std::move(bound.front());
  }

  unique_ptr<SemanticMatchExpr> semantic;
  RC rc = extract_semantic(select_sql.condition, semantic);
  if (OB_FAIL(rc)) {
    return rc;
  }
  Field semantic_column;
  string semantic_definition;
  if (semantic) {
    if (outer || relations.size() != 1 || relations.front().view_query) {
      return RC::UNSUPPORTED;
    }
    if (semantic->rule.find_first_not_of(" \t\r\n") == string::npos || semantic->rule.size() > SEMANTIC_MAX_RULE_BYTES) {
      return RC::INVALID_ARGUMENT;
    }
    if (semantic->rule[0] == '@') {
      SemanticDefinition definition;
      rc = SemanticCatalog::resolve(db->path(), semantic->rule, definition);
      if (rc != RC::SUCCESS) return rc;
      semantic_definition = definition.reference();
      semantic->rule = definition.expanded_rule();
    }
    vector<unique_ptr<Expression>> column;
    rc = expression_binder.bind_expression(semantic->column, column);
    if (OB_FAIL(rc)) {
      return rc;
    }
    if (column.size() != 1 || column.front()->type() != ExprType::FIELD ||
        column.front()->value_type() != AttrType::CHARS) {
      return RC::SCHEMA_FIELD_TYPE_MISMATCH;
    }
    semantic_column = static_cast<FieldExpr &>(*column.front()).field();
  }
  FilterStmt *filter_stmt = nullptr;
  rc = FilterStmt::create(binder_context, select_sql.condition, filter_stmt);
  if (rc != RC::SUCCESS) {
    LOG_WARN("cannot construct filter stmt");
    return rc;
  }

  // everything alright
  SelectStmt *select_stmt = new SelectStmt();

  if (semantic) {
    select_stmt->semantic_column_ = semantic_column;
    select_stmt->semantic_rule_ = std::move(semantic->rule);
    select_stmt->semantic_definition_ = std::move(semantic_definition);
  }
  select_stmt->relations_.swap(relations);
  select_stmt->query_expressions_.swap(bound_expressions);
  select_stmt->filter_stmt_ = filter_stmt;
  select_stmt->having_ = std::move(having);
  select_stmt->order_ = std::move(select_sql.order);
  select_stmt->limit_ = select_sql.limit;
  select_stmt->group_by_.swap(group_by_expressions);
  stmt                      = select_stmt;
  return RC::SUCCESS;
}


RC SelectStmt::infer_columns(vector<AttrInfoSqlNode> &columns, bool for_view) const
{
  columns.clear();
  for (const auto &expression : query_expressions_) {
    AttrInfoSqlNode column{};
    column.name = expression->display_name();
    column.type = expression->value_type();
    column.length = sizeof(int32_t);
    column.nullable = true;

    if (expression->type() == ExprType::FIELD) {
      const auto &field = static_cast<const FieldExpr &>(*expression).field();
      if (column.name == string(field.table_name()) + "." + field.field_name()) {
        column.name = field.field_name();
      }
      column.type = field.meta()->type();
      column.length = field.meta()->len();
      column.nullable = field.meta()->nullable();
    } else if (column.type == AttrType::CHARS) {
      column.length = std::max(1, expression->value_length());
    } else if (column.type == AttrType::NULLS) {
      column.type = AttrType::CHARS;
      column.length = 1;
    } else if (column.type == AttrType::BOOLEANS) {
      column.length = sizeof(bool);
    } else if (column.type != AttrType::INTS && column.type != AttrType::FLOATS && column.type != AttrType::DATES) {
      return RC::UNSUPPORTED;
    }

    if (column.name.empty()) {
      return RC::INVALID_ARGUMENT;
    }
    if (!for_view) {
      for (const auto &existing : columns) {
        if (strcasecmp(existing.name.c_str(), column.name.c_str()) == 0) {
          return RC::SCHEMA_FIELD_MISSING;
        }
      }
    }
    columns.push_back(std::move(column));
  }
  return RC::SUCCESS;
}
