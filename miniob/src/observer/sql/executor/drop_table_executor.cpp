#include "sql/executor/drop_table_executor.h"

#include "common/global_context.h"
#include "event/session_event.h"
#include "event/sql_event.h"
#include "session/session.h"
#include "sql/stmt/drop_table_stmt.h"
#include "storage/default/default_handler.h"

RC DropTableExecutor::execute(SQLStageEvent *sql_event)
{
  auto *stmt = static_cast<DropTableStmt *>(sql_event->stmt());
  auto *session = sql_event->session_event()->session();
  if (session->is_trx_multi_operation_mode()) {
    sql_event->session_event()->sql_result()->set_state_string("End the transaction before dropping a table");
    return RC::UNSUPPORTED;
  }
  RC rc = GCTX.handler_->drop_table(session->get_current_db_name(), stmt->table_name().c_str());
  if (rc == RC::LOCKED_CONCURRENCY_CONFLICT) {
    sql_event->session_event()->sql_result()->set_state_string("Another session is using this database");
  }
  return rc;
}
