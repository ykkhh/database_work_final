#include "sql/operator/update_physical_operator.h"

#include "common/log/log.h"
#include "storage/table/table.h"
#include "storage/db/db.h"
#include "storage/trx/trx.h"

RC UpdatePhysicalOperator::open(Trx *trx)
{
  // MVCC 在事务层逐行锁定约束检查和版本替换，扫描期间无需持有约束锁。
  std::unique_lock<std::recursive_mutex> lock(table_->db()->constraint_mutex, std::defer_lock);
  if (trx->type() != TrxKit::Type::MVCC) {
    lock.lock();
  }
  PhysicalOperator &child = *children_.front();
  RC rc = child.open(trx);
  if (OB_FAIL(rc)) {
    return rc;
  }

  // 先读取并计算整条语句的修改，再关闭扫描，避免修改索引时扰乱游标。
  vector<pair<Record, Record>> updates;
  RowTuple updated_tuple;
  updated_tuple.set_schema(table_, table_->table_meta().field_metas());
  while (OB_SUCC(rc = child.next())) {
    auto *tuple = static_cast<RowTuple *>(child.current_tuple());
    const Record &record = tuple->record();
    Record original;
    Record updated;
    if (OB_FAIL(rc = original.copy_data(record.data(), record.len())) ||
        OB_FAIL(rc = updated.copy_data(record.data(), record.len()))) {
      break;
    }
    original.set_rid(record.rid());
    updated.set_rid(record.rid());
    updated_tuple.set_record(&updated);

    // 单表 UPDATE 依照 SET 顺序求值，后面的表达式可以读取已赋值的列。
    for (const UpdateAssignment &assignment : assignments_) {
      Value value;
      if (OB_FAIL(rc = assignment.expression->get_value(updated_tuple, value))) {
        break;
      }
      if (OB_FAIL(rc = table_->set_value_to_record(updated.data(), value, assignment.field))) {
        break;
      }
    }
    if (OB_FAIL(rc)) {
      break;
    }
    updates.emplace_back(std::move(original), std::move(updated));
  }

  const RC close_rc = child.close();
  if (rc != RC::RECORD_EOF) {
    return rc;
  }
  if (OB_FAIL(close_rc)) {
    return close_rc;
  }

  auto update = updates.begin();
  for (; update != updates.end(); ++update) {
    if (OB_FAIL(rc = trx->update_record(table_, update->first, update->second))) {
      while (update != updates.begin()) {
        --update;
        const RC undo = trx->update_record(table_, update->second, update->first);
        if (OB_FAIL(undo)) {
          LOG_ERROR("Failed to restore record after UPDATE: %s", strrc(undo));
        }
      }
      return rc;
    }
  }
  return RC::SUCCESS;
}
