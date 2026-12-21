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
// Created by Wangyunlai on 2023/4/25.
//

#include "sql/executor/command_executor.h"
#include "common/global_context.h"
#include "common/log/log.h"
#include "event/sql_event.h"
#include "sql/executor/analyze_table_executor.h"
#include "sql/executor/create_index_executor.h"
#include "sql/executor/create_table_executor.h"
#include "sql/executor/desc_table_executor.h"
#include "sql/executor/drop_table_executor.h"
#include "sql/executor/help_executor.h"
#include "sql/executor/load_data_executor.h"
#include "sql/executor/set_variable_executor.h"
#include "sql/executor/show_tables_executor.h"
#include "sql/executor/trx_begin_executor.h"
#include "sql/executor/trx_end_executor.h"
#include "sql/stmt/database_stmt.h"
#include "sql/stmt/semantic_definition_stmt.h"
#include "sql/stmt/stmt.h"
#include "sql/operator/string_list_physical_operator.h"
#include "storage/default/default_handler.h"
#include "storage/trx/mvcc_trx.h"

RC CommandExecutor::execute(SQLStageEvent *sql_event)
{
  Stmt *stmt = sql_event->stmt();

  sql_event->session_event()->session()->set_used_chunk_mode(false);
  RC rc = RC::SUCCESS;
  switch (stmt->type()) {
    case StmtType::CREATE_INDEX: {
      CreateIndexExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::CREATE_TABLE: {
      CreateTableExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::DROP_TABLE: {
      DropTableExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::DESC_TABLE: {
      DescTableExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::ANALYZE_TABLE: {
      AnalyzeTableExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::HELP: {
      HelpExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::CREATE_DATABASE: {
      const auto &database = static_cast<const DatabaseStmt &>(*stmt);
      rc = GCTX.handler_->create_db(database.database_name().c_str());
    } break;

    case StmtType::DROP_DATABASE: {
      const auto &database = static_cast<const DatabaseStmt &>(*stmt);
      rc = GCTX.handler_->drop_db(database.database_name().c_str());
      SqlResult *result = sql_event->session_event()->sql_result();
      if (rc == RC::LOCKED_CONCURRENCY_CONFLICT) {
        result->set_state_string("Database is in use; disconnect or switch to another database first");
      } else if (rc == RC::UNSUPPORTED) {
        result->set_state_string("Cannot drop the system database");
      }
    } break;

    case StmtType::CLEAR_DATABASE: {
      SessionEvent *event = sql_event->session_event();
      Session *session = event->session();
      if (session->is_trx_multi_operation_mode()) {
        event->sql_result()->set_state_string("End the transaction before clearing the database");
        rc = RC::UNSUPPORTED;
        break;
      }
      rc = GCTX.handler_->clear_db(session->get_current_db_name());
      if (rc == RC::LOCKED_CONCURRENCY_CONFLICT) {
        event->sql_result()->set_state_string("Another session is using this database");
      } else if (rc == RC::UNSUPPORTED && string(session->get_current_db_name()) == "sys") {
        event->sql_result()->set_state_string("Cannot clear the system database");
      }
    } break;

    case StmtType::CREATE_SEMANTIC:
    case StmtType::PUBLISH_SEMANTIC: {
      Db *db = sql_event->session_event()->session()->get_current_db();
      if (!db) { rc = RC::SCHEMA_DB_NOT_OPENED; break; }
      const auto &definition = static_cast<const SemanticDefinitionStmt &>(*stmt).definition();
      rc = stmt->type() == StmtType::CREATE_SEMANTIC ? SemanticCatalog::create(db->path(), definition) :
          SemanticCatalog::publish(db->path(), definition.name, definition.version);
    } break;

    case StmtType::SHOW_SEMANTIC_DEFINITIONS: {
      Db *db = sql_event->session_event()->session()->get_current_db();
      if (!db) { rc = RC::SCHEMA_DB_NOT_OPENED; break; }
      vector<SemanticDefinition> definitions;
      rc = SemanticCatalog::list(db->path(), definitions);
      if (rc != RC::SUCCESS) break;
      TupleSchema schema;
      for (const char *name : {"name", "version", "status", "rule", "positive_example", "negative_example", "reference"}) {
        schema.append_cell(name);
      }
      auto oper = make_unique<StringListPhysicalOperator>();
      for (const auto &definition : definitions) {
        vector<string> cells{definition.name, std::to_string(definition.version),
            definition.published ? "published" : "draft", definition.rule,
            definition.positive_example, definition.negative_example, definition.reference()};
        oper->append(cells.begin(), cells.end());
      }
      auto *result = sql_event->session_event()->sql_result();
      result->set_tuple_schema(schema);
      result->set_operator(std::move(oper));
    } break;

    case StmtType::SHOW_SEMANTIC_STATS: {
      const auto &s = sql_event->session_event()->session()->semantic_stats();
      TupleSchema schema;
      vector<string> cells;
      auto add = [&](const char *name, string value) {
        schema.append_cell(name);
        cells.push_back(std::move(value));
      };
      add("candidates", std::to_string(s.candidates));
      add("matched", std::to_string(s.matched));
      add("cache_hits", std::to_string(s.cache_hits));
      add("dedup_hits", std::to_string(s.dedup_hits));
      add("null_rows", std::to_string(s.null_rows));
      add("provider_rows", std::to_string(s.provider_rows));
      add("provider_calls", std::to_string(s.provider_calls));
      add("batch_size", std::to_string(s.batch_size));
      add("row_budget", std::to_string(s.row_budget));
      add("call_budget", std::to_string(s.call_budget));
      add("token_budget", std::to_string(s.token_budget));
      add("input_tokens", std::to_string(s.input_tokens));
      add("output_tokens", std::to_string(s.output_tokens));
      add("tokens", std::to_string(s.input_tokens + s.output_tokens));
      add("usage_known", s.usage_known ? "1" : "0");
      add("charged_output_tokens", std::to_string(s.charged_output_tokens));
      add("model", s.model);
      add("status", s.status);
      add("optimizer", s.optimizer);
      add("plan_order", s.plan_order);
      add("cache_policy", s.cache_policy);
      add("feedback_source", s.feedback_source);
      add("sql_input_rows", std::to_string(s.sql_input_rows));
      add("sql_output_rows", std::to_string(s.sql_output_rows));
      add("semantic_matches", std::to_string(s.semantic_matches));
      add("emitted_rows", std::to_string(s.emitted_rows));
      add("feedback_samples", std::to_string(s.feedback_samples));
      add("candidate_plans", std::to_string(s.candidate_plans));
      add("estimated_cost", std::to_string(s.estimated_cost));
      add("risk_penalty", std::to_string(s.risk_penalty));
      add("provider_elapsed_ms", std::to_string(s.provider_elapsed_ms));
      auto oper = make_unique<StringListPhysicalOperator>();
      oper->append(cells.begin(), cells.end());
      auto *result = sql_event->session_event()->sql_result();
      result->set_tuple_schema(schema);
      result->set_operator(std::move(oper));
    } break;

    case StmtType::SHOW_DATABASES: {
      vector<string> databases;
      rc = GCTX.handler_->all_databases(databases);
      if (OB_FAIL(rc)) {
        break;
      }
      auto oper = make_unique<StringListPhysicalOperator>();
      for (const string &database : databases) {
        oper->append(database);
      }
      TupleSchema schema;
      schema.append_cell("Database");
      SqlResult *result = sql_event->session_event()->sql_result();
      result->set_tuple_schema(schema);
      result->set_operator(std::move(oper));
    } break;

    case StmtType::USE_DATABASE: {
      const auto &database = static_cast<const DatabaseStmt &>(*stmt);
      rc = sql_event->session_event()->session()->set_current_db(database.database_name());
    } break;

    case StmtType::SHOW_TABLES: {
      ShowTablesExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::BEGIN: {
      TrxBeginExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::COMMIT:
    case StmtType::ROLLBACK: {
      TrxEndExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::SET_VARIABLE: {
      SetVariableExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::LOAD_DATA: {
      LoadDataExecutor executor;
      rc = executor.execute(sql_event);
    } break;

    case StmtType::SHOW_TOPK_STATS: {
      const auto &stats = sql_event->session_event()->session()->topk_stats();
      auto oper = make_unique<StringListPhysicalOperator>();
      TupleSchema schema;
      schema.append_cell("mode");
      schema.append_cell("input_rows");
      schema.append_cell("copied_rows");
      schema.append_cell("peak_retained_rows");
      if (stats) {
        vector<string> row{topk_mode_name(stats->mode), std::to_string(stats->input_rows),
            std::to_string(stats->copied_rows), std::to_string(stats->peak_retained_rows)};
        if (stats->mode == TopkMode::BOUND_HEAP) {
          schema.append_cell("state");
          schema.append_cell("scanned_pages");
          schema.append_cell("pruned_pages");
          row.emplace_back(stats->bounds_hit ? "hit" : "build");
          row.emplace_back(std::to_string(stats->scanned_pages));
          row.emplace_back(std::to_string(stats->pruned_pages));
        }
        oper->append(row.begin(), row.end());
      }
      SqlResult *result = sql_event->session_event()->sql_result();
      result->set_tuple_schema(schema);
      result->set_operator(std::move(oper));
    } break;

    case StmtType::VACUUM: {
      Session *session = sql_event->session_event()->session();
      Db     *db       = session->get_current_db();
      if (db == nullptr) {
        rc = RC::SCHEMA_DB_NOT_OPENED;
        break;
      }
      auto *mvcc_kit = dynamic_cast<MvccTrxKit *>(&db->trx_kit());
      if (mvcc_kit == nullptr) {
        sql_event->session_event()->sql_result()->set_state_string("VACUUM requires the MVCC transaction model");
        rc = RC::UNSUPPORTED;
        break;
      }

      VacuumStats stats;
      rc = mvcc_kit->vacuum(*db, stats);
      if (OB_FAIL(rc)) {
        break;
      }

      TupleSchema schema;
      schema.append_cell("oldest_active_snapshot");
      schema.append_cell("removed_versions");
      schema.append_cell("retained_versions");
      auto oper = make_unique<StringListPhysicalOperator>();
      oper->append(initializer_list<string>{std::to_string(stats.oldest_active_snapshot),
          std::to_string(stats.removed_versions), std::to_string(stats.retained_versions)});
      SqlResult *result = sql_event->session_event()->sql_result();
      result->set_tuple_schema(schema);
      result->set_operator(std::move(oper));
    } break;

    case StmtType::EXIT: {
      rc = RC::SUCCESS;
    } break;

    default: {
      LOG_ERROR("unknown command: %d", static_cast<int>(stmt->type()));
      rc = RC::UNIMPLEMENTED;
    } break;
  }

  if (OB_SUCC(rc) && stmt_type_ddl(stmt->type())) {
    // 每次做完DDL之后，做一次sync，保证元数据与日志保持一致
    rc = sql_event->session_event()->session()->get_current_db()->sync();
    LOG_INFO("sync db after ddl. rc=%d", rc);
  }

  return rc;
}
