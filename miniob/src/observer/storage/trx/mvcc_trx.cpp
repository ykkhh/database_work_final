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
// Created by Wangyunlai on 2023/04/24.
//

#include "storage/trx/mvcc_trx.h"
#include "storage/db/db.h"
#include "storage/field/field.h"
#include "storage/record/record_scanner.h"
#include "storage/trx/mvcc_trx_log.h"
#include "common/lang/algorithm.h"

MvccTrxKit::~MvccTrxKit()
{
  vector<Trx *> tmp_trxes;
  tmp_trxes.swap(trxes_);

  for (Trx *trx : tmp_trxes) {
    delete trx;
  }
}

RC MvccTrxKit::init()
{
  // 事务使用一些特殊的字段，放到每行记录中，表示行记录的可见性。
  fields_ = vector<FieldMeta>{
      // field_id in trx fields is invisible.
      FieldMeta("__trx_xid_begin", AttrType::INTS, 0 /*attr_offset*/, 4 /*attr_len*/, false /*visible*/, -1/*field_id*/),
      FieldMeta("__trx_xid_end", AttrType::INTS, 0 /*attr_offset*/, 4 /*attr_len*/, false /*visible*/, -2/*field_id*/)};

  LOG_INFO("init mvcc trx kit done.");
  return RC::SUCCESS;
}

const vector<FieldMeta> *MvccTrxKit::trx_fields() const { return &fields_; }

int32_t MvccTrxKit::next_trx_id() { return ++current_trx_id_; }

int32_t MvccTrxKit::max_trx_id() const { return numeric_limits<int32_t>::max(); }

Trx *MvccTrxKit::create_trx(LogHandler &log_handler)
{
  lock_guard<common::Mutex> lifecycle_guard(lifecycle_mutex_);
  Trx *trx = new MvccTrx(*this, log_handler);
  if (trx != nullptr) {
    lock_.lock();
    trxes_.push_back(trx);
    lock_.unlock();
  }
  return trx;
}

Trx *MvccTrxKit::create_trx(LogHandler &log_handler, int32_t trx_id)
{
  lock_guard<common::Mutex> lifecycle_guard(lifecycle_mutex_);
  Trx *trx = new MvccTrx(*this, log_handler, trx_id);
  if (trx != nullptr) {
    lock_.lock();
    trxes_.push_back(trx);
    if (current_trx_id_ < trx_id) {
      current_trx_id_ = trx_id;
    }
    lock_.unlock();
  }
  return trx;
}

void MvccTrxKit::destroy_trx(Trx *trx)
{
  lock_guard<common::Mutex> lifecycle_guard(lifecycle_mutex_);
  lock_.lock();
  for (auto iter = trxes_.begin(), itend = trxes_.end(); iter != itend; ++iter) {
    if (*iter == trx) {
      trxes_.erase(iter);
      break;
    }
  }
  lock_.unlock();

  delete trx;
}

void MvccTrxKit::all_trxes(vector<Trx *> &trxes)
{
  lock_.lock();
  trxes = trxes_;
  lock_.unlock();
}

LogReplayer *MvccTrxKit::create_log_replayer(Db &db, LogHandler &log_handler)
{
  return new MvccTrxLogReplayer(db, *this, log_handler);
}

RC MvccTrxKit::vacuum(Db &db, VacuumStats &stats)
{
  lock_guard<common::Mutex> lifecycle_guard(lifecycle_mutex_);

  vector<Trx *> active;
  all_trxes(active);
  int32_t safe_snapshot = current_trx_id_.load();
  stats                 = VacuumStats{};
  stats.oldest_active_snapshot = safe_snapshot;
  for (Trx *trx : active) {
    auto *mvcc_trx = dynamic_cast<MvccTrx *>(trx);
    if (mvcc_trx != nullptr && mvcc_trx->started_ && !mvcc_trx->recovering_) {
      safe_snapshot = std::min(safe_snapshot, mvcc_trx->snapshot_id_);
    }
  }
  stats.oldest_active_snapshot = safe_snapshot;

  vector<string> table_names;
  db.all_tables(table_names);
  for (const string &name : table_names) {
    Table *table = db.find_table(name.c_str());
    if (table == nullptr || table->is_view()) {
      continue;
    }

    span<const FieldMeta> trx_fields = table->table_meta().trx_fields();
    if (trx_fields.size() < 2) {
      continue;
    }

    RecordScanner *raw_scanner = nullptr;
    RC rc = table->get_record_scanner(raw_scanner, nullptr, ReadWriteMode::READ_ONLY);
    if (OB_FAIL(rc)) {
      return rc;
    }
    unique_ptr<RecordScanner> scanner(raw_scanner);

    vector<Record> garbage;
    Record record;
    while (OB_SUCC(rc = scanner->next(record))) {
      Field end_field;
      end_field.set_table(table);
      end_field.set_field(&trx_fields[1]);
      const int32_t end_xid = end_field.get_int(record);
      if (end_xid > 0 && end_xid <= safe_snapshot) {
        Record copy;
        rc = copy.copy_data(record.data(), record.len());
        if (OB_FAIL(rc)) {
          scanner->close_scan();
          return rc;
        }
        copy.set_rid(record.rid());
        garbage.emplace_back(std::move(copy));
      } else {
        ++stats.retained_versions;
      }
    }
    const RC close_rc = scanner->close_scan();
    if (rc != RC::RECORD_EOF) {
      return OB_FAIL(rc) ? rc : close_rc;
    }
    if (OB_FAIL(close_rc)) {
      return close_rc;
    }

    for (const Record &old_version : garbage) {
      rc = table->delete_record(old_version);
      if (OB_FAIL(rc)) {
        return rc;
      }
      ++stats.removed_versions;
    }
  }
  return RC::SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////

MvccTrx::MvccTrx(MvccTrxKit &kit, LogHandler &log_handler) : Trx(TrxKit::Type::MVCC), trx_kit_(kit), log_handler_(log_handler)
{}

MvccTrx::MvccTrx(MvccTrxKit &kit, LogHandler &log_handler, int32_t trx_id) 
  : Trx(TrxKit::Type::MVCC), trx_kit_(kit), log_handler_(log_handler), trx_id_(trx_id)
{
  started_    = true;
  recovering_ = true;
}

MvccTrx::~MvccTrx() {}

RC MvccTrx::insert_record(Table *table, Record &record)
{
  if (table->table_meta().trx_fields().size() < 2) {
    // 兼容切换事务模型前已经存在的旧表。旧表没有行版本字段，保持原有
    // 物理语义；重新建表后即可获得完整的 MVCC、快照与 VACUUM 能力。
    return table->insert_record(record, this);
  }
  Field begin_field;
  Field end_field;
  trx_fields(table, begin_field, end_field);

  begin_field.set_int(record, -trx_id_);
  end_field.set_int(record, trx_kit_.max_trx_id());

  RC rc = table->insert_record(record, this);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to insert record into table. rc=%s", strrc(rc));
    return rc;
  }

  rc = log_handler_.insert_record(trx_id_, table, record.rid());
  ASSERT(rc == RC::SUCCESS, "failed to append insert record log. trx id=%d, table id=%d, rid=%s, record len=%d, rc=%s",
         trx_id_, table->table_id(), record.rid().to_string().c_str(), record.len(), strrc(rc));

  operations_.push_back(Operation(Operation::Type::INSERT, table, record.rid()));
  return rc;
}

RC MvccTrx::delete_record(Table *table, Record &record)
{
  if (table->table_meta().trx_fields().size() < 2) {
    return table->delete_record(record);
  }
  Field begin_field;
  Field end_field;
  trx_fields(table, begin_field, end_field);

  std::lock_guard lock(table->db()->constraint_mutex);
  RC delete_result = table->check_references(record, nullptr, this);
  if (OB_FAIL(delete_result)) return delete_result;

  RC rc = table->visit_record(record.rid(), [this, table, &delete_result, &end_field](Record &inplace_record) -> bool {
    RC rc = this->visit_record(table, inplace_record, ReadWriteMode::READ_WRITE);
    if (OB_FAIL(rc)) {
      delete_result = rc;
      return false;
    }

    end_field.set_int(inplace_record, -trx_id_);
    return true;
  });

  if (OB_FAIL(rc)) {
    LOG_WARN("failed to visit record. rc=%s", strrc(rc));
    return rc;
  }

  if (OB_FAIL(delete_result)) {
    LOG_TRACE("record is not visible. rid=%s, rc=%s", record.rid().to_string().c_str(), strrc(delete_result));
    return delete_result;
  }

  rc = log_handler_.delete_record(trx_id_, table, record.rid());
  ASSERT(rc == RC::SUCCESS, "failed to append delete record log. trx id=%d, table id=%d, rid=%s, record len=%d, rc=%s",
      trx_id_, table->table_id(), record.rid().to_string().c_str(), record.len(), strrc(rc));

  operations_.push_back(Operation(Operation::Type::DELETE, table, record.rid()));

  return RC::SUCCESS;
}

RC MvccTrx::update_record(Table *table, Record &old_record, Record &new_record)
{
  if (table->table_meta().trx_fields().size() < 2) {
    return table->update_record_with_trx(old_record, new_record, this);
  }
  RC rc = start_if_need();
  if (OB_FAIL(rc)) {
    return rc;
  }

  Field begin_field;
  Field end_field;
  trx_fields(table, begin_field, end_field);

  // Keep the reference check, old-version marker and replacement insertion
  // together. Table::insert_record takes the same recursive constraint lock.
  std::lock_guard lock(table->db()->constraint_mutex);
  rc = table->check_references(old_record, &new_record, this);
  if (OB_FAIL(rc)) return rc;

  // 先在原位置确认快照可见性并打上本事务的删除标记。其它写者随后会
  // 遇到 first-writer-wins 冲突，旧快照则继续看到提交前的旧版本。
  RC visit_rc = RC::SUCCESS;
  rc = table->visit_record(old_record.rid(), [this, table, &visit_rc, &end_field](Record &inplace_record) -> bool {
    visit_rc = this->visit_record(table, inplace_record, ReadWriteMode::READ_WRITE);
    if (OB_FAIL(visit_rc)) {
      return false;
    }
    end_field.set_int(inplace_record, -trx_id_);
    return true;
  });
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (OB_FAIL(visit_rc)) {
    return visit_rc;
  }

  auto restore_old_version = [&]() {
    const RC restored = table->visit_record(old_record.rid(), [this, &end_field](Record &inplace_record) -> bool {
      if (end_field.get_int(inplace_record) != -trx_id_) {
        return false;
      }
      end_field.set_int(inplace_record, trx_kit_.max_trx_id());
      return true;
    });
    return restored;
  };

  begin_field.set_int(new_record, -trx_id_);
  end_field.set_int(new_record, trx_kit_.max_trx_id());
  rc = table->insert_record(new_record, this);
  if (OB_FAIL(rc)) {
    const RC undo_rc = restore_old_version();
    if (OB_FAIL(undo_rc)) {
      LOG_ERROR("failed to restore old version after MVCC update insert failed. rc=%s", strrc(undo_rc));
    }
    return rc;
  }

  const RID new_rid = new_record.rid();
  const RID old_rid = old_record.rid();
  rc                = log_handler_.update_record(trx_id_, table, old_rid, new_rid);
  if (OB_FAIL(rc)) {
    table->delete_record(new_record);
    const RC undo_rc = restore_old_version();
    if (OB_FAIL(undo_rc)) {
      LOG_ERROR("failed to restore old version after MVCC update log failed. rc=%s", strrc(undo_rc));
    }
    return rc;
  }

  operations_.push_back(Operation(Operation::Type::UPDATE, table, old_rid, new_rid));
  return RC::SUCCESS;
}

RC MvccTrx::visit_record(Table *table, Record &record, ReadWriteMode mode)
{
  if (table->table_meta().trx_fields().size() < 2) {
    return RC::SUCCESS;
  }
  Field begin_field;
  Field end_field;
  trx_fields(table, begin_field, end_field);

  int32_t begin_xid = begin_field.get_int(record);
  int32_t end_xid   = end_field.get_int(record);

  RC rc = RC::SUCCESS;

  if (begin_xid < 0) {
    // 负数 begin_xid 只对创建该版本的活跃事务可见。
    if (-begin_xid != trx_id_) {
      return RC::RECORD_INVISIBLE;
    }
    if (end_xid < 0) {
      return -end_xid == trx_id_ ? RC::RECORD_INVISIBLE : RC::LOCKED_CONCURRENCY_CONFLICT;
    }
    return RC::SUCCESS;
  }

  if (begin_xid <= 0 || begin_xid > snapshot_id_) {
    return RC::RECORD_INVISIBLE;
  }

  if (end_xid < 0) {
    if (-end_xid == trx_id_) {
      return RC::RECORD_INVISIBLE;
    }
    // 别人的未提交删除不遮挡旧版本，但写者必须等它结束并重试。
    return mode == ReadWriteMode::READ_ONLY ? RC::SUCCESS : RC::LOCKED_CONCURRENCY_CONFLICT;
  }

  if (end_xid == trx_kit_.max_trx_id() || end_xid > snapshot_id_) {
    // 快照建立后发生的已提交删除仍须保留给旧快照，但不能被它覆盖写。
    if (end_xid != trx_kit_.max_trx_id() && mode == ReadWriteMode::READ_WRITE) {
      return RC::LOCKED_CONCURRENCY_CONFLICT;
    }
    return RC::SUCCESS;
  }

  rc = RC::RECORD_INVISIBLE;
  return rc;
}

/**
 * @brief 获取指定表上的事务使用的字段
 *
 * @param table 指定的表
 * @param begin_xid_field 返回处理begin_xid的字段
 * @param end_xid_field   返回处理end_xid的字段
 */
void MvccTrx::trx_fields(Table *table, Field &begin_xid_field, Field &end_xid_field) const
{
  const TableMeta      &table_meta = table->table_meta();
  span<const FieldMeta> trx_fields = table_meta.trx_fields();
  ASSERT(trx_fields.size() >= 2, "invalid trx fields number. %d", trx_fields.size());

  begin_xid_field.set_table(table);
  begin_xid_field.set_field(&trx_fields[0]);
  end_xid_field.set_table(table);
  end_xid_field.set_field(&trx_fields[1]);
}

RC MvccTrx::start_if_need()
{
  lock_guard<common::Mutex> lifecycle_guard(trx_kit_.lifecycle_mutex_);
  if (!started_) {
    ASSERT(operations_.empty(), "try to start a new trx while operations is not empty");
    trx_id_     = trx_kit_.next_trx_id();
    snapshot_id_ = trx_kit_.current_trx_id_.load();
    LOG_DEBUG("current thread change to new trx with %d", trx_id_);
    started_ = true;
  }
  return RC::SUCCESS;
}

RC MvccTrx::commit()
{
  lock_guard<common::Mutex> lifecycle_guard(trx_kit_.lifecycle_mutex_);
  int32_t commit_id = trx_kit_.next_trx_id();
  return commit_with_trx_id(commit_id);
}

RC MvccTrx::commit_with_trx_id(int32_t commit_xid)
{
  // TODO 原子性提交BUG：这里存在一个很大的问题，不能让其他事务一次性看到当前事务更新到的数据或同时看不到
  RC rc    = RC::SUCCESS;
  started_ = false;

  for (const Operation &operation : operations_) {
    switch (operation.type()) {
      case Operation::Type::INSERT: {
        RID    rid(operation.page_num(), operation.slot_num());
        Table *table = operation.table();
        Field  begin_xid_field, end_xid_field;
        trx_fields(table, begin_xid_field, end_xid_field);

        auto record_updater = [this, &begin_xid_field, commit_xid](Record &record) -> bool {
          LOG_DEBUG("before commit insert record. trx id=%d, begin xid=%d, commit xid=%d, lbt=%s",
                    trx_id_, begin_xid_field.get_int(record), commit_xid, lbt());
          ASSERT(begin_xid_field.get_int(record) == -this->trx_id_ && (!recovering_), 
                 "got an invalid record while committing. begin xid=%d, this trx id=%d", 
                 begin_xid_field.get_int(record), trx_id_);

          begin_xid_field.set_int(record, commit_xid);
          return true;
        };

        rc = operation.table()->visit_record(rid, record_updater);
        ASSERT(rc == RC::SUCCESS, "failed to get record while committing. rid=%s, rc=%s",
               rid.to_string().c_str(), strrc(rc));
      } break;

      case Operation::Type::DELETE: {
        Table *table = operation.table();
        RID    rid(operation.page_num(), operation.slot_num());

        Field begin_xid_field, end_xid_field;
        trx_fields(table, begin_xid_field, end_xid_field);

        auto record_updater = [this, &end_xid_field, commit_xid](Record &record) -> bool {
          (void)this;
          ASSERT(end_xid_field.get_int(record) == -trx_id_, 
                 "got an invalid record while committing. end xid=%d, this trx id=%d", 
                 end_xid_field.get_int(record), trx_id_);

          end_xid_field.set_int(record, commit_xid);
          return true;
        };

        rc = operation.table()->visit_record(rid, record_updater);
        ASSERT(rc == RC::SUCCESS, "failed to get record while committing. rid=%s, rc=%s",
               rid.to_string().c_str(), strrc(rc));
      } break;

      case Operation::Type::UPDATE: {
        Table *table   = operation.table();
        RID    old_rid(operation.page_num(), operation.slot_num());
        RID    new_rid(operation.second_page_num(), operation.second_slot_num());
        Field  begin_xid_field, end_xid_field;
        trx_fields(table, begin_xid_field, end_xid_field);

        rc = table->visit_record(new_rid, [this, &begin_xid_field, commit_xid](Record &record) -> bool {
          ASSERT(begin_xid_field.get_int(record) == -this->trx_id_ && !recovering_,
                 "invalid new version while committing. begin xid=%d, trx id=%d",
                 begin_xid_field.get_int(record), this->trx_id_);
          begin_xid_field.set_int(record, commit_xid);
          return true;
        });
        ASSERT(rc == RC::SUCCESS, "failed to visit new version while committing. rid=%s, rc=%s",
               new_rid.to_string().c_str(), strrc(rc));

        rc = table->visit_record(old_rid, [this, &end_xid_field, commit_xid](Record &record) -> bool {
          ASSERT(end_xid_field.get_int(record) == -this->trx_id_,
                 "invalid old version while committing. end xid=%d, trx id=%d",
                 end_xid_field.get_int(record), this->trx_id_);
          end_xid_field.set_int(record, commit_xid);
          return true;
        });
        ASSERT(rc == RC::SUCCESS, "failed to visit old version while committing. rid=%s, rc=%s",
               old_rid.to_string().c_str(), strrc(rc));
      } break;

      default: {
        ASSERT(false, "unsupported operation. type=%d", static_cast<int>(operation.type()));
      }
    }
  }

  if (!recovering_) {
    rc = log_handler_.commit(trx_id_, commit_xid);
  }

  operations_.clear();

  LOG_TRACE("append trx commit log. trx id=%d, commit_xid=%d, rc=%s", trx_id_, commit_xid, strrc(rc));
  return rc;
}

RC MvccTrx::rollback()
{
  lock_guard<common::Mutex> lifecycle_guard(trx_kit_.lifecycle_mutex_);
  RC rc    = RC::SUCCESS;
  started_ = false;

  for (auto iter = operations_.rbegin(), itend = operations_.rend(); iter != itend; ++iter) {
    const Operation &operation = *iter;
    switch (operation.type()) {
      case Operation::Type::INSERT: {
        RID    rid(operation.page_num(), operation.slot_num());
        Table *table = operation.table();
        // 这里也可以不删除，仅仅给数据加个标识位，等垃圾回收器来收割也行
        Record record;
        record.set_rid(rid);
        // Index removal needs the inserted values as well as the RID.
        rc = table->get_record(rid, record);
        if (recovering_ && rc == RC::RECORD_NOT_EXIST) continue;
        if (OB_FAIL(rc)) return rc;
        if (recovering_) {
          Field begin_xid_field, end_xid_field;
          trx_fields(table, begin_xid_field, end_xid_field);
          if (begin_xid_field.get_int(record) != -trx_id_) continue;
        }
        rc = table->delete_record(record);
        ASSERT(rc == RC::SUCCESS, "failed to delete record while rollback. rid=%s, rc=%s",
               rid.to_string().c_str(), strrc(rc));
      } break;

      case Operation::Type::DELETE: {
        Table *table = operation.table();
        RID    rid(operation.page_num(), operation.slot_num());

        ASSERT(rc == RC::SUCCESS, "failed to get record while rollback. rid=%s, rc=%s",
              rid.to_string().c_str(), strrc(rc));
        Field begin_xid_field, end_xid_field;
        trx_fields(table, begin_xid_field, end_xid_field);

        auto record_updater = [this, &end_xid_field](Record &record) -> bool {
          if (recovering_ && end_xid_field.get_int(record) != -trx_id_) {
            return false;
          }

          ASSERT(end_xid_field.get_int(record) == -trx_id_, 
                "got an invalid record while rollback. end xid=%d, this trx id=%d", 
                end_xid_field.get_int(record), trx_id_);

          end_xid_field.set_int(record, trx_kit_.max_trx_id());
          return true;
        };

        rc = table->visit_record(rid, record_updater);
        ASSERT(rc == RC::SUCCESS, "failed to get record while committing. rid=%s, rc=%s",
               rid.to_string().c_str(), strrc(rc));
      } break;

      case Operation::Type::UPDATE: {
        Table *table   = operation.table();
        RID    old_rid(operation.page_num(), operation.slot_num());
        RID    new_rid(operation.second_page_num(), operation.second_slot_num());
        Field  begin_xid_field, end_xid_field;
        trx_fields(table, begin_xid_field, end_xid_field);

        Record new_record;
        new_record.set_rid(new_rid);
        rc = table->get_record(new_rid, new_record);
        if (OB_SUCC(rc)) {
          if (!recovering_ || begin_xid_field.get_int(new_record) == -trx_id_) {
            rc = table->delete_record(new_record);
          }
        } else if (rc == RC::RECORD_NOT_EXIST) {
          rc = RC::SUCCESS;
        } else {
          return rc;
        }

        auto restore_old = [this, &end_xid_field](Record &record) -> bool {
          if (recovering_ && end_xid_field.get_int(record) != -trx_id_) {
            return false;
          }
          ASSERT(end_xid_field.get_int(record) == -trx_id_,
                 "invalid old version while rolling back. end xid=%d, trx id=%d",
                 end_xid_field.get_int(record), trx_id_);
          end_xid_field.set_int(record, trx_kit_.max_trx_id());
          return true;
        };
        rc = table->visit_record(old_rid, restore_old);
        if (rc == RC::RECORD_NOT_EXIST && recovering_) {
          rc = RC::SUCCESS;
        }
        if (OB_FAIL(rc)) {
          return rc;
        }
      } break;

      default: {
        ASSERT(false, "unsupported operation. type=%d", static_cast<int>(operation.type()));
      }
    }
  }

  operations_.clear();

  if (!recovering_) {
    rc = log_handler_.rollback(trx_id_);
  }
  LOG_TRACE("append trx rollback log. trx id=%d, rc=%s", trx_id_, strrc(rc));
  return rc;
}

RC find_table(Db *db, const LogEntry &log_entry, Table *&table)
{
  auto *trx_log_header = reinterpret_cast<const MvccTrxLogHeader *>(log_entry.data());
  switch (MvccTrxLogOperation(trx_log_header->operation_type).type()) {
    case MvccTrxLogOperation::Type::INSERT_RECORD:
    case MvccTrxLogOperation::Type::DELETE_RECORD: {
      auto *trx_log_record = reinterpret_cast<const MvccTrxRecordLogEntry *>(log_entry.data());
      table                = db->find_table(trx_log_record->table_id);
      if (nullptr == table) {
        LOG_WARN("no such table to redo. log record=%s", trx_log_record->to_string().c_str());
        return RC::SCHEMA_TABLE_NOT_EXIST;
      }
    } break;
    case MvccTrxLogOperation::Type::UPDATE_RECORD: {
      auto *update_log = reinterpret_cast<const MvccTrxUpdateLogEntry *>(log_entry.data());
      table            = db->find_table(update_log->table_id);
      if (table == nullptr) {
        LOG_WARN("no such table to redo. log record=%s", update_log->to_string().c_str());
        return RC::SCHEMA_TABLE_NOT_EXIST;
      }
    } break;
    default: {
      // do nothing
    } break;
  }
  return RC::SUCCESS;
}

RC MvccTrx::redo(Db *db, const LogEntry &log_entry)
{
  auto *trx_log_header = reinterpret_cast<const MvccTrxLogHeader *>(log_entry.data());
  Table *table = nullptr;
  RC     rc    = find_table(db, log_entry, table);
  if (OB_FAIL(rc)) {
    return rc;
  }

  switch (MvccTrxLogOperation(trx_log_header->operation_type).type()) {
    case MvccTrxLogOperation::Type::INSERT_RECORD: {
      auto *trx_log_record = reinterpret_cast<const MvccTrxRecordLogEntry *>(log_entry.data());
      operations_.push_back(Operation(Operation::Type::INSERT, table, trx_log_record->rid));
    } break;

    case MvccTrxLogOperation::Type::DELETE_RECORD: {
      auto *trx_log_record = reinterpret_cast<const MvccTrxRecordLogEntry *>(log_entry.data());
      operations_.push_back(Operation(Operation::Type::DELETE, table, trx_log_record->rid));
    } break;

    case MvccTrxLogOperation::Type::UPDATE_RECORD: {
      auto *update_log = reinterpret_cast<const MvccTrxUpdateLogEntry *>(log_entry.data());
      operations_.push_back(Operation(Operation::Type::UPDATE, table, update_log->old_rid, update_log->new_rid));
    } break;

    case MvccTrxLogOperation::Type::COMMIT: {
      // auto *trx_log_record = reinterpret_cast<const MvccTrxCommitLogEntry *>(log_entry.data());
      // commit_with_trx_id(trx_log_record->commit_trx_id);
      // 遇到了提交日志，说明前面的记录都已经提交成功了
    } break;

    case MvccTrxLogOperation::Type::ROLLBACK: {
      // do nothing
      // 遇到了回滚日志，前面的回滚操作也都执行完成了
    } break;

    default: {
      ASSERT(false, "unsupported redo log. log_record=%s", log_entry.to_string().c_str());
      return RC::INTERNAL;
    } break;
  }

  return RC::SUCCESS;
}
