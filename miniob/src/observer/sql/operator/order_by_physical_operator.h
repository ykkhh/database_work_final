#pragma once

#include "sql/operator/physical_operator.h"

enum class TopkMode;
class TableScanPhysicalOperator;
struct PageBounds;
struct TopkStats;

class OrderByPhysicalOperator : public PhysicalOperator
{
public:
  OrderByPhysicalOperator(vector<OrderBySqlNode> order, int limit, TopkMode mode)
      : order_(std::move(order)), limit_(limit), mode_(mode)
  {}

  PhysicalOperatorType type() const override { return PhysicalOperatorType::ORDER_BY; }
  OpType get_op_type() const override { return OpType::ORDERBY; }
  string param() const override;
  RC open(Trx *trx) override;
  RC next() override;
  RC close() override;
  Tuple *current_tuple() override;

private:
  struct Row
  {
    ValueListTuple tuple;
    vector<Value> keys;
    uint64_t sequence;
  };

  bool precedes(const Row &left, const Row &right) const;
  RC open_page_heap(TableScanPhysicalOperator &scan, Trx *trx);
  RC collect_pages(TableScanPhysicalOperator &scan, const PageBounds *ranked, PageBounds *building, TopkStats &stats);
  void repair_heap_root(vector<size_t> &heap) const;
  vector<OrderBySqlNode> order_;
  int limit_;
  TopkMode mode_;
  vector<Row> rows_;
  size_t next_row_ = 0;
};
