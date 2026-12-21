// Standalone differential experiment using the same selection and bucket code as observer.
#include "../src/observer/sql/operator/stable_top_k.h"
#include "../src/observer/sql/operator/sampled_group_index.h"

#include <array>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>

struct Row {
  int first, second;
  size_t sequence;
  std::string payload;
};

// These differential checks also run when only a cross compiler is available.
constexpr bool check_prefix(size_t k, unsigned shape)
{
  using Entry = std::pair<int,int>;
  std::vector<Entry> all, rows;
  auto before = [](Entry a, Entry b) { return a < b; };
  StableTopK top(rows, k, before);
  size_t copies = 0;
  for (int i = 0; i < 64; ++i) {
    int key = shape == 0 ? i : shape == 1 ? -i : shape == 2 ? 1 : (i * 17) % 13;
    Entry row{key, i};
    all.push_back(row);
    if (top.accepts(row)) { top.retain(row); ++copies; }
  }
  std::sort(all.begin(), all.end(), before);
  std::sort(rows.begin(), rows.end(), before);
  all.resize(std::min(k, all.size()));
  return all == rows && ((shape != 0 && shape != 2) || copies == rows.size());
}
constexpr bool check_limits(unsigned shape)
{
  for (size_t k : {0,1,7,63,64,80})
    if (!check_prefix(k,shape)) return false;
  return true;
}
static_assert(check_limits(0));
static_assert(check_limits(1));
static_assert(check_limits(2));
static_assert(check_limits(3));
static_assert(SampledGroupIndex::least_collision_column(3, [](size_t i, size_t col, int64_t &key) {
  key = col == 0 ? i % 2 : i;
  return col != 1; // the most selective eligible key is column 2
}) == 2);
static_assert(SampledGroupIndex::least_collision_column(2, [](size_t, size_t, int64_t &key) {
  key = 0; return true;
}) == -1);
static_assert(SampledGroupIndex::least_collision_column(2, [](size_t i, size_t col, int64_t &key) {
  key = i; return col == 0 && i != 15;
}) == -1);

void check(bool condition)
{
  if (!condition) throw std::runtime_error("result differs from full-scan reference");
}

void test_top(const std::string &shape, size_t k, bool descending, bool show)
{
  constexpr size_t n = 8192;
  std::vector<Row> input;
  std::mt19937 rng(917);
  for (size_t i = 0; i < n; ++i) {
    const int a = shape == "ordered" ? int(i) : shape == "reverse" ? int(n-i) : shape == "ties" ? 1 : int(rng()%1100);
    const int b = shape == "random" ? int(rng()%11) : 0;
    input.push_back({a, b, i, std::string(256, char('a'+i%26))});
  }
  auto by_keys = [descending](const Row &a, const Row &b) {
    if (a.first != b.first) return descending ? a.first > b.first : a.first < b.first;
    return a.second > b.second;
  };
  auto expected = input;
  std::stable_sort(expected.begin(), expected.end(), by_keys);
  auto before = [&](const Row &a, const Row &b) {
    return by_keys(a,b) || (!by_keys(b,a) && a.sequence < b.sequence);
  };
  std::vector<Row> retained;
  StableTopK top(retained, k, before);
  size_t copies = 0, peak = 0;
  for (const auto &row : input) {
    if (top.accepts(row)) {
      top.retain(row);
      ++copies;
      peak = std::max(peak, retained.size());
    }
  }
  std::sort(retained.begin(),retained.end(),before);
  check(retained.size() == std::min(n,k));
  for (size_t i = 0; i < retained.size(); ++i)
    check(retained[i].sequence == expected[i].sequence && retained[i].payload == expected[i].payload);
  if (show) std::cout << "top-k " << shape << ": baseline copies=" << n << ", copies=" << copies << ", retained=" << peak << "\n";
}

using Key = std::array<int64_t,2>;
struct Group { Key key; int sum; bool operator==(const Group &) const = default; };

std::vector<Group> aggregate(const std::vector<Key> &input, bool use_index, bool comparable, size_t &comparisons)
{
  std::vector<Group> groups;
  SampledGroupIndex index;
  for (auto key : input) {
    auto *bucket = index.column() < 0 ? nullptr : &index.bucket(key[index.column()]);
    const size_t size = bucket ? bucket->size() : groups.size();
    size_t i = 0;
    for (; i < size; ++i) {
      auto &group = groups[bucket ? (*bucket)[i] : i];
      ++comparisons;
      if (group.key == key) { ++group.sum; break; }
    }
    if (i == size) {
      groups.push_back({key,1});
      if (bucket) bucket->push_back(groups.size()-1);
      if (use_index && groups.size() == SampledGroupIndex::sample_size)
        index.select(2,[&](size_t row,size_t column,int64_t &v){ v=groups[row].key[column]; return comparable; });
    }
  }
  return groups;
}

int main()
{
  for (const std::string shape : {"ordered","reverse","ties","random"})
    for (bool desc : {false,true})
      for (size_t k : {0,1,10,37,8192,10000})
        test_top(shape,k,desc,k==10 && !desc);
  for (const std::string shape : {"few","skew","many","late-skew","fallback"}) {
    std::mt19937 rng(816);
    std::vector<Key> input;
    for (size_t i=0; i<8192; ++i) {
      const int64_t first = shape == "few" ? i%2 : shape == "late-skew" && i>15 ? i%512 : i%4;
      const int64_t second = shape == "few" ? 3 : shape == "late-skew" && i>15 ? 1 :
        shape == "skew" && i%10 ? INT64_MIN : int64_t(rng()%512);
      input.push_back({first,second});
    }
    size_t plain=0, indexed=0;
    auto expected = aggregate(input,false,false,plain);
    auto actual = aggregate(input,true,shape!="fallback",indexed);
    check(actual==expected);
    std::cout << "group " << shape << ": groups=" << actual.size() << ", baseline comparisons=" << plain
              << ", comparisons=" << indexed << "\n";
  }
  std::cout << "PASS 48 top-k and 5 GROUP BY differential cases\n";
}
