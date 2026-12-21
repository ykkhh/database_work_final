#include "common/type/date_type.h"

#include <charconv>
#include <chrono>
#include <cstdio>
#include <string_view>

#include "common/value.h"

namespace {
bool parse_part(std::string_view part, size_t max_length, int &number)
{
  if (part.empty() || part.size() > max_length) {
    return false;
  }
  const char *end = part.data() + part.size();
  const auto result = std::from_chars(part.data(), end, number);
  return result.ec == std::errc() && result.ptr == end && number > 0;
}
}  // namespace

int DateType::compare(const Value &left, const Value &right) const
{
  if (left.attr_type() != AttrType::DATES || right.attr_type() != AttrType::DATES) {
    return INT32_MAX;
  }
  const int32_t a = left.get_date();
  const int32_t b = right.get_date();
  return (a > b) - (a < b);
}

RC DateType::set_value_from_str(Value &value, const string &data) const
{
  const std::string_view text(data);
  const size_t first = text.find('-');
  if (first == text.npos) {
    return RC::INVALID_ARGUMENT;
  }
  const size_t second = text.find('-', first + 1);
  if (second == text.npos) {
    return RC::INVALID_ARGUMENT;
  }

  int year = 0;
  int month = 0;
  int day = 0;
  if (!parse_part(text.substr(0, first), 4, year) ||
      !parse_part(text.substr(first + 1, second - first - 1), 2, month) ||
      !parse_part(text.substr(second + 1), 2, day)) {
    return RC::INVALID_ARGUMENT;
  }

  const std::chrono::year_month_day date{
      std::chrono::year(year), std::chrono::month(month), std::chrono::day(day)};
  if (!date.ok()) {
    return RC::INVALID_ARGUMENT;
  }

  // 按年月日编码，使整数比较顺序与日期先后顺序一致。
  value.set_date(year * 10000 + month * 100 + day);
  return RC::SUCCESS;
}

RC DateType::to_string(const Value &value, string &result) const
{
  const int32_t date = value.get_date();
  char display[32];
  snprintf(display, sizeof(display), "%04d-%02d-%02d", date / 10000, (date / 100) % 100, date % 100);
  result = display;
  return RC::SUCCESS;
}
