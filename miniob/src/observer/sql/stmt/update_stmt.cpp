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
// Created by Wangyunlai on 2022/5/22.
//

#include "sql/stmt/update_stmt.h"

#include "sql/expr/expression_iterator.h"
#include "sql/parser/expression_binder.h"
#include "storage/db/db.h"
#include "storage/table/table.h"
#include "sql/stmt/view_dml.h"

namespace {
RC validate_assignment_expression(Expression &expression)
{
  if (expression.type() == ExprType::AGGREGATION || expression.type() == ExprType::UNBOUND_AGGREGATION) {
    return RC::INVALID_ARGUMENT;
  }
  return ExpressionIterator::iterate_child_expr(expression,
      [](unique_ptr<Expression> &child) { return child ? validate_assignment_expression(*child) : RC::SUCCESS; });
}
}  // namespace

RC UpdateStmt::create(Db *db, UpdateSqlNode &update, Stmt *&stmt)
{
  Table *table = db->find_table(update.relation_name.c_str());
  if (table == nullptr) {
    return RC::SCHEMA_TABLE_NOT_EXIST;
  }
  if (table->is_view()) {
    ViewDmlTarget target;
    RC rc = target.resolve(db, *table);
    if (OB_FAIL(rc)) {
      return rc;
    }
    for (auto &[name, expression] : update.assignments) {
      const FieldMeta *field = target.base_field(name.c_str());
      if (field == nullptr) {
        return RC::SCHEMA_FIELD_NOT_EXIST;
      }
      name = field->name();
      if (OB_FAIL(rc = target.rewrite_expression(expression))) {
        return rc;
      }
    }
    if (OB_FAIL(rc = target.rewrite_filter(update.condition))) {
      return rc;
    }
    table = target.base;
  }
  if (table->table_meta().storage_engine() != StorageEngine::HEAP) {
    return RC::UNSUPPORTED;
  }

  BinderContext context;
  context.add_table(table);
  ExpressionBinder binder(context);
  vector<UpdateAssignment> assignments;
  for (auto &[name, expression] : update.assignments) {
    const FieldMeta *field = table->table_meta().field(name.c_str());
    if (field == nullptr || !field->visible()) {
      return RC::SCHEMA_FIELD_NOT_EXIST;
    }
    RC rc = validate_assignment_expression(*expression);
    if (OB_FAIL(rc)) {
      return rc;
    }
    vector<unique_ptr<Expression>> bound;
    rc = binder.bind_expression(expression, bound);
    if (OB_FAIL(rc)) {
      return rc;
    }
    if (bound.size() != 1 || bound.front()->type() == ExprType::STAR) {
      return RC::INVALID_ARGUMENT;
    }
    // 常量赋值在开始扫描前校验，包括 WHERE 没有匹配记录的情况。
    if (bound.front()->value_type() == AttrType::NULLS && !field->nullable()) {
      return RC::SCHEMA_FIELD_TYPE_MISMATCH;
    }
    if (bound.front()->type() == ExprType::VALUE && bound.front()->value_type() != field->value_type()) {
      const auto *constant = static_cast<const ValueExpr *>(bound.front().get());
      Value converted;
      rc = Value::cast_to(constant->get_value(), field->value_type(), converted);
      if (OB_FAIL(rc)) {
        return rc;
      }
      bound.front() = make_unique<ValueExpr>(converted);
    }
    assignments.push_back({field, std::move(bound.front())});
  }

  FilterStmt *filter = nullptr;
  RC rc = FilterStmt::create(context, update.condition, filter);
  if (OB_FAIL(rc)) {
    return rc;
  }
  stmt = new UpdateStmt(table, std::move(assignments), unique_ptr<FilterStmt>(filter));
  return RC::SUCCESS;
}
