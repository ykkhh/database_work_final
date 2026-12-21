#pragma once

#include "sql/operator/physical_operator.h"
#include "sql/stmt/update_stmt.h"

class UpdatePhysicalOperator : public PhysicalOperator
{
public:
  UpdatePhysicalOperator(Table *table, vector<UpdateAssignment> assignments)
      : table_(table), assignments_(std::move(assignments))
  {}

  PhysicalOperatorType type() const override { return PhysicalOperatorType::UPDATE; }
  OpType get_op_type() const override { return OpType::UPDATE; }
  RC open(Trx *trx) override;
  RC next() override { return RC::RECORD_EOF; }
  RC close() override { return RC::SUCCESS; }
  Tuple *current_tuple() override { return nullptr; }

private:
  Table *table_;
  vector<UpdateAssignment> assignments_;
};
