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
// Created by wangyunlai.wyl on 2021/5/19.
//

#include "storage/index/bplus_tree_index.h"
#include "storage/common/codec.h"
#include "common/log/log.h"
#include "storage/table/table.h"
#include "storage/db/db.h"

BplusTreeIndex::~BplusTreeIndex() noexcept { close(); }

RC BplusTreeIndex::create(Table *table, const char *file_name, const IndexMeta &index_meta, const FieldMeta &field_meta)
{
  if (inited_) {
    LOG_WARN("Failed to create index due to the index has been created before. file_name:%s, index:%s, field:%s",
        file_name, index_meta.name(), index_meta.field());
    return RC::RECORD_OPENNED;
  }

  RC rc = init_key_layout(table, index_meta, field_meta);
  if (OB_FAIL(rc)) {
    return rc;
  }

  BufferPoolManager &bpm = table->db()->buffer_pool_manager();
  const AttrType key_type = key_fields_.size() == 1 ? field_meta.type() : AttrType::INDEX_KEYS;
  rc = index_handler_.create(table->db()->log_handler(), bpm, file_name, key_type, key_length_);
  if (RC::SUCCESS != rc) {
    LOG_WARN("Failed to create index_handler, file_name:%s, index:%s, field:%s, rc:%s",
        file_name, index_meta.name(), index_meta.field(), strrc(rc));
    return rc;
  }

  inited_ = true;
  table_  = table;
  LOG_INFO("Successfully create index, file_name:%s, index:%s, field:%s",
    file_name, index_meta.name(), index_meta.field());
  return RC::SUCCESS;
}

RC BplusTreeIndex::open(Table *table, const char *file_name, const IndexMeta &index_meta, const FieldMeta &field_meta)
{
  if (inited_) {
    LOG_WARN("Failed to open index due to the index has been initedd before. file_name:%s, index:%s, field:%s",
        file_name, index_meta.name(), index_meta.field());
    return RC::RECORD_OPENNED;
  }

  RC rc = init_key_layout(table, index_meta, field_meta);
  if (OB_FAIL(rc)) {
    return rc;
  }

  BufferPoolManager &bpm = table->db()->buffer_pool_manager();
  rc = index_handler_.open(table->db()->log_handler(), bpm, file_name);
  if (RC::SUCCESS != rc) {
    LOG_WARN("Failed to open index_handler, file_name:%s, index:%s, field:%s, rc:%s",
        file_name, index_meta.name(), index_meta.field(), strrc(rc));
    return rc;
  }

  inited_ = true;
  table_  = table;
  LOG_INFO("Successfully open index, file_name:%s, index:%s, field:%s",
    file_name, index_meta.name(), index_meta.field());
  return RC::SUCCESS;
}

RC BplusTreeIndex::close()
{
  if (inited_) {
    LOG_INFO("Begin to close index, index:%s, field:%s", index_meta_.name(), index_meta_.field());
    index_handler_.close();
    inited_ = false;
  }
  LOG_INFO("Successfully close index.");
  return RC::SUCCESS;
}

RC BplusTreeIndex::init_key_layout(Table *table, const IndexMeta &index_meta, const FieldMeta &field_meta)
{
  Index::init(index_meta, field_meta);
  key_fields_.clear();
  size_t encoded_length = 0;
  for (const string &name : index_meta.fields()) {
    const FieldMeta *field = table->table_meta().field(name.c_str());
    if (field == nullptr) {
      return RC::SCHEMA_FIELD_NOT_EXIST;
    }
    key_fields_.push_back(*field);
    encoded_length += field->type() == AttrType::CHARS ? 2ULL * field->len() + 2 : 10;
  }

  const size_t key_length = key_fields_.size() == 1 ? field_meta.len() : encoded_length;
  if (key_length == 0 || key_length > BP_PAGE_DATA_SIZE / 3) {
    return RC::INVALID_ARGUMENT;
  }
  key_length_ = key_length;
  return RC::SUCCESS;
}

bool BplusTreeIndex::has_null_key(const char *record) const
{
  for (const FieldMeta &field : key_fields_) {
    if (table_->table_meta().is_null(record, field)) {
      return true;
    }
  }
  return false;
}

RC BplusTreeIndex::encode_key(const char *record, string &buffer, const char *&key) const
{
  if (key_fields_.size() == 1) {
    key = record + field_meta_.offset();
    return RC::SUCCESS;
  }

  // 按索引列顺序编码，保留类型内部的比较顺序以及列之间的边界。
  bytes encoded;
  for (const FieldMeta &field : key_fields_) {
    Value value;
    value.set_type(field.type());
    value.set_data(record + field.offset(), field.len());
    RC rc = Codec::encode_value(value, encoded);
    if (OB_FAIL(rc)) {
      return rc;
    }
  }
  buffer.assign(encoded.begin(), encoded.end());
  buffer.resize(key_length_, '\0');
  key = buffer.data();
  return RC::SUCCESS;
}

RC BplusTreeIndex::encode_lookup_key(span<const Value> values, string &key) const
{
  if (key_fields_.size() <= 1 || values.size() != key_fields_.size()) {
    return RC::INVALID_ARGUMENT;
  }
  bytes encoded;
  for (size_t i = 0; i < values.size(); ++i) {
    const Value &value = values[i];
    const FieldMeta &field = key_fields_[i];
    // FLOAT 比较使用容差，固定字节的等值边界无法覆盖整个容差范围。
    if (value.attr_type() != field.type() || field.type() == AttrType::FLOATS || value.length() > field.len()) {
      return RC::UNSUPPORTED;
    }
    RC rc = Codec::encode_value(value, encoded);
    if (OB_FAIL(rc)) {
      return rc;
    }
  }
  key.assign(encoded.begin(), encoded.end());
  key.resize(key_length_, '\0');
  return RC::SUCCESS;
}

bool BplusTreeIndex::key_changed(const char *before, const char *after) const
{
  const bool before_null = has_null_key(before);
  const bool after_null = has_null_key(after);
  if (before_null || after_null) {
    return before_null != after_null;
  }

  string before_buffer;
  string after_buffer;
  const char *before_key = nullptr;
  const char *after_key = nullptr;
  if (OB_FAIL(encode_key(before, before_buffer, before_key)) || OB_FAIL(encode_key(after, after_buffer, after_key))) {
    return true;
  }
  if (key_fields_.size() > 1) {
    return before_buffer != after_buffer;
  }

  Value left;
  left.set_type(field_meta_.type());
  left.set_data(before_key, key_length_);
  Value right;
  right.set_type(field_meta_.type());
  right.set_data(after_key, key_length_);
  return left.compare(right) != 0;
}

RC BplusTreeIndex::insert_entry(const char *record, const RID *rid)
{
  // 任一索引列为 NULL 时不检查唯一性，也不写入等值索引。
  if (has_null_key(record)) {
    return RC::SUCCESS;
  }
  string buffer;
  const char *key = nullptr;
  RC rc = encode_key(record, buffer, key);
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (!index_meta_.unique()) {
    return index_handler_.insert_entry(key, rid);
  }

  scoped_lock guard(unique_lock_);
  list<RID> matches;
  rc = index_handler_.get_entry(key, key_length_, matches);
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (!matches.empty()) {
    return RC::RECORD_DUPLICATE_KEY;
  }
  return index_handler_.insert_entry(key, rid);
}

RC BplusTreeIndex::delete_entry(const char *record, const RID *rid)
{
  if (has_null_key(record)) {
    return RC::SUCCESS;
  }
  string buffer;
  const char *key = nullptr;
  RC rc = encode_key(record, buffer, key);
  return OB_SUCC(rc) ? index_handler_.delete_entry(key, rid) : rc;
}

IndexScanner *BplusTreeIndex::create_scanner(
    const char *left_key, int left_len, bool left_inclusive, const char *right_key, int right_len, bool right_inclusive)
{
  BplusTreeIndexScanner *index_scanner = new BplusTreeIndexScanner(index_handler_);
  RC rc = index_scanner->open(left_key, left_len, left_inclusive, right_key, right_len, right_inclusive);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to open index scanner. rc=%d:%s", rc, strrc(rc));
    delete index_scanner;
    return nullptr;
  }
  return index_scanner;
}

RC BplusTreeIndex::sync() { return index_handler_.sync(); }

////////////////////////////////////////////////////////////////////////////////
BplusTreeIndexScanner::BplusTreeIndexScanner(BplusTreeHandler &tree_handler) : tree_scanner_(tree_handler) {}

BplusTreeIndexScanner::~BplusTreeIndexScanner() noexcept { tree_scanner_.close(); }

RC BplusTreeIndexScanner::open(
    const char *left_key, int left_len, bool left_inclusive, const char *right_key, int right_len, bool right_inclusive)
{
  return tree_scanner_.open(left_key, left_len, left_inclusive, right_key, right_len, right_inclusive);
}

RC BplusTreeIndexScanner::next_entry(RID *rid) { return tree_scanner_.next_entry(*rid); }

RC BplusTreeIndexScanner::destroy()
{
  delete this;
  return RC::SUCCESS;
}
