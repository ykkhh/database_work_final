export const shopSource = Object.freeze({
  table: 'orders',
  id: 'id',
  city: 'city',
  amountCents: 'total_amount_cents',
  comment: 'review_text',
})

export const shopTextFields = ['review_text', 'customer_message', 'service_reply', 'city', 'order_no']

export const fulfillmentSource = Object.freeze({
  table: 'studio_fulfillment_reviews',
  id: 'order_id',
  city: 'city',
  amountCents: 'amount_cents',
  comment: 'review_text',
})

const identifier = /^[A-Za-z_][A-Za-z_0-9]{0,62}$/

function invalid(message) {
  throw Object.assign(new Error(message), { status: 400 })
}

// MiniOB accepts either quote delimiter, but its lexer has no escape syntax.
export function quoteMiniobText(value) {
  if (!value.includes("'")) return "'" + value + "'"
  if (!value.includes('"')) return '"' + value + '"'
  invalid('这版 MiniOB 的字符串只能含一种英文引号，请将其中一种换成中文引号。')
}

export function prepareSemanticQuery({ rule, minAmount = 500, budgetTokens = 8192, source = fulfillmentSource }) {
  if (typeof rule !== 'string' || !rule.trim() || rule.trim().length > 400 || /[\u0000-\u001f\u007f]/.test(rule.trim())) {
    invalid('请输入 1 至 400 个字符的单行判断口径。')
  }
  if (new TextEncoder().encode(rule.trim()).length > 1024) invalid('判断口径的 UTF-8 文本超过内核的 1024 字节上限。')
  const amount = String(minAmount)
  if (!/^\d{1,8}(?:\.\d{1,2})?$/.test(amount)) invalid('最低订单金额须为非负数，最多保留两位小数。')
  const [whole, fraction = ''] = amount.split('.')
  const minCents = Number(whole) * 100 + Number(fraction.padEnd(2, '0'))
  if (minCents > 2147483647) invalid('金额超过当前数据库整型分值范围。')
  if (!Number.isSafeInteger(budgetTokens) || budgetTokens < 0 || budgetTokens > 1000000) {
    invalid('输出 token 预算须为 0 至 1000000 的整数。')
  }
  if (!source || typeof source !== 'object') invalid('请选择订单数据源。')
  const fields = {}
  for (const key of Object.keys(fulfillmentSource)) {
    if (typeof source[key] !== 'string' || !identifier.test(source[key])) invalid('数据源中的表名或字段名无效。')
    fields[key] = source[key]
  }
  const { table, id, city, amountCents, comment } = fields
  if (new Set([id, city, amountCents, comment].map(x => x.toLowerCase())).size !== 4) {
    invalid('订单号、城市、金额和评价须映射到四个不同的字段。')
  }
  const trimmed = rule.trim()
  const predicate = `SEMANTIC_MATCH(${comment}, ${quoteMiniobText(trimmed)})`
  const ordinary = `${amountCents} > ${minCents}`
  const prefix = `SELECT ${id}, ${city}, ${amountCents}, ${comment}\nFROM ${table}\nWHERE `
  const sql = `${prefix}${ordinary}\n  AND ${predicate}\nORDER BY ${id};`
  const reversedSql = `${prefix}${predicate}\n  AND ${ordinary}\nORDER BY ${id};`
  return { sql, reversedSql, budgetSql: `SET semantic_budget_tokens = ${budgetTokens};`, source: fields, minCents, budgetTokens, rule: trimmed }
}

export function fieldRuleText(item) {
  const parts = [item.rule.trim()]
  if (item.positiveExample?.trim()) parts.push('应命中的正例：' + item.positiveExample.trim())
  if (item.negativeExample?.trim()) parts.push('应排除的反例：' + item.negativeExample.trim())
  return parts.join('。')
}
