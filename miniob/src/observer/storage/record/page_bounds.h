#pragma once

#include "common/types.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

// Both directions use the same observed page ranges. Only nonempty pages have entries.
struct PageBounds
{
  struct Entry
  {
    PageNum page;
    int     key;
  };

  std::vector<Entry> minima;
  std::vector<Entry> maxima;

  void observe(PageNum page, int value)
  {
    if (minima.empty() || minima.back().page != page) {
      minima.push_back({page, value});
      maxima.push_back({page, value});
      return;
    }
    minima.back().key = std::min(minima.back().key, value);
    maxima.back().key = std::max(maxima.back().key, value);
  }

  void sort_pages()
  {
    std::sort(minima.begin(), minima.end(), [](const Entry &a, const Entry &b) {
      return a.key != b.key ? a.key < b.key : a.page < b.page;
    });
    std::sort(maxima.begin(), maxima.end(), [](const Entry &a, const Entry &b) {
      return a.key != b.key ? a.key > b.key : a.page < b.page;
    });
  }
};

// One cache per heap table. Metadata locks are never held while waiting for page latches.
class PageBoundsCache
{
public:
  struct Snapshot
  {
    uint64_t epoch = 0;
    std::shared_ptr<const PageBounds> bounds;
  };

  Snapshot lookup(int field)
  {
    std::lock_guard lock(mutex_);
    if (writers_ != 0) {
      return {};
    }
    auto it = columns_.find(field);
    return {epoch_, it == columns_.end() ? nullptr : it->second};
  }

  bool current(uint64_t epoch)
  {
    std::lock_guard lock(mutex_);
    return epoch == epoch_ && writers_ == 0;
  }

  bool publish(int field, uint64_t epoch, std::shared_ptr<const PageBounds> bounds)
  {
    std::lock_guard lock(mutex_);
    if (epoch != epoch_ || writers_ != 0) {
      return false;
    }
    columns_.try_emplace(field, std::move(bounds));
    return true;
  }

  // Invalidate before mutating a page and exclude concurrent builders until the last writer exits.
  class WriteGuard
  {
  public:
    explicit WriteGuard(PageBoundsCache &cache) : cache_(cache)
    {
      std::lock_guard lock(cache_.mutex_);
      ++cache_.epoch_;
      ++cache_.writers_;
      cache_.columns_.clear();
    }
    ~WriteGuard()
    {
      std::lock_guard lock(cache_.mutex_);
      --cache_.writers_;
    }
    WriteGuard(const WriteGuard &) = delete;
    WriteGuard &operator=(const WriteGuard &) = delete;
  private:
    PageBoundsCache &cache_;
  };

private:
  std::mutex mutex_;
  uint64_t epoch_ = 1;
  size_t writers_ = 0;
  std::unordered_map<int, std::shared_ptr<const PageBounds>> columns_;
};
