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
// Created by Wangyunlai.wyl on 2021/5/18.
//

#include "storage/index/index_meta.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "storage/field/field_meta.h"
#include "storage/table/table_meta.h"
#include "json/json.h"

const static Json::StaticString FIELD_NAME("name");
const static Json::StaticString FIELD_FIELD_NAME("field_name");
const static Json::StaticString FIELD_FIELDS("fields");
const static Json::StaticString FIELD_UNIQUE("unique");

RC IndexMeta::init(const char *name, const FieldMeta &field)
{
  return init(name, {field.name()}, false);
}

RC IndexMeta::init(const char *name, vector<string> fields, bool unique)
{
  if (common::is_blank(name) || fields.empty()) {
    return RC::INVALID_ARGUMENT;
  }

  name_ = name;
  fields_ = std::move(fields);
  unique_ = unique;
  return RC::SUCCESS;
}

void IndexMeta::to_json(Json::Value &json_value) const
{
  json_value[FIELD_NAME] = name_;
  json_value[FIELD_FIELD_NAME] = fields_.front();
  json_value[FIELD_UNIQUE] = unique_;
  Json::Value &fields = json_value[FIELD_FIELDS];
  fields = Json::Value(Json::arrayValue);
  for (const string &name : fields_) {
    fields.append(name);
  }
}

RC IndexMeta::from_json(const TableMeta &table, const Json::Value &json_value, IndexMeta &index)
{
  const auto &name = json_value[FIELD_NAME];
  const auto &fields = json_value[FIELD_FIELDS];
  const auto &unique = json_value[FIELD_UNIQUE];
  if (!name.isString() || (!unique.isNull() && !unique.isBool())) {
    return RC::INTERNAL;
  }

  vector<string> names;
  if (fields.isNull()) {
    // 兼容旧的单列索引元数据。
    const auto &field = json_value[FIELD_FIELD_NAME];
    if (!field.isString()) {
      return RC::INTERNAL;
    }
    names.push_back(field.asString());
  } else {
    if (!fields.isArray()) {
      return RC::INTERNAL;
    }
    for (const auto &field : fields) {
      if (!field.isString()) {
        return RC::INTERNAL;
      }
      names.push_back(field.asString());
    }
  }

  for (const string &column : names) {
    if (table.field(column.c_str()) == nullptr) {
      return RC::SCHEMA_FIELD_MISSING;
    }
  }
  return index.init(name.asCString(), std::move(names), unique.isBool() && unique.asBool());
}

const char *IndexMeta::name() const { return name_.c_str(); }

const char *IndexMeta::field() const { return fields_.front().c_str(); }

void IndexMeta::desc(ostream &os) const
{
  os << "index name=" << name_ << ", fields=";
  for (const string &field : fields_) {
    os << ' ' << field;
  }
}
