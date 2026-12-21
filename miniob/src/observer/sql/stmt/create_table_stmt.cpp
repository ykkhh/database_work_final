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

#include "common/log/log.h"
#include "common/types.h"
#include "sql/stmt/create_table_stmt.h"
#include "event/sql_debug.h"
#include "storage/db/db.h"

RC CreateTableStmt::create(Db *db, CreateTableSqlNode &create_table, Stmt *&stmt)
{
  StorageFormat storage_format = get_storage_format(create_table.storage_format.c_str());
  if (storage_format == StorageFormat::UNKNOWN_FORMAT) {
    return RC::INVALID_ARGUMENT;
  }
  unique_ptr<SelectStmt> query;
  if (create_table.query) {
    Stmt *child = nullptr;
    RC rc = SelectStmt::create(db, *create_table.query, child);
    if (OB_FAIL(rc)) {
      return rc;
    }
    query.reset(static_cast<SelectStmt *>(child));
    if (!query->semantic_rule().empty()) {
      return RC::UNSUPPORTED;
    }
    if (create_table.attr_infos.empty()) {
      rc = query->infer_columns(create_table.attr_infos, !create_table.view_columns.empty());
      if (OB_FAIL(rc)) {
        return rc;
      }
    } else if (create_table.attr_infos.size() != query->query_expressions().size()) {
      return RC::SCHEMA_FIELD_MISSING;
    }
    if (!create_table.view_columns.empty()) {
      if (create_table.view_columns.size() != create_table.attr_infos.size()) {
        return RC::SCHEMA_FIELD_MISSING;
      }
      for (size_t i = 0; i < create_table.view_columns.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
          if (strcasecmp(create_table.view_columns[i].c_str(), create_table.view_columns[j].c_str()) == 0) {
            return RC::SCHEMA_FIELD_MISSING;
          }
        }
        create_table.attr_infos[i].name = create_table.view_columns[i];
      }
    }
    if (create_table.view_definition.empty() &&
        (storage_format != StorageFormat::ROW_FORMAT || db->get_storage_engine() != StorageEngine::HEAP)) {
      return RC::UNSUPPORTED;
    }
  }

  auto *create = new CreateTableStmt(create_table.relation_name, create_table.attr_infos, create_table.primary_keys, storage_format);
  create->drop_foreign_key_ = create_table.drop_foreign_key;
  create->alter_ = create_table.alter;
  create->rename_ = std::move(create_table.rename);
  create->foreign_keys_ = std::move(create_table.foreign_keys);
  create->query_ = std::move(query);
  create->view_definition_ = std::move(create_table.view_definition);
  stmt = create;
  sql_debug("create table statement: table name %s", create_table.relation_name.c_str());
  return RC::SUCCESS;
}

StorageFormat CreateTableStmt::get_storage_format(const char *format_str) {
  StorageFormat format = StorageFormat::UNKNOWN_FORMAT;
  if (strlen(format_str) == 0) {
    format = StorageFormat::ROW_FORMAT;
  } else if (0 == strcasecmp(format_str, "ROW")) {
    format = StorageFormat::ROW_FORMAT;
  } else if (0 == strcasecmp(format_str, "PAX")) {
    format = StorageFormat::PAX_FORMAT;
  } else {
    format = StorageFormat::UNKNOWN_FORMAT;
  }
  return format;
}
