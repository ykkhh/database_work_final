#include "sql/stmt/view_dml.h"

#include <algorithm>

#include "sql/expr/expression_iterator.h"
#include "sql/parser/expression_binder.h"
#include "sql/parser/parse.h"
#include "storage/db/db.h"

namespace {
RC rewrite_fields(unique_ptr<Expression> &expression,
    const function<RC(const UnboundFieldExpr &, unique_ptr<Expression> &)> &rewrite)
{
  if (!expression) {
    return RC::SUCCESS;
  }
  if (expression->type() == ExprType::SUBQUERY || expression->type() == ExprType::UNBOUND_AGGREGATION) {
    return RC::UNSUPPORTED;
  }
  if (expression->type() == ExprType::UNBOUND_FIELD) {
    return rewrite(static_cast<const UnboundFieldExpr &>(*expression), expression);
  }
  return ExpressionIterator::iterate_child_expr(*expression, [&](unique_ptr<Expression> &child) {
    return rewrite_fields(child, rewrite);
  });
}
}  // namespace

RC ViewDmlTarget::resolve(Db *db, const Table &relation)
{
  ParsedSqlResult result;
  RC rc = parse(relation.table_meta().view_definition().c_str(), &result);
  if (OB_FAIL(rc)) {
    return rc;
  }
  auto &nodes = result.sql_nodes();
  if (nodes.size() != 1 || nodes.front()->flag != SCF_SELECT) {
    return RC::INVALID_ARGUMENT;
  }
  auto &select = nodes.front()->selection;
  if (select.relations.size() != 1 || !select.group_by.empty() || select.having ||
      !select.order.empty() || select.limit >= 0) {
    return RC::UNSUPPORTED;
  }

  const auto &source = select.relations.front();
  base = db->find_table(source.name.c_str());
  if (base == nullptr) {
    return RC::SCHEMA_TABLE_NOT_EXIST;
  }
  if (base->is_view()) {
    return RC::UNSUPPORTED;
  }
  view = &relation;

  BinderContext context;
  context.add_table(base, source.alias);
  ExpressionBinder binder(context);
  vector<unique_ptr<Expression>> projections;
  for (auto &expression : select.expressions) {
    rc = binder.bind_expression(expression, projections);
    if (OB_FAIL(rc)) {
      return rc;
    }
  }
  if (projections.size() != static_cast<size_t>(view->table_meta().field_num())) {
    return RC::SCHEMA_FIELD_MISSING;
  }
  for (const auto &expression : projections) {
    if (expression->type() != ExprType::FIELD) {
      return RC::UNSUPPORTED;
    }
    const auto *field = static_cast<const FieldExpr &>(*expression).field().meta();
    if (std::ranges::find(fields, field) != fields.end()) {
      return RC::UNSUPPORTED;
    }
    fields.push_back(field);
  }

  condition = std::move(select.condition);
  const string &source_name = source.alias.empty() ? source.name : source.alias;
  return rewrite_fields(condition, [&](const UnboundFieldExpr &field, unique_ptr<Expression> &slot) {
    if (field.table_name()[0] != '\0' && strcasecmp(field.table_name(), source_name.c_str()) != 0) {
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }
    slot = make_unique<UnboundFieldExpr>(base->name(), field.field_name());
    return RC::SUCCESS;
  });
}

const FieldMeta *ViewDmlTarget::base_field(const char *name) const
{
  for (size_t i = 0; i < fields.size(); ++i) {
    if (strcmp(view->table_meta().field(i)->name(), name) == 0) {
      return fields[i];
    }
  }
  return nullptr;
}

RC ViewDmlTarget::rewrite_expression(unique_ptr<Expression> &expression) const
{
  return rewrite_fields(expression, [&](const UnboundFieldExpr &field, unique_ptr<Expression> &slot) {
    if (field.table_name()[0] != '\0' && strcasecmp(field.table_name(), view->name()) != 0) {
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }
    const FieldMeta *mapped = base_field(field.field_name());
    if (mapped == nullptr) {
      return RC::SCHEMA_FIELD_NOT_EXIST;
    }
    slot = make_unique<UnboundFieldExpr>(base->name(), mapped->name());
    return RC::SUCCESS;
  });
}

RC ViewDmlTarget::rewrite_filter(unique_ptr<Expression> &filter)
{
  RC rc = rewrite_expression(filter);
  if (OB_FAIL(rc) || !condition) {
    return rc;
  }
  if (!filter) {
    filter = std::move(condition);
  } else {
    // 保留视图的筛选条件，让底表中不可见的行不被改动。
    vector<unique_ptr<Expression>> conditions;
    conditions.emplace_back(std::move(condition));
    conditions.emplace_back(std::move(filter));
    filter = make_unique<ConjunctionExpr>(ConjunctionExpr::Type::AND, conditions);
  }
  return RC::SUCCESS;
}
