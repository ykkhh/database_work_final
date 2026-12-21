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
// Created by Wangyunlai on 2021/5/12.
//

#pragma once

#include <cstdint>
#include <optional>
#include "common/types.h"
#include "sql/semantic/semantic_stats.h"
#include "common/sys/rc.h"
#include "common/lang/string.h"
#include "common/lang/memory.h"

class Trx;
class Db;
class SessionEvent;

enum class TopkMode { FULL_SORT, EAGER_HEAP, LAZY_HEAP, PAGE_HEAP, BOUND_HEAP };
const char *topk_mode_name(TopkMode mode);

struct TopkStats
{
  TopkMode mode;
  uint64_t input_rows;
  uint64_t copied_rows;
  uint64_t peak_retained_rows;
  bool bounds_hit = false;
  uint64_t scanned_pages = 0;
  uint64_t pruned_pages = 0;
};


/**
 * @brief 表示会话
 * @details 当前一个连接一个会话，没有做特殊的会话管理，这也简化了会话处理
 */
class Session
{
public:
  /**
   * @brief 获取默认的会话数据，新生成的会话都基于默认会话设置参数
   * @note 当前并没有会话参数
   */
  static Session &default_session();

public:
  Session() = default;
  ~Session();

  Session(const Session &other);
  void operator=(Session &) = delete;

  const char *get_current_db_name() const;
  Db         *get_current_db() const;

  /**
   * @brief 设置当前会话关联的数据库
   *
   * @param dbname 数据库名字
   */
  RC set_current_db(const string &dbname);
  void clear_current_db();

  /**
   * @brief 设置当前事务为多语句模式，需要明确的指出提交或回滚
   */
  void set_trx_multi_operation_mode(bool multi_operation_mode);

  /**
   * @brief 当前事务是否为多语句模式
   */
  bool is_trx_multi_operation_mode() const;

  /**
   * @brief 当前会话关联的事务
   *
   */
  Trx *current_trx();

  void destroy_trx();

  /**
   * @brief 设置当前正在处理的请求
   */
  void set_current_request(SessionEvent *request);

  /**
   * @brief 获取当前正在处理的请求
   */
  SessionEvent *current_request() const;

  SemanticStats &semantic_stats() { return semantic_stats_; }
  int semantic_budget_tokens() const { return semantic_budget_tokens_; }
  void set_semantic_budget_tokens(int n) { semantic_budget_tokens_ = n; }
  int semantic_budget_rows() const { return semantic_budget_rows_; }
  void set_semantic_budget_rows(int n) { semantic_budget_rows_ = n; }
  int semantic_budget_calls() const { return semantic_budget_calls_; }
  void set_semantic_budget_calls(int n) { semantic_budget_calls_ = n; }
  const string &semantic_plan_order() const { return semantic_plan_order_; }
  void set_semantic_plan_order(string value) { semantic_plan_order_ = std::move(value); }
  const string &semantic_cache() const { return semantic_cache_; }
  void set_semantic_cache(string value) { semantic_cache_ = std::move(value); }
  int semantic_batch_size() const { return semantic_batch_size_; }
  void set_semantic_batch_size(int value) { semantic_batch_size_ = value; }
  int semantic_risk_weight() const { return semantic_risk_weight_; }
  void set_semantic_risk_weight(int value) { semantic_risk_weight_ = value; }

  void set_sql_debug(bool sql_debug) { sql_debug_ = sql_debug; }
  bool sql_debug_on() const { return sql_debug_; }

  TopkMode topk_mode() const { return topk_mode_; }
  void     set_topk_mode(TopkMode mode) { topk_mode_ = mode; }
  const std::optional<TopkStats> &topk_stats() const { return topk_stats_; }
  void record_topk_stats(TopkMode mode, uint64_t input_rows, uint64_t copied_rows, uint64_t peak_retained_rows,
      bool bounds_hit = false, uint64_t scanned_pages = 0, uint64_t pruned_pages = 0)
  {
    topk_stats_ = TopkStats{mode, input_rows, copied_rows, peak_retained_rows, bounds_hit, scanned_pages, pruned_pages};
  }

  void set_hash_join(bool hash_join) { hash_join_ = hash_join; }
  bool hash_join_on() const { return hash_join_; }

  void set_use_cascade(bool use_cascade) { use_cascade_ = use_cascade; }
  bool use_cascade() const { return use_cascade_; }

  void          set_execution_mode(const ExecutionMode mode) { execution_mode_ = mode; }
  ExecutionMode get_execution_mode() const { return execution_mode_; }

  bool used_chunk_mode() { return used_chunk_mode_; }

  void set_used_chunk_mode(bool used_chunk_mode) { used_chunk_mode_ = used_chunk_mode; }

  /**
   * @brief 将指定会话设置到线程变量中
   *
   */
  static void set_current_session(Session *session);

  /**
   * @brief 获取当前的会话
   * @details 当前某个请求开始时，会将会话设置到线程变量中，在整个请求处理过程中不会改变
   */
  static Session *current_session();

private:
  SemanticStats semantic_stats_;
  int semantic_budget_tokens_ = 4096;
  int semantic_budget_rows_ = -1, semantic_budget_calls_ = -1; // -1 inherits administrative environment limits.
  string semantic_plan_order_ = "auto", semantic_cache_ = "auto";
  int semantic_batch_size_ = 0, semantic_risk_weight_ = 1;
  shared_ptr<Db> db_;
  Trx          *trx_             = nullptr;
  SessionEvent *current_request_ = nullptr;  ///< 当前正在处理的请求

  bool trx_multi_operation_mode_ = false;  ///< 当前事务的模式，是否多语句模式. 单语句模式自动提交

  bool sql_debug_   = false;  ///< 是否输出SQL调试信息
  bool hash_join_   = false;  ///< 是否使用hash join
  bool use_cascade_ = false;  ///< 是否使用 cascade 优化器

  // 是否使用了 `chunk_iterator` 模式。 只有在设置了 `chunk_iterator`
  // 并且可以生成相关物理执行计划时才会使用 `chunk_iterator` 模式。
  bool used_chunk_mode_ = false;

  TopkMode topk_mode_ = TopkMode::PAGE_HEAP;
  std::optional<TopkStats> topk_stats_;
  ExecutionMode execution_mode_ = ExecutionMode::TUPLE_ITERATOR;
};
