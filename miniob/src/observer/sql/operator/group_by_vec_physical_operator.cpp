/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "sql/operator/group_by_vec_physical_operator.h"

GroupByVecPhysicalOperator::GroupByVecPhysicalOperator(
    vector<unique_ptr<Expression>> &&group_by_exprs, vector<Expression *> &&expressions)
    : group_expressions_(std::move(group_by_exprs)), aggregate_expressions_(std::move(expressions))
{
  int column = 0;
  for (const auto &expression : group_expressions_) {
    output_chunk_.add_column(make_unique<Column>(expression->value_type(), expression->value_length()), column++);
  }
  for (Expression *expression : aggregate_expressions_) {
    output_chunk_.add_column(make_unique<Column>(expression->value_type(), expression->value_length()), column++);
  }
}

RC GroupByVecPhysicalOperator::open(Trx *trx)
{
  if (children_.size() != 1) {
    return RC::INTERNAL;
  }
  scanner_.reset();
  hash_table_ = make_unique<StandardAggregateHashTable>(aggregate_expressions_);
  output_chunk_.reset_data();
  RC rc = children_[0]->open(trx);
  if (OB_FAIL(rc)) {
    return rc;
  }
  Chunk input;
  while (OB_SUCC(rc = children_[0]->next(input))) {
    Chunk groups;
    Chunk aggregates;
    for (size_t i = 0; i < group_expressions_.size(); ++i) {
      auto column = make_unique<Column>();
      rc = group_expressions_[i]->get_column(input, *column);
      if (OB_FAIL(rc)) {
        return rc;
      }
      groups.add_column(std::move(column), i);
    }
    for (size_t i = 0; i < aggregate_expressions_.size(); ++i) {
      auto column = make_unique<Column>();
      auto *aggregate = static_cast<AggregateExpr *>(aggregate_expressions_[i]);
      rc = aggregate->child()->get_column(input, *column);
      if (OB_FAIL(rc)) {
        return rc;
      }
      aggregates.add_column(std::move(column), i);
    }
    rc = hash_table_->add_chunk(groups, aggregates);
    if (OB_FAIL(rc)) {
      return rc;
    }
    input.reset();
  }
  if (rc != RC::RECORD_EOF) {
    return rc;
  }
  scanner_ = make_unique<StandardAggregateHashTable::Scanner>(hash_table_.get());
  scanner_->open_scan();
  return RC::SUCCESS;
}

RC GroupByVecPhysicalOperator::next(Chunk &chunk)
{
  if (scanner_ == nullptr) {
    return RC::RECORD_EOF;
  }
  output_chunk_.reset_data();
  RC rc = scanner_->next(output_chunk_);
  if (OB_SUCC(rc)) {
    rc = chunk.reference(output_chunk_);
  }
  return rc;
}

RC GroupByVecPhysicalOperator::close()
{
  scanner_.reset();
  hash_table_.reset();
  return children_.empty() ? RC::SUCCESS : children_[0]->close();
}
