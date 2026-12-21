const queries = 8

export const DATACHAT_LIMITS = Object.freeze({
  queries,
  tool_rounds: queries + 1,
  history_turns: 4,
  history_queries_per_turn: queries,
  preview_rows: 10,
  preview_columns: 12,
  preview_bytes: 4096,
})
