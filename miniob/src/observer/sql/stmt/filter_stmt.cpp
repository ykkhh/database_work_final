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

#include "sql/stmt/filter_stmt.h"
#include "sql/expr/expression_iterator.h"

namespace {
RC validate_filter(Expression &expression)
{
  if (expression.type() == ExprType::UNBOUND_AGGREGATION || expression.type() == ExprType::AGGREGATION) {
    return RC::INVALID_ARGUMENT;
  }
  return ExpressionIterator::iterate_child_expr(expression,
      [](unique_ptr<Expression> &child) { return validate_filter(*child); });
}
}  // namespace

RC FilterStmt::create(BinderContext &context, unique_ptr<Expression> &condition, FilterStmt *&stmt)
{
  stmt = nullptr;
  if (!condition) {
    return RC::SUCCESS;
  }

  RC rc = validate_filter(*condition);
  if (OB_FAIL(rc)) {
    return rc;
  }
  ExpressionBinder binder(context);
  vector<unique_ptr<Expression>> bound;
  rc = binder.bind_expression(condition, bound);
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (bound.size() != 1 || bound.front()->value_type() != AttrType::BOOLEANS) {
    return RC::INVALID_ARGUMENT;
  }
  stmt = new FilterStmt(std::move(bound.front()));
  return RC::SUCCESS;
}
