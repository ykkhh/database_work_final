#pragma once
#include "catalog/semantic_catalog.h"
#include "sql/stmt/stmt.h"

class SemanticDefinitionStmt final : public Stmt
{
public:
  SemanticDefinitionStmt(StmtType type, const SemanticDefinition &definition)
      : type_(type), definition_(definition) {}
  StmtType type() const override { return type_; }
  const SemanticDefinition &definition() const { return definition_; }
private:
  StmtType type_;
  SemanticDefinition definition_;
};
