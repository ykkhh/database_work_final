#pragma once

#include "sql/expr/expression.h"

class BinderContext;
class PhysicalOperator;
struct SelectSqlNode;

struct OuterRow
{
  const Tuple *tuple = nullptr;
  bool referenced = false;
};

class OuterFieldExpr : public Expression
{
public:
  OuterFieldExpr(Field field, shared_ptr<OuterRow> outer) : field_(std::move(field)), outer_(std::move(outer)) {}

  ExprType type() const override { return ExprType::OUTER_FIELD; }
  AttrType value_type() const override { return field_.attr_type(); }
  RC get_value(const Tuple &tuple, Value &value) const override;
  unique_ptr<Expression> copy() const override { return make_unique<OuterFieldExpr>(field_, outer_); }

private:
  Field field_;
  shared_ptr<OuterRow> outer_;
};

class SubqueryExpr : public Expression
{
public:
  enum class Mode { SCALAR, IN, NOT_IN, EXISTS, NOT_EXISTS };

  SubqueryExpr(Mode mode, unique_ptr<SelectSqlNode> query, unique_ptr<Expression> argument = {});
  ~SubqueryExpr() override;

  ExprType type() const override { return ExprType::SUBQUERY; }
  AttrType value_type() const override;
  RC get_value(const Tuple &tuple, Value &value) const override;
  unique_ptr<Expression> copy() const override;
  RC bind(BinderContext &context);

private:
  struct Query;
  SubqueryExpr(Mode mode, shared_ptr<Query> query, unique_ptr<Expression> argument);
  RC evaluate(Value &value, const Value *argument) const;

  Mode mode_;
  shared_ptr<Query> query_;
  unique_ptr<Expression> argument_;
};
