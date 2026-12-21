#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "common/sys/rc.h"

constexpr std::size_t SEMANTIC_MAX_RULE_BYTES = 1024;
constexpr std::size_t SEMANTIC_MAX_TEXT_BYTES = 4096;
constexpr std::size_t SEMANTIC_MAX_BATCH_ROWS = 16;
constexpr uint64_t SEMANTIC_MAX_BATCH_OUTPUT_TOKENS = 512;

struct SemanticInput
{
  uint32_t    id;
  std::string text;
};

struct SemanticVerdict
{
  uint32_t id;
  bool     matched;
};

struct SemanticUsage
{
  bool     known         = false;
  uint64_t input_tokens  = 0;
  uint64_t output_tokens = 0;
};

struct SemanticBatchResult
{
  std::vector<SemanticVerdict> verdicts;
  SemanticUsage                usage;
  uint64_t                     charged_output_tokens = 0;
};

// Use the identity from this call in the per-statement cache and all subsequent batches.
RC semantic_model_namespace(std::string &identity);

// Results are presented in input order. An unknown usage count is charged at the requested cap.
RC semantic_classify_batch(const std::string &identity, const std::string &rule,
    const std::vector<SemanticInput> &rows, uint64_t max_output_tokens, SemanticBatchResult &result);
