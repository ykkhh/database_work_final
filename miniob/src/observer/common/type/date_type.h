#pragma once

#include "common/type/data_type.h"

class DateType : public DataType
{
public:
  DateType() : DataType(AttrType::DATES) {}

  int compare(const Value &left, const Value &right) const override;
  RC set_value_from_str(Value &value, const string &data) const override;
  RC to_string(const Value &value, string &result) const override;
};
