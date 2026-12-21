#pragma once

#include "sql/operator/logical_operator.h"

class ViewLogicalOperator : public LogicalOperator
{
public:
  ViewLogicalOperator(Table *view, string alias) : view_(view), alias_(std::move(alias)) {}
  LogicalOperatorType type() const override { return LogicalOperatorType::VIEW; }
  Table *view() const { return view_; }
  const string &alias() const { return alias_; }

private:
  Table *view_;
  string alias_;
};
