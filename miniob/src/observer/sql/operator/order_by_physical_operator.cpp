#include "sql/operator/order_by_physical_operator.h"
#include "sql/operator/stable_top_k.h"
#include "sql/operator/table_scan_physical_operator.h"
#include "session/session.h"
#include "storage/record/page_bounds.h"
#include "storage/trx/trx.h"

#include <algorithm>
#include <cmath>

string OrderByPhysicalOperator::param() const
{
  if (order_.empty()) {
    return "limit=" + std::to_string(limit_);
  }
  if (limit_ < 0) {
    return "full_sort";
  }
  return string(topk_mode_name(mode_)) + ", limit=" + std::to_string(limit_);
}

static int compare_key(const Value &a, const Value &b)
{
  if (a.attr_type() == AttrType::FLOATS && b.attr_type() == AttrType::FLOATS) {
    const float x = a.get_float();
    const float y = b.get_float();
    return std::isnan(x) || std::isnan(y) ? std::isnan(x) - std::isnan(y) : (x > y) - (x < y);
  }
  return a.compare(b);
}

bool OrderByPhysicalOperator::precedes(const Row &left, const Row &right) const
{
  for (size_t i = 0; i < order_.size(); ++i) {
    const int cmp = compare_key(left.keys[i], right.keys[i]);
    if (cmp != 0) {
      return order_[i].ascending ? cmp < 0 : cmp > 0;
    }
  }
  // The original stable sort keeps the earlier input row on a tie at the cutoff.
  return left.sequence < right.sequence;
}

// A replacement can only improve the old cutoff. Move slot indices, never tuple payloads.
void OrderByPhysicalOperator::repair_heap_root(vector<size_t> &heap) const
{
  const size_t replacement = heap.front();
  size_t parent = 0;
  while (parent < heap.size() / 2) {
    size_t worse = 2 * parent + 1;
    if (worse + 1 < heap.size() && precedes(rows_[heap[worse]], rows_[heap[worse + 1]])) {
      ++worse;
    }
    if (!precedes(rows_[replacement], rows_[heap[worse]])) {
      break;
    }
    heap[parent] = heap[worse];
    parent = worse;
  }
  heap[parent] = replacement;
}

RC OrderByPhysicalOperator::open_page_heap(TableScanPhysicalOperator &scan, Trx *trx)
{
  PageBoundsCache *cache = nullptr;
  PageBoundsCache::Snapshot snapshot;
  std::shared_ptr<PageBounds> building;
  int field_id = -1;
  if (mode_ == TopkMode::BOUND_HEAP && trx && trx->type() == TrxKit::VACUOUS) {
    cache = scan.table().page_bounds();
  }
  // Capture the epoch before opening the scan, which snapshots the allocated page count.
  if (cache) {
    field_id = static_cast<const FieldExpr &>(*order_.front().expression).field().meta()->field_id();
    snapshot = cache->lookup(field_id);
    if (snapshot.epoch != 0 && !snapshot.bounds) {
      building = std::make_shared<PageBounds>();
    }
  }

  RC rc = scan.open(trx);
  if (OB_FAIL(rc)) {
    return rc;
  }
  TopkStats stats{TopkMode::PAGE_HEAP, 0, 0, 0};
  rc = collect_pages(scan, snapshot.bounds.get(), building.get(), stats);
  if (snapshot.bounds) {
    // Release the final page before validating the snapshot. Never emit a partial ranking.
    RC close_rc = scan.close();
    if (OB_FAIL(close_rc)) {
      return close_rc;
    }
    if (!cache->current(snapshot.epoch)) {
      rows_.clear();
      stats = {TopkMode::PAGE_HEAP, 0, 0, 0};
      rc = scan.open(trx);
      if (OB_SUCC(rc)) {
        rc = collect_pages(scan, nullptr, nullptr, stats);
      }
    } else {
      stats.mode = TopkMode::BOUND_HEAP;
      stats.bounds_hit = true;
    }
  } else if (building && OB_SUCC(rc)) {
    building->sort_pages();
    if (cache->publish(field_id, snapshot.epoch, std::move(building))) {
      stats.mode = TopkMode::BOUND_HEAP;
    }
  }
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (Session *session = Session::current_session()) {
    session->record_topk_stats(stats.mode, stats.input_rows, stats.copied_rows, rows_.size(),
        stats.bounds_hit, stats.scanned_pages, stats.pruned_pages);
  }
  return RC::SUCCESS;
}

RC OrderByPhysicalOperator::collect_pages(
    TableScanPhysicalOperator &scan, const PageBounds *ranked, PageBounds *building, TopkStats &stats)
{
  const Table &table = scan.table();
  vector<const FieldMeta *> fields;
  for (const auto &key : order_) {
    fields.push_back(static_cast<const FieldExpr &>(*key.expression).field().meta());
  }
  RowTuple source;
  source.set_schema(&table, table.table_meta().field_metas(), scan.alias());
  const size_t k = static_cast<size_t>(limit_);
  const auto better = [this](size_t a, size_t b) { return precedes(rows_[a], rows_[b]); };
  vector<size_t> heap;
  vector<Value> keys;
  vector<Record> pending;
  vector<size_t> dirty;
  const bool ascending = order_.front().ascending;
  const auto first_on_next_page = [&]() -> RC {
    if (!ranked) {
      return scan.next();
    }
    const auto &pages = ascending ? ranked->minima : ranked->maxima;
    if (stats.scanned_pages == pages.size()) {
      return RC::RECORD_EOF;
    }
    const auto &best = pages[stats.scanned_pages];
    if (heap.size() == k) {
      const int cutoff = rows_[heap.front()].keys.front().get_int();
      // Equal leading keys can still win on a secondary column or the original scan order.
      if (ascending ? best.key > cutoff : best.key < cutoff) {
        stats.pruned_pages = pages.size() - stats.scanned_pages;
        return RC::RECORD_EOF;
      }
    }
    RC page_rc = scan.first_in_page(best.page);
    // A published entry describes a nonempty page. A racing write will trigger a full retry.
    return page_rc == RC::RECORD_EOF ? RC::INTERNAL : page_rc;
  };
  RC rc;
  while (OB_SUCC(rc = first_on_next_page())) {
    ++stats.scanned_pages;
    do {
      const Record &record = scan.current_record();
      const RID &rid = record.rid();
      const uint64_t sequence = (uint64_t(uint32_t(rid.page_num)) << 32) | uint32_t(rid.slot_num);
      ++stats.input_rows;
      const bool full = rows_.size() == k;
      bool admitted = !full;
      bool tied = full;
      keys.resize(fields.size());
      for (size_t i = 0; i < fields.size(); ++i) {
        rc = table.read_value_from_record(record.data(), *fields[i], keys[i]);
        if (OB_FAIL(rc)) {
          return rc;
        }
        if (building && i == 0) {
          building->observe(rid.page_num, keys.front().get_int());
        }
        if (!admitted) {
          const int cmp = compare_key(keys[i], rows_[heap.front()].keys[i]);
          if (cmp != 0) {
            tied = false;
            admitted = order_[i].ascending ? cmp < 0 : cmp > 0;
            if (!admitted) {
              break;
            }
          }
        }
      }
      // A best-first visit may encounter an earlier physical row after a later one.
      if (tied) {
        admitted = sequence < rows_[heap.front()].sequence;
      }
      if (!admitted) {
        continue;
      }
      const size_t slot = full ? heap.front() : rows_.size();
      if (!full) {
        rows_.emplace_back();
        pending.emplace_back(record);
        heap.push_back(slot);
        dirty.push_back(slot);
      } else {
        if (pending[slot].data() == nullptr) {
          dirty.push_back(slot);
        }
        pending[slot] = record;
      }
      rows_[slot].sequence = sequence;
      rows_[slot].keys.swap(keys);
      if (full) {
        repair_heap_root(heap);
      } else if (rows_.size() == k) {
        std::make_heap(heap.begin(), heap.end(), better);
      }
    } while (OB_SUCC(rc = scan.next_in_page()));
    if (rc != RC::RECORD_EOF) {
      return rc;
    }

    // The page is still read-latched. Each changed slot owns its final row before next() unpins it.
    for (size_t slot : dirty) {
      source.set_record(&pending[slot]);
      rows_[slot].tuple = ValueListTuple{};
      rc = ValueListTuple::make(source, rows_[slot].tuple);
      if (OB_FAIL(rc)) {
        return rc;
      }
      pending[slot].set_data(nullptr);
      ++stats.copied_rows;
    }
    dirty.clear();
  }
  if (rc != RC::RECORD_EOF) {
    return rc;
  }
  std::sort(rows_.begin(), rows_.end(), [this](const Row &a, const Row &b) { return precedes(a, b); });
  return RC::SUCCESS;
}

RC OrderByPhysicalOperator::open(Trx *trx)
{
  next_row_ = 0;
  rows_.clear();
  PhysicalOperator &child = *children_.front();
  if (limit_ > 0 && !order_.empty() && (mode_ == TopkMode::PAGE_HEAP || mode_ == TopkMode::BOUND_HEAP)) {
    return open_page_heap(static_cast<TableScanPhysicalOperator &>(child), trx);
  }
  RC rc = child.open(trx);
  if (OB_FAIL(rc) || order_.empty()) {
    return rc;
  }
  Session *session = Session::current_session();
  const TopkMode mode = limit_ < 0 ? TopkMode::FULL_SORT : mode_;
  if (limit_ == 0) {
    if (session) {
      session->record_topk_stats(mode, 0, 0, 0);
    }
    return RC::SUCCESS;
  }
  const auto better = [this](const Row &left, const Row &right) { return precedes(left, right); };
  uint64_t input_rows = 0;
  uint64_t copied_rows = 0;
  const bool bounded = mode != TopkMode::FULL_SORT;
  StableTopK top(rows_, bounded ? static_cast<size_t>(limit_) : 0, better);
  while (OB_SUCC(rc = child.next())) {
    const Tuple &tuple = *child.current_tuple();
    Row row;
    row.sequence = input_rows++;
    row.keys.reserve(order_.size());
    for (const auto &key : order_) {
      Value value;
      rc = key.expression->get_value(tuple, value);
      if (OB_FAIL(rc)) {
        return rc;
      }
      row.keys.emplace_back(std::move(value));
    }
    const bool admitted = !bounded || top.accepts(row);
    if (!admitted && mode == TopkMode::LAZY_HEAP) {
      rc = tuple.validate_skipped_materialization();
    } else {
      // Child operators reuse their current tuple. Own the payload before advancing.
      rc = ValueListTuple::make(tuple, row.tuple);
      ++copied_rows;
    }
    if (OB_FAIL(rc)) {
      return rc;
    }
    if (admitted) {
      if (bounded) {
        top.retain(std::move(row));
      } else {
        rows_.emplace_back(std::move(row));
      }
    }
  }
  if (rc != RC::RECORD_EOF) {
    return rc;
  }

  std::sort(rows_.begin(), rows_.end(), better);
  if (session) {
    session->record_topk_stats(mode, input_rows, copied_rows, rows_.size());
  }
  return RC::SUCCESS;
}

RC OrderByPhysicalOperator::next()
{
  if (limit_ >= 0 && next_row_ >= static_cast<size_t>(limit_)) {
    return RC::RECORD_EOF;
  }
  if (order_.empty()) {
    RC rc = children_.front()->next();
    if (OB_SUCC(rc)) {
      ++next_row_;
    }
    return rc;
  }
  if (next_row_ == rows_.size()) {
    return RC::RECORD_EOF;
  }
  ++next_row_;
  return RC::SUCCESS;
}

RC OrderByPhysicalOperator::close()
{
  rows_.clear();
  next_row_ = 0;
  return children_.front()->close();
}

Tuple *OrderByPhysicalOperator::current_tuple()
{
  return order_.empty() ? children_.front()->current_tuple() : &rows_[next_row_ - 1].tuple;
}
