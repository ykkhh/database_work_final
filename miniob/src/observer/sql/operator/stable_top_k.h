#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

// The comparator includes the input position as its final tie-breaker.
// The caller can discard rejected candidates before copying their payload.
template <class Row, class Before>
class StableTopK
{
public:
  constexpr StableTopK(std::vector<Row> &rows, size_t limit, Before before)
      : rows_(rows), limit_(limit), before_(before) {}

  constexpr bool accepts(const Row &row) const
  {
    return rows_.size() < limit_ || (limit_ > 0 && before_(row, rows_[worst_]));
  }

  constexpr void retain(Row row)
  {
    if (rows_.size() < limit_) {
      if (!rows_.empty() && before_(rows_[worst_], row)) worst_ = rows_.size();
      rows_.emplace_back(std::move(row));
      return;
    }
    // Tied or already ordered input can finish without ever building a heap.
    if (!heap_) {
      std::make_heap(rows_.begin(), rows_.end(), before_);
      heap_ = true;
      worst_ = 0;
    }
    std::pop_heap(rows_.begin(), rows_.end(), before_);
    rows_.back() = std::move(row);
    std::push_heap(rows_.begin(), rows_.end(), before_);
  }

private:
  std::vector<Row> &rows_;
  size_t limit_;
  Before before_;
  size_t worst_ = 0;
  bool heap_ = false;
};
