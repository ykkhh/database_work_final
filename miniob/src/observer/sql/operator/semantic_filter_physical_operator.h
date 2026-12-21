#pragma once

#include "sql/operator/physical_operator.h"
#include "sql/optimizer/semantic_filter_plan.h"

class Session;

class SemanticFilterPhysicalOperator final : public PhysicalOperator
{
public:
  SemanticFilterPhysicalOperator(const Field &column, string rule, Session &session, SemanticFilterPlan plan);
  PhysicalOperatorType type() const override { return PhysicalOperatorType::SEMANTIC_FILTER; }
  RC open(Trx *trx) override;
  RC next() override;
  RC close() override;
  Tuple *current_tuple() override { return accepted_[cursor_ - 1].get(); }
  RC tuple_schema(TupleSchema &schema) const override { return children_.front()->tuple_schema(schema); }
  string param() const override { return plan_.explanation; }

private:
  RC fill_batch();
  RC fail(RC rc, const char *status);
  Session &session_;
  FieldExpr column_;
  string rule_;
  string cache_scope_;
  const SemanticFilterPlan plan_;
  vector<unique_ptr<ValueListTuple>> accepted_;
  size_t cursor_ = 0;
  bool eof_ = false;
};
