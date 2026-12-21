#pragma once

#include "sql/operator/logical_operator.h"

class OrderByLogicalOperator : public LogicalOperator
{
public:
  OrderByLogicalOperator(vector<OrderBySqlNode> order, int limit)
      : order_(std::move(order)), limit_(limit)
  {}

  LogicalOperatorType type() const override { return LogicalOperatorType::ORDER_BY; }
  OpType get_op_type() const override { return OpType::LOGICALLIMIT; }
  vector<OrderBySqlNode> &order() { return order_; }
  int limit() const { return limit_; }

private:
  vector<OrderBySqlNode> order_;
  int limit_;
};
