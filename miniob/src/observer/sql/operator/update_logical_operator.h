#pragma once

#include "sql/operator/logical_operator.h"
#include "sql/stmt/update_stmt.h"

class UpdateLogicalOperator : public LogicalOperator
{
public:
  UpdateLogicalOperator(Table *table, vector<UpdateAssignment> assignments)
      : table_(table), assignments_(std::move(assignments))
  {}

  LogicalOperatorType type() const override { return LogicalOperatorType::UPDATE; }
  OpType get_op_type() const override { return OpType::LOGICALUPDATE; }

  Table *table() const { return table_; }
  vector<UpdateAssignment> &assignments() { return assignments_; }

private:
  Table *table_;
  vector<UpdateAssignment> assignments_;
};
