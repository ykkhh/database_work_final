#pragma once

#include "common/lang/string.h"
#include "sql/stmt/stmt.h"

class DatabaseStmt final : public Stmt
{
public:
  explicit DatabaseStmt(StmtType type, const string &database_name = {})
      : type_(type), database_name_(database_name)
  {}

  StmtType type() const override { return type_; }
  const string &database_name() const { return database_name_; }

private:
  StmtType type_;
  string   database_name_;
};
