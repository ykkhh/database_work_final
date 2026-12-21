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
// Created by Longda on 2021/4/13.
//

#include <algorithm>

#include "parse_stage.h"

#include "common/conf/ini.h"
#include "common/io/io.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "event/session_event.h"
#include "event/sql_event.h"
#include "sql/parser/parse.h"

using namespace common;

namespace {
string format_parse_error(const ErrorSqlNode &error, const string &sql)
{
  // The lexer column is a byte offset from the start of the SQL buffer.
  const size_t offset = min(static_cast<size_t>(max(0, error.column)), sql.size());
  const size_t line = count(sql.begin(), sql.begin() + offset, '\n') + 1;
  const size_t previous_newline = offset == 0 ? string::npos : sql.rfind('\n', offset - 1);
  const size_t line_start = previous_newline == string::npos ? 0 : previous_newline + 1;
  size_t column = 1;
  for (size_t index = line_start; index < offset; index++) {
    if ((static_cast<unsigned char>(sql[index]) & 0xc0) != 0x80) {
      column++;
    }
  }

  string detail = "line " + to_string(line) + ", column " + to_string(column) + ": " + error.error_msg;
  const char *identifier_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_";
  if (offset < sql.size() && sql.find_first_of(identifier_chars, offset) == offset) {
    const size_t end = sql.find_first_not_of(identifier_chars, offset);
    detail += " near '" + sql.substr(offset, min(end - offset, size_t{64})) + "'";
  }
  return detail;
}
}  // namespace

RC ParseStage::handle_request(SQLStageEvent *sql_event)
{
  RC rc = RC::SUCCESS;

  SqlResult         *sql_result = sql_event->session_event()->sql_result();
  const string &sql        = sql_event->sql();

  ParsedSqlResult parsed_sql_result;

  parse(sql.c_str(), &parsed_sql_result);
  if (parsed_sql_result.sql_nodes().empty()) {
    sql_result->set_return_code(RC::SUCCESS);
    sql_result->set_state_string("");
    return RC::INTERNAL;
  }

  // The parser can reduce a valid prefix before it encounters an unexpected token.
  const ParsedSqlNode &last_node = *parsed_sql_result.sql_nodes().back();
  if (last_node.flag == SCF_ERROR) {
    rc = RC::SQL_SYNTAX;
    sql_result->set_return_code(rc);
    sql_result->set_state_string(format_parse_error(last_node.error, sql));
    return rc;
  }

  if (parsed_sql_result.sql_nodes().size() > 1) {
    LOG_WARN("got multi sql commands but only 1 will be handled");
  }
  sql_event->set_sql_node(std::move(parsed_sql_result.sql_nodes().front()));

  return RC::SUCCESS;
}
