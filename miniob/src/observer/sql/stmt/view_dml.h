#pragma once

#include "sql/expr/expression.h"

class Db;

struct ViewDmlTarget
{
  Table *base = nullptr;
  const Table *view = nullptr;
  vector<const FieldMeta *> fields;
  unique_ptr<Expression> condition;

  RC resolve(Db *db, const Table &relation);
  const FieldMeta *base_field(const char *name) const;
  RC rewrite_expression(unique_ptr<Expression> &expression) const;
  RC rewrite_filter(unique_ptr<Expression> &filter);
};
