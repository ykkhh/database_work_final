#pragma once

#include "common/lang/string.h"
#include "sql/stmt/stmt.h"

class DropTableStmt : public Stmt
{
public:
  explicit DropTableStmt(const string &table_name) : table_name_(table_name) {}

  StmtType type() const override { return StmtType::DROP_TABLE; }
  const string &table_name() const { return table_name_; }

private:
  string table_name_;
};