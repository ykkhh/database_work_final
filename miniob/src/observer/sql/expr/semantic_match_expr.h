#pragma once
#include "sql/expr/expression.h"

// Ordinary expression evaluation must never invoke the provider per row.
class SemanticMatchExpr final : public Expression
{
public:
  SemanticMatchExpr(unique_ptr<Expression> column, string rule)
      : column(std::move(column)), rule(std::move(rule)) {}
  unique_ptr<Expression> copy() const override { return make_unique<SemanticMatchExpr>(column->copy(), rule); }
  ExprType type() const override { return ExprType::SEMANTIC_MATCH; }
  AttrType value_type() const override { return AttrType::BOOLEANS; }
  RC get_value(const Tuple &, Value &) const override { return RC::UNSUPPORTED; }

  unique_ptr<Expression> column;
  string rule;
};
