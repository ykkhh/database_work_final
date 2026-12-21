#pragma once
#include "sql/optimizer/cascade/rules.h"
#include "sql/operator/physical_operator.h"
class SemanticFilterLogicalOperator;
class Session;
class LogicalSemanticPipelineToPhysical final : public Rule
{
public:
  LogicalSemanticPipelineToPhysical();
  void transform(OperatorNode *, std::vector<std::unique_ptr<OperatorNode>> *, OptimizerContext *) const override;
};
RC optimize_semantic_pipeline(SemanticFilterLogicalOperator &, Session &, unique_ptr<PhysicalOperator> &);
