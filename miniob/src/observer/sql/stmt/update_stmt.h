/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Wangyunlai on 2022/5/22.
//

#pragma once

#include "sql/stmt/filter_stmt.h"
#include "sql/stmt/stmt.h"

class Table;

struct UpdateAssignment
{
  const FieldMeta *field;
  unique_ptr<Expression> expression;
};

/**
 * @brief 更新语句
 * @ingroup Statement
 */
class UpdateStmt : public Stmt
{
public:
  UpdateStmt(Table *table, vector<UpdateAssignment> assignments, unique_ptr<FilterStmt> filter)
      : table_(table), assignments_(std::move(assignments)), filter_(std::move(filter))
  {}

  static RC create(Db *db, UpdateSqlNode &update_sql, Stmt *&stmt);
  StmtType type() const override { return StmtType::UPDATE; }
  Table *table() const { return table_; }
  FilterStmt *filter() const { return filter_.get(); }
  vector<UpdateAssignment> &assignments() { return assignments_; }

private:
  Table *table_;
  vector<UpdateAssignment> assignments_;
  unique_ptr<FilterStmt> filter_;
};
