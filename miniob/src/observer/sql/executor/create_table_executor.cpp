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
// Created by Wangyunlai on 2023/6/13.
//

#include "sql/executor/create_table_executor.h"

#include "common/log/log.h"
#include "event/session_event.h"
#include "event/sql_event.h"
#include "session/session.h"
#include "sql/stmt/create_table_stmt.h"
#include "storage/db/db.h"
#include "storage/trx/trx.h"
#include "sql/optimizer/logical_plan_generator.h"
#include "sql/optimizer/physical_plan_generator.h"

RC CreateTableExecutor::execute(SQLStageEvent *sql_event)
{
  Stmt    *stmt    = sql_event->stmt();
  Session *session = sql_event->session_event()->session();
  ASSERT(stmt->type() == StmtType::CREATE_TABLE,
      "create table executor can not run this command: %d",
      static_cast<int>(stmt->type()));

  CreateTableStmt *create_table_stmt = static_cast<CreateTableStmt *>(stmt);

  const char *table_name = create_table_stmt->table_name().c_str();
  Db *db = session->get_current_db();
  if (create_table_stmt->alter()) {
    Table *table = db->find_table(table_name);
    if (!table) return RC::SCHEMA_TABLE_NOT_EXIST;
    return table->alter_schema(create_table_stmt->rename(), create_table_stmt->foreign_keys(), create_table_stmt->drop_foreign_key());
  }
  if (db->find_table(table_name) != nullptr) {
    return RC::SCHEMA_TABLE_EXIST;
  }

  if (!create_table_stmt->view_definition().empty()) {
    return db->create_view(table_name, create_table_stmt->attr_infos(), create_table_stmt->view_definition());
  }

  vector<vector<Value>> rows;
  if (create_table_stmt->query() != nullptr) {
    unique_ptr<LogicalOperator> logical;
    LogicalPlanGenerator logical_generator;
    RC rc = logical_generator.create(create_table_stmt->query(), logical);
    if (OB_FAIL(rc)) {
      return rc;
    }
    unique_ptr<PhysicalOperator> physical;
    PhysicalPlanGenerator physical_generator;
    rc = physical_generator.create(*logical, physical, session);
    if (OB_FAIL(rc)) {
      return rc;
    }
    rc = physical->open(session->current_trx());
    if (OB_SUCC(rc)) {
      while (OB_SUCC(rc = physical->next())) {
        const Tuple &tuple = *physical->current_tuple();
        vector<Value> values(tuple.cell_num());
        for (int i = 0; i < tuple.cell_num(); ++i) {
          if (OB_FAIL(rc = tuple.cell_at(i, values[i]))) {
            break;
          }
        }
        if (OB_FAIL(rc)) {
          break;
        }
        rows.emplace_back(std::move(values));
      }
    }
    const RC close_rc = physical->close();
    if (rc != RC::RECORD_EOF) {
      return rc;
    }
    if (OB_FAIL(close_rc)) {
      return close_rc;
    }
  }

  RC rc = db->create_table(table_name, create_table_stmt->attr_infos(), create_table_stmt->primary_keys(),
      create_table_stmt->storage_format(), create_table_stmt->foreign_keys());
  if (OB_FAIL(rc) || rows.empty()) {
    return rc;
  }

  Table *table = db->find_table(table_name);
  for (auto &row : rows) {
    Record record;
    rc = table->make_record(row.size(), row.data(), record);
    if (OB_SUCC(rc)) {
      rc = table->insert_record(record);
    }
    if (OB_FAIL(rc)) {
      const RC cleanup = db->drop_table(table_name);
      if (OB_FAIL(cleanup)) {
        LOG_ERROR("Failed to remove incomplete CREATE TABLE AS SELECT result: %s", strrc(cleanup));
      }
      return rc;
    }
  }
  return RC::SUCCESS;
}