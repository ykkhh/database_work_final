#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <unordered_map>
#include <vector>

// Row IDs always refer to the original insertion-ordered group array.
class SampledGroupIndex
{
public:
  static constexpr size_t sample_size = 16;

  template <class ReadKey>
  static constexpr int least_collision_column(size_t columns, ReadKey read_key)
  {
    size_t best_cost = sample_size * sample_size;
    int best = -1;
    for (size_t col = 0; col < columns; ++col) {
      std::array<int64_t, sample_size> keys{};
      size_t cost = 0;
      for (size_t i = 0; i < sample_size; ++i) {
        if (!read_key(i, col, keys[i])) {
          cost = best_cost;
          break;
        }
        // Incremental sum of squared bucket sizes.
        ++cost;
        for (size_t j = 0; j < i; ++j)
          if (keys[i] == keys[j]) cost += 2;
      }
      if (cost < best_cost) {
        best_cost = cost;
        best = static_cast<int>(col);
      }
    }
    return best;
  }

  template <class ReadKey>
  void select(size_t columns, ReadKey read_key)
  {
    column_ = least_collision_column(columns, read_key);
    if (column_ < 0) return;
    for (size_t i = 0; i < sample_size; ++i) {
      int64_t key;
      if (!read_key(i, column_, key)) { clear(); return; }
      buckets_[key].push_back(i);
    }
  }

  int column() const { return column_; }
  std::vector<size_t> &bucket(int64_t key) { return buckets_[key]; }
  void clear() { column_ = -1; buckets_.clear(); }

private:
  using Buckets = std::unordered_map<int64_t, std::vector<size_t>>;
  int column_ = -1;
  Buckets buckets_;
};
