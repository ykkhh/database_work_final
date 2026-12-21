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
// Created by WangYunlai on 2024/05/29.
//

#pragma once

#include "sql/operator/sampled_group_index.h"
#include "sql/operator/group_by_physical_operator.h"
#include "sql/expr/composite_tuple.h"

/**
 * @brief Group By Hash 方式物理算子
 * @ingroup PhysicalOperator
 * @details 通过 hash 的方式进行 group by 操作。当聚合函数存在 group by
 * 小分组数使用顺序查找。分组增长后，按样本碰撞数选择一个整数或日期列分桶。
 */
class HashGroupByPhysicalOperator : public GroupByPhysicalOperator
{
public:
  HashGroupByPhysicalOperator(vector<unique_ptr<Expression>> &&group_by_exprs, vector<Expression *> &&expressions);

  virtual ~HashGroupByPhysicalOperator() = default;

  PhysicalOperatorType type() const override { return PhysicalOperatorType::HASH_GROUP_BY; }
  OpType               get_op_type() const override { return OpType::HASHGROUPBY; }

  RC open(Trx *trx) override;
  RC next() override;
  RC close() override;

  Tuple *current_tuple() override;

private:
  using AggregatorList = GroupByPhysicalOperator::AggregatorList;
  using GroupValueType = GroupByPhysicalOperator::GroupValueType;
  /// 聚合出来的一组数据
  using GroupType = tuple<ValueListTuple, GroupValueType>;

private:
  RC find_group(const Tuple &child_tuple, GroupType *&found_group);

private:
  vector<unique_ptr<Expression>> group_by_exprs_;

  /// 一组一条数据
  /// pair的first是group by 的值列表，second是计算出来的表达式值列表
  vector<GroupType> groups_;
  SampledGroupIndex group_index_;

  vector<GroupType>::iterator current_group_;
  bool                        first_emited_ = false;  /// 第一条数据是否已经输出
};
