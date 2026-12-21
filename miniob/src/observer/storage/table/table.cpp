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
// Created by Meiyi & Wangyunlai on 2021/5/13.
//

#include <limits.h>
#include <regex>
#include <string.h>

#include "common/defs.h"
#include "common/lang/string.h"
#include "common/lang/span.h"
#include "common/lang/algorithm.h"
#include "common/log/log.h"
#include "common/global_context.h"
#include "storage/db/db.h"
#include "storage/buffer/disk_buffer_pool.h"
#include "storage/common/condition_filter.h"
#include "storage/common/meta_util.h"
#include "storage/index/bplus_tree_index.h"
#include "storage/index/index.h"
#include "storage/record/record_manager.h"
#include "storage/record/lob_handler.h"
#include "storage/table/table.h"
#include "storage/trx/trx.h"
#include "storage/field/field.h"
#include <limits>
#include "storage/record/heap_record_scanner.h"
#include "storage/record/lsm_record_scanner.h"
#include "storage/table/heap_table_engine.h"
#include "storage/table/lsm_table_engine.h"

PageBoundsCache *Table::page_bounds() const
{
  auto *heap = dynamic_cast<HeapTableEngine *>(engine_.get());
  return heap ? &heap->page_bounds_ : nullptr;
}

Table::~Table()
{
  if (lob_handler_ != nullptr) {
    delete lob_handler_;
    lob_handler_ = nullptr;
  }
}

RC Table::create(Db *db, int32_t table_id, const char *path, const char *name, const char *base_dir,
    span<const AttrInfoSqlNode> attributes, const vector<string> &primary_keys, StorageFormat storage_format, StorageEngine storage_engine, const vector<ForeignKeySqlNode> &foreign_keys)
{
  if (table_id < 0) {
    LOG_WARN("invalid table id. table_id=%d, table_name=%s", table_id, name);
    return RC::INVALID_ARGUMENT;
  }

  if (common::is_blank(name)) {
    LOG_WARN("Name cannot be empty");
    return RC::INVALID_ARGUMENT;
  }
  LOG_INFO("Begin to create table %s:%s", base_dir, name);

  if (attributes.size() == 0) {
    LOG_WARN("Invalid arguments. table_name=%s, attribute_count=%d", name, attributes.size());
    return RC::INVALID_ARGUMENT;
  }

  RC rc = RC::SUCCESS;

  // 使用 table_name.table记录一个表的元数据
  // 判断表文件是否已经存在
  int fd = ::open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) {
    if (EEXIST == errno) {
      LOG_ERROR("Failed to create table file, it has been created. %s, EEXIST, %s", path, strerror(errno));
      return RC::SCHEMA_TABLE_EXIST;
    }
    LOG_ERROR("Create table file failed. filename=%s, errmsg=%d:%s", path, errno, strerror(errno));
    return RC::IOERR_OPEN;
  }

  close(fd);

  // 创建文件
  const vector<FieldMeta> *trx_fields = db->trx_kit().trx_fields();
  if ((rc = table_meta_.init(table_id, name, trx_fields, attributes, primary_keys, storage_format, storage_engine)) != RC::SUCCESS) {
    LOG_ERROR("Failed to init table meta. name:%s, ret:%d", name, rc);
    return rc;  // delete table file
  }

  table_meta_.set_foreign_keys(foreign_keys);
  fstream fs;
  fs.open(path, ios_base::out | ios_base::binary);
  if (!fs.is_open()) {
    LOG_ERROR("Failed to open file for write. file name=%s, errmsg=%s", path, strerror(errno));
    return RC::IOERR_OPEN;
  }

  // 记录元数据到文件中
  table_meta_.serialize(fs);
  fs.close();

  db_       = db;

  string             data_file = table_data_file(base_dir, name);
  BufferPoolManager &bpm       = db->buffer_pool_manager();
  rc                           = bpm.create_file(data_file.c_str());
  if (rc != RC::SUCCESS) {
    LOG_ERROR("Failed to create disk buffer pool of data file. file name=%s", data_file.c_str());
    return rc;
  }

  if (table_meta_.has_text_fields()) {
    const string lob_file = table_lob_file(base_dir, name);
    auto handler = make_unique<LobFileHandler>();
    rc = handler->create_file(lob_file.c_str());
    if (OB_FAIL(rc)) {
      ::unlink(data_file.c_str());
      ::unlink(path);
      return rc;
    }
    lob_handler_ = handler.release();
  }

  if (table_meta_.storage_engine() == StorageEngine::HEAP) {
    engine_ = make_unique<HeapTableEngine>(&table_meta_, db_, this);
  } else if (table_meta_.storage_engine() == StorageEngine::LSM) {
    engine_ = make_unique<LsmTableEngine>(&table_meta_, db_, this);
  } else {
    rc = RC::UNSUPPORTED;
    LOG_WARN("Unsupported storage engine type: %d", table_meta_.storage_engine());
    return rc;
  }
  rc = engine_->open();
  if (rc != RC::SUCCESS) {
    LOG_WARN("Failed to open table %s due to engine open failed.", data_file.c_str());
    if (lob_handler_ != nullptr) {
      engine_.reset();
      delete lob_handler_;
      lob_handler_ = nullptr;
      ::unlink(table_lob_file(base_dir, name).c_str());
      ::unlink(data_file.c_str());
      ::unlink(path);
    }
    return rc;
  }

  LOG_INFO("Successfully create table %s:%s", base_dir, name);
  return rc;
}

RC Table::create_view(Db *db, int32_t table_id, const char *meta_file, const char *name,
    span<const AttrInfoSqlNode> attributes, const string &definition)
{
  RC rc = table_meta_.init(table_id, name, nullptr, attributes, {}, StorageFormat::ROW_FORMAT, StorageEngine::HEAP);
  if (OB_FAIL(rc)) {
    return rc;
  }
  table_meta_.set_view_definition(definition);

  const int fd = ::open(meta_file, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) {
    return errno == EEXIST ? RC::SCHEMA_TABLE_EXIST : RC::IOERR_OPEN;
  }
  ::close(fd);

  // 视图只持久化定义和结果列元数据。
  fstream output(meta_file, ios_base::out | ios_base::binary);
  if (!output || table_meta_.serialize(output) <= 0) {
    output.close();
    ::unlink(meta_file);
    return RC::IOERR_WRITE;
  }
  output.close();
  if (!output) {
    ::unlink(meta_file);
    return RC::IOERR_WRITE;
  }
  db_ = db;
  return RC::SUCCESS;
}

RC Table::open(Db *db, const char *meta_file, const char *base_dir)
{
  // 加载元数据文件
  fstream fs;
  string  meta_file_path = string(base_dir) + common::FILE_PATH_SPLIT_STR + meta_file;
  fs.open(meta_file_path, ios_base::in | ios_base::binary);
  if (!fs.is_open()) {
    LOG_ERROR("Failed to open meta file for read. file name=%s, errmsg=%s", meta_file_path.c_str(), strerror(errno));
    return RC::IOERR_OPEN;
  }
  if (table_meta_.deserialize(fs) < 0) {
    LOG_ERROR("Failed to deserialize table meta. file name=%s", meta_file_path.c_str());
    fs.close();
    return RC::INTERNAL;
  }
  fs.close();

  db_       = db;

  if (is_view()) {
    return RC::SUCCESS;
  }

  // // 加载数据文件
  // RC rc = init_record_handler(base_dir);
  // if (rc != RC::SUCCESS) {
  //   LOG_ERROR("Failed to open table %s due to init record handler failed.", base_dir);
  //   // don't need to remove the data_file
  //   return rc;
  // }
  RC rc = RC::SUCCESS;
  if (table_meta_.has_text_fields()) {
    const string lob_file = table_lob_file(base_dir, name());
    auto handler = make_unique<LobFileHandler>();
    rc = handler->open_file(lob_file.c_str());
    if (OB_FAIL(rc)) {
      return rc;
    }
    lob_handler_ = handler.release();
  }

  if (table_meta_.storage_engine() == StorageEngine::HEAP) {
    engine_ = make_unique<HeapTableEngine>(&table_meta_, db_, this);
  }  else if (table_meta_.storage_engine() == StorageEngine::LSM) {
    engine_ = make_unique<LsmTableEngine>(&table_meta_, db_, this);
  } else {
    rc = RC::UNSUPPORTED;
    LOG_ERROR("Unsupported storage engine type: %d", table_meta_.storage_engine());
    return rc;
  }

  rc = engine_->open();
  if (rc != RC::SUCCESS) {
    LOG_ERROR("Failed to open table %s due to engine open failed.", base_dir);
    return rc;
  }

  return rc;
}

namespace {
// Constraints protect the current state, even when the writer has an older
// read snapshot. A matching version owned by another writer may still commit
// or roll back, so neither existence nor absence can safely be assumed.
RC constraint_version(Table &table, const Record &record, Trx *trx)
{
  const auto fields = table.table_meta().trx_fields();
  if (fields.size() < 2) return RC::SUCCESS;
  const int32_t begin = Field(&table, &fields[0]).get_int(record);
  const int32_t end = Field(&table, &fields[1]).get_int(record);
  if (end > 0 && end != std::numeric_limits<int32_t>::max()) return RC::RECORD_INVISIBLE;
  if (end < 0) {
    return trx && end == -trx->id() ? RC::RECORD_INVISIBLE : RC::LOCKED_CONCURRENCY_CONFLICT;
  }
  if (begin < 0 && (!trx || begin != -trx->id())) return RC::LOCKED_CONCURRENCY_CONFLICT;
  return RC::SUCCESS;
}

RC contains_key(Table &table, const vector<string> &names, const vector<Value> &values,
    const RID *ignore, Trx *trx, bool &found)
{
  RecordScanner *raw = nullptr;
  RC rc = table.get_record_scanner(raw, nullptr, ReadWriteMode::READ_ONLY);
  unique_ptr<RecordScanner> scanner(raw);
  if (OB_FAIL(rc)) return rc;
  Record record;
  found = false;
  while (OB_SUCC(rc = scanner->next(record))) {
    if (ignore && record.rid() == *ignore) continue;
    bool matches = true;
    for (size_t i = 0; i < names.size(); ++i) {
      const auto *field = table.table_meta().field(names[i].c_str());
      if (!field) { rc = RC::SCHEMA_FIELD_NOT_EXIST; break; }
      Value value;
      rc = table.read_value_from_record(record.data(), *field, value);
      if (OB_FAIL(rc)) break;
      if (value.is_null() || value.compare(values[i]) != 0) { matches = false; break; }
    }
    if (OB_FAIL(rc)) break;
    if (!matches) continue;
    rc = constraint_version(table, record, trx);
    if (rc == RC::RECORD_INVISIBLE) continue;
    found = OB_SUCC(rc);
    break;
  }
  scanner->close_scan();
  return rc == RC::RECORD_EOF ? RC::SUCCESS : rc;
}
}

RC Table::check_keys(const Record &record, const RID *ignore, Trx *trx)
{
  const auto &pk = table_meta_.primary_keys();
  bool found = false;
  if (!pk.empty()) {
    vector<Value> values(pk.size());
    for (size_t i = 0; i < pk.size(); ++i) {
      const auto *field = table_meta_.field(pk[i].c_str());
      if (!field) return RC::SCHEMA_FIELD_NOT_EXIST;
      RC rc = read_value_from_record(record.data(), *field, values[i]);
      if (OB_FAIL(rc)) return rc;
      if (values[i].is_null()) return RC::SCHEMA_FIELD_TYPE_MISMATCH;
    }
    RC rc = contains_key(*this, pk, values, ignore, trx, found);
    if (OB_FAIL(rc) || found) return found ? RC::RECORD_DUPLICATE_KEY : rc;
  }
  for (const auto &fk : table_meta_.foreign_keys()) {
    Value value;
    RC rc = read_value_from_record(record.data(), *table_meta_.field(fk.field.c_str()), value);
    if (OB_FAIL(rc)) return rc;
    if (value.is_null()) continue;
    Table *parent = db_->find_table(fk.parent.c_str());
    if (!parent) return RC::FOREIGN_KEY_VIOLATION;
    if (parent == this) {
      Value self;
      rc = read_value_from_record(record.data(), *table_meta_.field(fk.target.c_str()), self);
      if (OB_FAIL(rc)) return rc;
      if (self.compare(value) == 0) continue;
    }
    rc = contains_key(*parent, {fk.target}, {value}, parent == this ? ignore : nullptr, trx, found);
    if (OB_FAIL(rc) || !found) return OB_FAIL(rc) ? rc : RC::FOREIGN_KEY_VIOLATION;
  }
  return RC::SUCCESS;
}

RC Table::check_references(const Record &old_record, const Record *replacement, Trx *trx)
{
  if (table_meta_.primary_keys().empty()) return RC::SUCCESS;
  vector<string> tables;
  db_->all_tables(tables);
  for (const auto &name : tables) {
    Table *child = db_->find_table(name.c_str());
    for (const auto &fk : child->table_meta().foreign_keys()) {
      if (fk.parent != this->name()) continue;
      const auto *field = table_meta_.field(fk.target.c_str());
      Value before, after;
      RC rc = read_value_from_record(old_record.data(), *field, before);
      if (OB_FAIL(rc)) return rc;
      if (replacement) {
        rc = read_value_from_record(replacement->data(), *field, after);
        if (OB_FAIL(rc)) return rc;
        if (before.compare(after) == 0) continue;
      }
      bool found = false;
      rc = contains_key(*child, {fk.field}, {before}, child == this ? &old_record.rid() : nullptr, trx, found);
      if (OB_FAIL(rc) || found) return OB_FAIL(rc) ? rc : RC::FOREIGN_KEY_VIOLATION;
    }
  }
  return RC::SUCCESS;
}

RC Table::insert_record(Record &record, Trx *trx)
{
  if (is_view()) return RC::UNSUPPORTED;
  std::lock_guard lock(db_->constraint_mutex);
  RC rc = RC::SUCCESS;
  if (table_meta_.storage_engine() == StorageEngine::HEAP && table_meta_.storage_format() == StorageFormat::ROW_FORMAT)
    rc = check_keys(record, nullptr, trx);
  return OB_SUCC(rc) ? engine_->insert_record(record) : rc;
}

RC Table::insert_chunk(const Chunk& chunk)
{
  if (table_meta_.storage_format() == StorageFormat::ROW_FORMAT &&
      (!table_meta_.primary_keys().empty() || !table_meta_.foreign_keys().empty())) return RC::UNSUPPORTED;
  return engine_->insert_chunk(chunk);
}

RC Table::visit_record(const RID &rid, function<bool(Record &)> visitor)
{
  return engine_->visit_record(rid, visitor);
}

RC Table::insert_record_with_trx(Record &record, Trx *trx)
{
  return engine_->insert_record_with_trx(record, trx);
}
RC Table::delete_record_with_trx(const Record &record, Trx *trx)
{
  return engine_->delete_record_with_trx(record, trx);
}

RC Table::update_record_with_trx(const Record &old_record, const Record &new_record, Trx* trx)
{
  std::lock_guard lock(db_->constraint_mutex);
  RC rc = check_keys(new_record, &old_record.rid(), trx);
  if (OB_SUCC(rc)) rc = check_references(old_record, &new_record, trx);
  return OB_SUCC(rc) ? engine_->update_record_with_trx(old_record, new_record, trx) : rc;
}

RC Table::get_record(const RID &rid, Record &record)
{
  return engine_->get_record(rid, record);
}

const char *Table::name() const { return table_meta_.name(); }

const TableMeta &Table::table_meta() const { return table_meta_; }

RC Table::make_record(int value_num, const Value *values, Record &record)
{
  RC rc = RC::SUCCESS;
  // 检查字段类型是否一致
  if (value_num + table_meta_.sys_field_num() != table_meta_.field_num()) {
    LOG_WARN("Input values don't match the table's schema, table name:%s", table_meta_.name());
    return RC::SCHEMA_FIELD_MISSING;
  }

  const int normal_field_start_index = table_meta_.sys_field_num();
  // 复制所有字段的值
  int   record_size = table_meta_.record_size();
  char *record_data = (char *)malloc(record_size);
  memset(record_data, 0, record_size);

  for (int i = 0; i < value_num && OB_SUCC(rc); i++) {
    const FieldMeta *field = table_meta_.field(i + normal_field_start_index);
    const Value &    value = values[i];
    rc = set_value_to_record(record_data, value, field);
  }
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to make record. table name:%s", table_meta_.name());
    free(record_data);
    return rc;
  }

  record.set_data_owner(record_data, record_size);
  return RC::SUCCESS;
}

RC Table::set_value_to_record(char *record_data, const Value &value, const FieldMeta *field)
{
  if (value.is_null()) {
    if (!field->nullable()) {
      return RC::SCHEMA_FIELD_TYPE_MISMATCH;
    }
    table_meta_.set_null(record_data, *field, true);
    memset(record_data + field->offset(), 0, field->len());
    return RC::SUCCESS;
  }

  Value converted;
  const Value *input = &value;
  if (value.attr_type() != field->value_type()) {
    RC rc = Value::cast_to(value, field->value_type(), converted);
    if (OB_FAIL(rc)) {
      return rc;
    }
    input = &converted;
  }

  table_meta_.set_null(record_data, *field, false);
  char *destination = record_data + field->offset();
  if (field->type() == AttrType::TEXTS) {
    if (input->length() > MAX_TEXT_LENGTH) {
      return RC::INVALID_ARGUMENT;
    }
    LobReference reference;
    reference.length = input->length();
    if (reference.length > 0) {
      RC rc = lob_handler_->insert_data(reference.offset, reference.length, input->data());
      if (OB_FAIL(rc)) {
        return rc;
      }
    }
    memcpy(destination, &reference, sizeof(reference));
  } else if (field->type() == AttrType::CHARS) {
    const int bytes = std::min(field->len(), input->length());
    memset(destination, 0, field->len());
    if (bytes > 0) {
      memcpy(destination, input->data(), bytes);
    }
  } else {
    if (input->length() != field->len()) {
      return RC::SCHEMA_FIELD_TYPE_MISMATCH;
    }
    memcpy(destination, input->data(), field->len());
  }
  return RC::SUCCESS;
}

RC Table::read_value_from_record(const char *record_data, const FieldMeta &field, Value &value) const
{
  if (table_meta_.is_null(record_data, field)) {
    value.set_null();
    return RC::SUCCESS;
  }

  const char *data = record_data + field.offset();
  if (field.type() == AttrType::TEXTS) {
    LobReference reference;
    memcpy(&reference, data, sizeof(reference));
    if (reference.length < 0 || reference.length > MAX_TEXT_LENGTH || reference.offset < 0) {
      return RC::IOERR_READ;
    }
    string text(reference.length, '\0');
    if (reference.length > 0) {
      RC rc = lob_handler_->get_data(reference.offset, reference.length, text.data());
      if (OB_FAIL(rc)) {
        return rc;
      }
    }
    value.set_string(text.c_str(), text.size());
  } else {
    value.reset();
    value.set_type(field.type());
    value.set_data(data, field.len());
  }
  return RC::SUCCESS;
}

RC Table::get_record_scanner(RecordScanner *&scanner, Trx *trx, ReadWriteMode mode)
{
  return is_view() ? RC::UNSUPPORTED : engine_->get_record_scanner(scanner, trx, mode);
}

RC Table::get_chunk_scanner(ChunkFileScanner &scanner, Trx *trx, ReadWriteMode mode)
{
  return engine_->get_chunk_scanner(scanner, trx, mode);
}

RC Table::create_index(Trx *trx, const FieldMeta *field_meta, const char *index_name)
{
  if (field_meta == nullptr) {
    return RC::INVALID_ARGUMENT;
  }
  IndexMeta index_meta;
  const RC rc = index_meta.init(index_name, *field_meta);
  return OB_SUCC(rc) ? create_index(trx, index_meta) : rc;
}

RC Table::create_index(Trx *trx, const IndexMeta &index_meta)
{
  return engine_->create_index(trx, index_meta);
}

RC Table::delete_record(const Record &record)
{
  std::lock_guard lock(db_->constraint_mutex);
  // MVCC logical deletes check references before marking the version.
  // Rollback and VACUUM only unlink physical versions.
  if (table_meta_.trx_fields().size() >= 2) return engine_->delete_record(record);
  RC rc = check_references(record, nullptr, nullptr);
  return OB_SUCC(rc) ? engine_->delete_record(record) : rc;
}

Index *Table::find_index(const char *index_name) const
{
  return is_view() ? nullptr : engine_->find_index(index_name);
}
Index *Table::find_index_by_field(const char *field_name) const
{
  return engine_->find_index_by_field(field_name);
}

RC Table::sync()
{
  return is_view() ? RC::SUCCESS : engine_->sync();
}

RC Table::alter_schema(const AlterColumnSqlNode &rename, const vector<ForeignKeySqlNode> &keys, bool drop_key)
{
  std::lock_guard lock(db_->constraint_mutex);
  if (is_view()) return RC::UNSUPPORTED;
  TableMeta updated(table_meta_);
  if (!rename.old_name.empty()) {
    const auto *field = table_meta_.field(rename.old_name.c_str());
    if (!field || !field->visible()) return RC::SCHEMA_FIELD_NOT_EXIST;
    if (table_meta_.field(rename.new_name.c_str())) return RC::INVALID_ARGUMENT;
    for (int i = 0; i < table_meta_.index_num(); ++i) {
      const auto &fields = table_meta_.index(i)->fields();
      if (std::find(fields.begin(), fields.end(), rename.old_name) != fields.end()) return RC::UNSUPPORTED;
    }
    vector<string> tables;
    db_->all_tables(tables);
    for (const auto &name : tables) {
      const auto &meta = db_->find_table(name.c_str())->table_meta();
      if (!meta.view_definition().empty() && std::regex_search(meta.view_definition(),
          std::regex("\\b" + string(this->name()) + "\\b", std::regex::icase))) return RC::UNSUPPORTED;
      for (const auto &fk : meta.foreign_keys()) {
        if (fk.parent == this->name() && fk.target == rename.old_name) return RC::FOREIGN_KEY_VIOLATION;
      }
    }
    updated.rename_field(rename.old_name, rename.new_name);
  } else if (drop_key) {
    if (keys.size() != 1) return RC::INVALID_ARGUMENT;
    const auto &requested = keys.front();
    auto all_keys = table_meta_.foreign_keys();
    auto matches = [&](const ForeignKeySqlNode &fk) {
      return fk.field == requested.field && (requested.parent.empty() ||
          (fk.parent == requested.parent && fk.target == requested.target));
    };
    if (std::count_if(all_keys.begin(), all_keys.end(), matches) != 1) return RC::INVALID_ARGUMENT;
    all_keys.erase(std::find_if(all_keys.begin(), all_keys.end(), matches));
    updated.set_foreign_keys(all_keys);
  } else {
    if (keys.size() != 1 ||
        table_meta_.storage_format() != StorageFormat::ROW_FORMAT || table_meta_.storage_engine() != StorageEngine::HEAP)
      return RC::UNSUPPORTED;
    const auto &fk = keys.front();
    Table *parent = db_->find_table(fk.parent.c_str());
    if (!parent) return RC::SCHEMA_TABLE_NOT_EXIST;
    if (parent->table_meta().storage_engine() != StorageEngine::HEAP ||
        parent->table_meta().storage_format() != StorageFormat::ROW_FORMAT) return RC::UNSUPPORTED;
    if (parent->table_meta().trx_fields().size() != table_meta_.trx_fields().size()) return RC::UNSUPPORTED;
    const auto *target = parent->table_meta().field(fk.target.c_str());
    const auto *field = table_meta_.field(fk.field.c_str());
    if (!target || !field || !field->visible()) return RC::SCHEMA_FIELD_NOT_EXIST;
    if (target->type() != field->type() || parent->table_meta().primary_keys() != vector<string>{fk.target})
      return RC::FOREIGN_KEY_VIOLATION;
    auto all_keys = table_meta_.foreign_keys();
    for (const auto &existing : all_keys) {
      if (existing.field == fk.field && existing.target == fk.target && existing.parent == fk.parent)
        return RC::INVALID_ARGUMENT;
    }
    RecordScanner *raw = nullptr;
    RC rc = get_record_scanner(raw, nullptr, ReadWriteMode::READ_ONLY);
    unique_ptr<RecordScanner> scanner(raw);
    if (OB_FAIL(rc)) return rc;
    vector<Value> values;
    Record record;
    while (OB_SUCC(rc = scanner->next(record))) {
      rc = constraint_version(*this, record, nullptr);
      if (rc == RC::RECORD_INVISIBLE) continue;
      if (OB_FAIL(rc)) break;
      Value value;
      rc = read_value_from_record(record.data(), *field, value);
      if (OB_FAIL(rc)) break;
      if (!value.is_null()) values.push_back(value);
    }
    scanner->close_scan();
    if (rc != RC::RECORD_EOF) return rc;
    for (const auto &value : values) {
      bool found = false;
      rc = contains_key(*parent, {fk.target}, {value}, nullptr, nullptr, found);
      if (OB_FAIL(rc) || !found) return OB_FAIL(rc) ? rc : RC::FOREIGN_KEY_VIOLATION;
    }
    all_keys.push_back(fk);
    updated.set_foreign_keys(all_keys);
  }
  const string meta = table_meta_file(db_->path().c_str(), name());
  const string tmp = meta + ".alter.tmp";
  fstream out(tmp, ios_base::out | ios_base::binary | ios_base::trunc);
  if (!out) return RC::IOERR_OPEN;
  const int bytes = updated.serialize(out);
  out.close();
  if (bytes <= 0 || !out || ::rename(tmp.c_str(), meta.c_str()) != 0) {
    ::unlink(tmp.c_str());
    return RC::IOERR_WRITE;
  }
  table_meta_.swap(updated);
  return RC::SUCCESS;
}
