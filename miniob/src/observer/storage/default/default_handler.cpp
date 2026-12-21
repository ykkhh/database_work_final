/* Copyright (c) 2021 Xie Meiyi(xiemeiyi@hust.edu.cn) and OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Meiyi & Longda on 2021/4/13.
//

#include "storage/default/default_handler.h"

#include <algorithm>
#include <cstdlib>
#include <string_view>

#include "common/lang/string.h"
#include "common/log/log.h"
#include "common/os/path.h"
#include "session/session.h"
#include "storage/common/condition_filter.h"
#include "storage/index/bplus_tree.h"
#include "storage/record/record_manager.h"
#include "storage/table/table.h"
#include "storage/trx/trx.h"

using namespace std;

namespace {
bool valid_database_name(string_view name)
{
  constexpr string_view initial = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_";
  constexpr string_view allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_0123456789";
  return !name.empty() && initial.find(name.front()) != string_view::npos &&
      name.find_first_not_of(allowed) == string_view::npos;
}
}  // namespace

DefaultHandler::DefaultHandler() {}

DefaultHandler::~DefaultHandler() noexcept { destroy(); }

RC DefaultHandler::init(const char *base_dir, const char *trx_kit_name, const char *log_handler_name, const char *storage_engine)
{
  // 检查目录是否存在，或者创建
  filesystem::path db_dir(base_dir);
  db_dir /= "db";
  error_code ec;
  if (!filesystem::is_directory(db_dir) && !filesystem::create_directories(db_dir, ec)) {
    LOG_ERROR("Cannot access base dir: %s. msg=%d:%s", db_dir.c_str(), errno, strerror(errno));
    return RC::INTERNAL;
  }

  base_dir_ = base_dir;
  db_dir_   = db_dir;
  trx_kit_name_ = trx_kit_name;
  log_handler_name_ = log_handler_name;
  storage_engine_ = storage_engine;

  const char *sys_db = "sys";

  RC ret = create_db(sys_db);
  if (ret != RC::SUCCESS && ret != RC::SCHEMA_DB_EXIST) {
    LOG_ERROR("Failed to create system db");
    return ret;
  }

  ret = Session::default_session().set_current_db(sys_db);
  if (ret != RC::SUCCESS) {
    LOG_ERROR("Failed to open system db. rc=%s", strrc(ret));
    return ret;
  }

  LOG_INFO("Default handler init with %s success", base_dir);
  return RC::SUCCESS;
}

void DefaultHandler::destroy()
{
  sync();

  Session::default_session().clear_current_db();
  lock_guard<mutex> lock(databases_mutex_);
  opened_dbs_.clear();
}

RC DefaultHandler::create_db(const char *dbname)
{
  if (dbname == nullptr || !valid_database_name(dbname)) {
    return RC::INVALID_ARGUMENT;
  }

  lock_guard<mutex> lock(databases_mutex_);
  const filesystem::path dbpath = db_dir_ / dbname;
  error_code ec;
  if (filesystem::create_directory(dbpath, ec)) {
    return RC::SUCCESS;
  }
  if (!ec && filesystem::is_directory(filesystem::symlink_status(dbpath, ec))) {
    return RC::SCHEMA_DB_EXIST;
  }
  return RC::IOERR_WRITE;
}

RC DefaultHandler::drop_db(const char *dbname)
{
  if (dbname == nullptr || !valid_database_name(dbname)) {
    return RC::INVALID_ARGUMENT;
  }
  if (string_view(dbname) == "sys") {
    return RC::UNSUPPORTED;
  }

  lock_guard<mutex> lock(databases_mutex_);
  const filesystem::path dbpath = db_dir_ / dbname;
  error_code ec;
  const auto status = filesystem::symlink_status(dbpath, ec);
  if (ec && ec != errc::no_such_file_or_directory) {
    return RC::IOERR_ACCESS;
  }
  if (!filesystem::is_directory(status)) {
    return RC::SCHEMA_DB_NOT_EXIST;
  }

  auto opened = opened_dbs_.find(dbname);
  if (opened != opened_dbs_.end()) {
    // The catalog owns one reference. Sessions hold additional references.
    if (opened->second.use_count() != 1) {
      return RC::LOCKED_CONCURRENCY_CONFLICT;
    }
    RC rc = opened->second->sync();
    if (OB_FAIL(rc)) {
      return rc;
    }
    opened_dbs_.erase(opened);
  }

  // Move the directory out of the visible catalog before removing its contents.
  string staging = (db_dir_ / ".drop-db-XXXXXX").string();
  if (mkdtemp(staging.data()) == nullptr) {
    return RC::IOERR_ACCESS;
  }
  filesystem::rename(dbpath, filesystem::path(staging) / "database", ec);
  if (ec) {
    LOG_WARN("Failed to stage database %s for removal: %s", dbname, ec.message().c_str());
    filesystem::remove(staging, ec);
    return RC::IOERR_ACCESS;
  }
  filesystem::remove_all(staging, ec);
  if (ec) {
    LOG_WARN("Database %s was dropped, but cleanup failed in %s: %s", dbname, staging.c_str(), ec.message().c_str());
  }
  return RC::SUCCESS;
}

RC DefaultHandler::open_db(const string &dbname, shared_ptr<Db> &db)
{
  db = nullptr;
  if (!valid_database_name(dbname)) {
    return RC::INVALID_ARGUMENT;
  }

  // 同一个库只加载一次，所有会话共享同一个 Db 实例。
  lock_guard<mutex> lock(databases_mutex_);
  auto opened = opened_dbs_.find(dbname);
  if (opened != opened_dbs_.end()) {
    db = opened->second;
    return RC::SUCCESS;
  }

  const filesystem::path dbpath = db_dir_ / dbname;
  error_code ec;
  const auto status = filesystem::symlink_status(dbpath, ec);
  if (ec && ec != errc::no_such_file_or_directory) {
    return RC::IOERR_ACCESS;
  }
  if (!filesystem::is_directory(status)) {
    return RC::SCHEMA_DB_NOT_EXIST;
  }

  auto database = make_shared<Db>();
  RC rc = database->init(dbname.c_str(), dbpath.c_str(), trx_kit_name_.c_str(),
      log_handler_name_.c_str(), storage_engine_.c_str());
  if (OB_FAIL(rc)) {
    LOG_ERROR("Failed to open db: %s. error=%s", dbname.c_str(), strrc(rc));
    return rc;
  }

  opened_dbs_.emplace(dbname, database);
  db = std::move(database);
  return RC::SUCCESS;
}

RC DefaultHandler::all_databases(vector<string> &names) const
{
  // 以磁盘目录为准，重启后尚未打开的库也能查询到。
  lock_guard<mutex> lock(databases_mutex_);
  vector<string> databases;
  error_code ec;
  filesystem::directory_iterator entry(db_dir_, ec);
  const filesystem::directory_iterator end;
  for (; !ec && entry != end; entry.increment(ec)) {
    const string name = entry->path().filename().string();
    if (valid_database_name(name) && filesystem::is_directory(entry->symlink_status(ec))) {
      databases.push_back(name);
    }
  }
  if (ec) {
    return RC::IOERR_READ;
  }

  sort(databases.begin(), databases.end());
  names = std::move(databases);
  return RC::SUCCESS;
}

RC DefaultHandler::close_db(const char *dbname) { return RC::UNIMPLEMENTED; }

// TODO: remove DefaultHandler
RC DefaultHandler::create_table(const char *dbname, const char *relation_name, span<const AttrInfoSqlNode> attributes)
{
  auto db = find_db(dbname);
  if (db == nullptr) {
    return RC::SCHEMA_DB_NOT_OPENED;
  }
  return db->create_table(relation_name, attributes, {});
}

RC DefaultHandler::drop_table(const char *dbname, const char *relation_name)
{
  return drop_tables(dbname, relation_name);
}

RC DefaultHandler::clear_db(const char *dbname)
{
  if (dbname == nullptr || !valid_database_name(dbname)) {
    return RC::INVALID_ARGUMENT;
  }
  // CLEAR removes every table, so the same protection as DROP DATABASE applies.
  if (string_view(dbname) == "sys") {
    return RC::UNSUPPORTED;
  }
  return drop_tables(dbname, nullptr);
}

RC DefaultHandler::drop_tables(const char *dbname, const char *relation_name)
{
  lock_guard<mutex> lock(databases_mutex_);
  auto opened = opened_dbs_.find(dbname);
  if (opened == opened_dbs_.end()) {
    return RC::SCHEMA_DB_NOT_OPENED;
  }

  // The catalog and calling session own references; the default session also holds sys.
  const long allowed_references = string_view(dbname) == "sys" ? 3 : 2;
  if (opened->second.use_count() > allowed_references) {
    return RC::LOCKED_CONCURRENCY_CONFLICT;
  }
  return relation_name ? opened->second->drop_table(relation_name) : opened->second->drop_all_tables();
}

shared_ptr<Db> DefaultHandler::find_db(const char *dbname) const
{
  lock_guard<mutex> lock(databases_mutex_);
  auto iter = opened_dbs_.find(dbname);
  if (iter == opened_dbs_.end()) {
    return nullptr;
  }
  return iter->second;
}

Table *DefaultHandler::find_table(const char *dbname, const char *table_name) const
{
  if (dbname == nullptr || table_name == nullptr) {
    LOG_WARN("Invalid argument. dbname=%p, table_name=%p", dbname, table_name);
    return nullptr;
  }
  auto db = find_db(dbname);
  if (nullptr == db) {
    return nullptr;
  }

  return db->find_table(table_name);
}

RC DefaultHandler::sync()
{
  lock_guard<mutex> lock(databases_mutex_);
  RC rc = RC::SUCCESS;
  for (const auto &db_pair : opened_dbs_) {
    Db *db = db_pair.second.get();
    rc     = db->sync();
    if (rc != RC::SUCCESS) {
      LOG_ERROR("Failed to sync db. name=%s, rc=%d:%s", db->name(), rc, strrc(rc));
      return rc;
    }
  }
  return rc;
}
