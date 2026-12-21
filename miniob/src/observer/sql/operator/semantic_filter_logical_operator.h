#pragma once
#include "sql/operator/logical_operator.h"

class SemanticFilterLogicalOperator final : public LogicalOperator
{
public:
  SemanticFilterLogicalOperator(const Field &column, const string &rule, bool prefiltered, int demand)
      : column(column), rule(rule), prefiltered(prefiltered), demand(demand) {}
  LogicalOperatorType type() const override { return LogicalOperatorType::SEMANTIC_FILTER; }

  Field column;
  string rule;
  bool prefiltered;
  int demand;  // Zero skips input; a positive bound requires an unordered, ungrouped LIMIT.
};
