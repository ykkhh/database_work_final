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
// Created by Wangyunlai on 2021/5/12.
//

#include "session/session.h"
#include "common/global_context.h"
#include "storage/db/db.h"
#include "storage/default/default_handler.h"
#include "storage/trx/trx.h"

const char *topk_mode_name(TopkMode mode)
{
  switch (mode) {
    case TopkMode::FULL_SORT: return "full_sort";
    case TopkMode::EAGER_HEAP: return "eager_heap";
    case TopkMode::LAZY_HEAP: return "lazy_heap";
    case TopkMode::PAGE_HEAP: return "page_heap";
    case TopkMode::BOUND_HEAP: return "bound_heap";
  }
  return "unknown";
}

Session &Session::default_session()
{
  static Session session;
  return session;
}

Session::Session(const Session &other) : topk_mode_(other.topk_mode_)
{
  // Register new sessions under the same catalog lock used to drop objects.
  if (other.db_ != nullptr) {
    GCTX.handler_->open_db(other.db_->name(), db_);
  }
}

Session::~Session()
{
  clear_current_db();
}

void Session::clear_current_db()
{
  destroy_trx();
  db_.reset();
}

const char *Session::get_current_db_name() const
{
  if (db_ != nullptr)
    return db_->name();
  else
    return "";
}

Db *Session::get_current_db() const { return db_.get(); }

RC Session::set_current_db(const string &dbname)
{
  // 事务与当前库的事务管理器绑定，切库前必须结束显式事务。
  if (is_trx_multi_operation_mode()) {
    return dbname == get_current_db_name() ? RC::SUCCESS : RC::UNSUPPORTED;
  }

  DefaultHandler &handler = *GCTX.handler_;
  shared_ptr<Db> db;
  RC rc = handler.open_db(dbname, db);
  if (OB_FAIL(rc)) {
    return rc;
  }

  destroy_trx();
  db_ = std::move(db);
  LOG_TRACE("change db to %s", dbname.c_str());
  return RC::SUCCESS;
}

void Session::set_trx_multi_operation_mode(bool multi_operation_mode)
{
  trx_multi_operation_mode_ = multi_operation_mode;
}

bool Session::is_trx_multi_operation_mode() const { return trx_multi_operation_mode_; }

Trx *Session::current_trx()
{
  /*
  当前把事务与数据库绑定到了一起。这样虽然不合理，但是处理起来也简单。
  我们在测试过程中，也不需要多个数据库之间做关联。
  */
  if (trx_ == nullptr) {
    trx_ = db_->trx_kit().create_trx(db_->log_handler());
  }
  return trx_;
}

void Session::destroy_trx()
  {
    if (trx_ != nullptr) {
      db_->trx_kit().destroy_trx(trx_);
      trx_ = nullptr;
    }
  }

thread_local Session *thread_session = nullptr;

void Session::set_current_session(Session *session) { thread_session = session; }

Session *Session::current_session() { return thread_session; }

void Session::set_current_request(SessionEvent *request) { current_request_ = request; }

SessionEvent *Session::current_request() const { return current_request_; }
