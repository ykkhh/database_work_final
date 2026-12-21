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
// Created by WangYunlai on 2021/6/9.
//

#include "sql/operator/table_scan_physical_operator.h"
#include "event/sql_debug.h"
#include "session/session.h"
#include "storage/record/heap_record_scanner.h"
#include "storage/table/table.h"

using namespace std;

RC TableScanPhysicalOperator::open(Trx *trx)
{
  RC rc = table_->get_record_scanner(record_scanner_, trx, mode_);
  if (rc == RC::SUCCESS) {
    tuple_.set_schema(table_, table_->table_meta().field_metas(), alias_);
  }
  trx_ = trx;
  return rc;
}

bool TableScanPhysicalOperator::supports_page_scan() const
{
  const TableMeta &meta = table_->table_meta();
  return mode_ == ReadWriteMode::READ_ONLY && meta.storage_engine() == StorageEngine::HEAP &&
         meta.storage_format() == StorageFormat::ROW_FORMAT;
}

RC TableScanPhysicalOperator::next() { return next_filtered(false); }

RC TableScanPhysicalOperator::first_in_page(PageNum page)
{
  auto *scanner = dynamic_cast<HeapRecordScanner *>(record_scanner_);
  if (!scanner || !supports_page_scan()) {
    return RC::UNSUPPORTED;
  }
  RC rc = scanner->open_page(page);
  return OB_FAIL(rc) ? rc : next_in_page();
}

RC TableScanPhysicalOperator::next_in_page()
{
  return next_filtered(true);
}

RC TableScanPhysicalOperator::next_filtered(bool current_page_only)
{
  RC rc = RC::SUCCESS;
  auto *page = current_page_only ? dynamic_cast<HeapRecordScanner *>(record_scanner_) : nullptr;
  if (current_page_only && page == nullptr) {
    return RC::UNSUPPORTED;
  }
  Session *session = Session::current_session();
  bool filter_result = false;
  while (OB_SUCC(rc = page ? page->next_in_page(current_record_) : record_scanner_->next(current_record_))) {
    LOG_TRACE("got a record. rid=%s", current_record_.rid().to_string().c_str());
    
    tuple_.set_record(&current_record_);
    rc = filter(tuple_, filter_result);
    if (rc != RC::SUCCESS) {
      LOG_TRACE("record filtered failed=%s", strrc(rc));
      return rc;
    }

    if (session && session->sql_debug_on()) {
      sql_debug(filter_result ? "get a tuple: %s" : "a tuple is filtered: %s", tuple_.to_string().c_str());
    }
    if (filter_result) {
      break;
    }
  }
  return rc;
}

RC TableScanPhysicalOperator::close() {
  RC rc = RC::SUCCESS;
  if (record_scanner_ != nullptr) {
    rc = record_scanner_->close_scan();
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to close record scanner");
    }
    delete record_scanner_;
    record_scanner_ = nullptr;
  }
  return rc;

}

Tuple *TableScanPhysicalOperator::current_tuple()
{
  tuple_.set_record(&current_record_);
  return &tuple_;
}

string TableScanPhysicalOperator::param() const { return table_->name(); }

void TableScanPhysicalOperator::set_predicates(vector<unique_ptr<Expression>> &&exprs)
{
  predicates_ = std::move(exprs);
}

RC TableScanPhysicalOperator::filter(RowTuple &tuple, bool &result)
{
  RC    rc = RC::SUCCESS;
  Value value;
  for (unique_ptr<Expression> &expr : predicates_) {
    rc = expr->get_value(tuple, value);
    if (rc != RC::SUCCESS) {
      return rc;
    }

    bool tmp_result = value.get_boolean();
    if (!tmp_result) {
      result = false;
      return rc;
    }
  }

  result = true;
  return rc;
}
