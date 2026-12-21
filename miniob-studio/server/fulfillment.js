import { readFile } from 'node:fs/promises'
import { performance } from 'node:perf_hooks'
import { fulfillmentSource, prepareSemanticQuery, quoteMiniobText } from '../shared/semantic-query.js'

const sample = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
const sampleLoads = new Map()

function problem(message, status = 422) {
  return Object.assign(new Error(message), { status })
}

function queryFailure(result) {
  const code = result.error.match(/^[A-Z][A-Z_]+\b/)?.[0]
  const message = {
    SEMANTIC_BUDGET_EXCEEDED: '本次语义查询已达到输出 token、行数或调用次数上限。请缩小订单范围，或调整相应预算。',
    SEMANTIC_PROVIDER_ERROR: '模型桥未能返回可核对的判定。请检查桥的端口、服务端密钥和供应商连接。',
    SEMANTIC_TEXT_TOO_LONG: '候选评价超出模型桥支持的文本长度，请缩小数据范围或使用较短的评价字段。',
    SQL_SYNTAX: `当前实例未接受工作台生成的 SQL。请确认运行的是本分支的 observer。 ${result.error}`,
  }[code] || result.error
  const error = problem(message)
  error.diagnostic = result.diagnostic || { source: 'miniob', code }
  return error
}

function checkResult(result) {
  if (!result) throw problem('MiniOB 未返回完整的查询结果。')
  if (result.error) throw queryFailure(result)
  if (result.truncated) throw problem('结果超过工作台的显示上限，请缩小金额范围后重试。')
  return result
}

function numberFromSql(raw, label) {
  if (!/^\d+$/.test(String(raw)) || !Number.isSafeInteger(Number(raw))) {
    throw problem(`MiniOB 返回的${label}无效。`)
  }
  return Number(raw)
}

function validateOrderTable(result, source) {
  const rows = checkResult(result).rows
  const fields = new Map(rows.map(([name, type]) => [name, type]))
  const keys = rows.filter(row => String(row[4]).split(/,\s*/).includes('PK'))
  if (rows.some(row => row[6] !== 'TABLE') || keys.length !== 1 || keys[0][0] !== source.id) {
    throw problem('请选择基础表，并将订单号映射到该表的单列主键。每张订单应占一行。')
  }
  if (!fields.has(source.id) || fields.get(source.amountCents) !== 'ints' ||
      !['chars', 'texts'].includes(fields.get(source.comment)) || !['chars', 'texts'].includes(fields.get(source.city))) {
    throw problem('请核对映射字段。金额须为整型分值，城市和评价须为文本。')
  }
}

export function readSemanticStats(result) {
  const { columns, rows } = checkResult(result)
  if (rows.length !== 1) throw problem('当前连接没有返回语义查询统计。')
  const raw = Object.fromEntries(columns.map((name, index) => [String(name).toLowerCase(), rows[0][index]]))
  const stats = { status: raw.status, model: raw.model || null }
  for (const [key, column] of Object.entries({
    candidates: 'candidates', matched: 'matched', cacheHits: 'cache_hits', dedupHits: 'dedup_hits',
    nullRows: 'null_rows', providerRows: 'provider_rows', providerCalls: 'provider_calls', batchSize: 'batch_size',
    budgetTokens: 'token_budget', chargedOutputTokens: 'charged_output_tokens',
  })) stats[key] = numberFromSql(raw[column], column)
  stats.usageKnown = ['1', 'true', 'yes'].includes(String(raw.usage_known).toLowerCase())
  for (const [key, column] of Object.entries({ inputTokens: 'input_tokens', outputTokens: 'output_tokens', tokens: 'tokens' })) {
    stats[key] = stats.usageKnown ? numberFromSql(raw[column], column) : null
  }
  for (const [key, column] of Object.entries({ optimizer: 'optimizer', planOrder: 'plan_order', cachePolicy: 'cache_policy', feedbackSource: 'feedback_source' })) {
    if (raw[column] != null) stats[key] = String(raw[column])
  }
  for (const [key, column] of Object.entries({ sqlInputRows: 'sql_input_rows', sqlOutputRows: 'sql_output_rows',
    semanticMatches: 'semantic_matches', emittedRows: 'emitted_rows', feedbackSamples: 'feedback_samples', candidatePlans: 'candidate_plans' })) {
    if (raw[column] != null) stats[key] = numberFromSql(raw[column], column)
  }
  for (const [key, column] of Object.entries({ estimatedCost: 'estimated_cost', riskPenalty: 'risk_penalty', providerElapsedMs: 'provider_elapsed_ms' })) {
    if (raw[column] != null) {
      const value = Number(raw[column])
      if (!Number.isFinite(value) || value < 0) throw problem(`MiniOB 返回的 ${column} 无效。`)
      stats[key] = value
    }
  }
  return stats
}

function comparisonEstimate(totalRows, budgetTokens) {
  return { coldRuns: 3, cacheRuns: 1, maxProviderCalls: 64, maxProviderRows: 64,
    maxOutputTokens: 4 * budgetTokens, maxSourceRows: 16,
    available: totalRows <= 16,
    description: '每轮硬限 16 个模型提交行、16 次调用。输出预算按每轮单独限制，不是总 token 或费用上限。对照限 16 行静态小样本，每轮核对源表内容；默认事务不保证并发快照。' }
}

export async function fulfillmentQuery(args, runBatch, runModel) {
  const prepared = prepareSemanticQuery(args)
  const { sql, source, budgetSql, minCents, budgetTokens } = prepared
  const { table, amountCents } = source
  const started = performance.now()
  const description = await runBatch([`DESC ${table} FULL;`])
  if (description[0]?.error?.includes('SCHEMA_TABLE_NOT_EXIST') && table === fulfillmentSource.table) {
    throw problem('当前数据库没有履约案例表。请先载入教学订单，或选择自己的订单表。', 409)
  }
  validateOrderTable(description[0], source)
  const queries = [
    budgetSql, 'BEGIN;',
    `SELECT COUNT(*) FROM ${table};`,
    `SELECT COUNT(*) FROM ${table} WHERE ${amountCents} > ${minCents};`,
    'EXPLAIN ' + sql,
    ...(runModel ? [sql, 'SHOW SEMANTIC STATS;'] : []), 'COMMIT;',
  ]
  const results = await runBatch(queries, { semanticSql: runModel ? sql : undefined })
  const failed = results.find(result => result.error)
  if (failed) {
    const error = queryFailure(failed)
    if (failed.semanticStats) error.semanticStats = readSemanticStats(failed.semanticStats)
    throw error
  }
  if (results.length !== queries.length) throw problem('查询提前结束，请重新预览计划。')
  results.forEach(checkResult)
  const response = {
    source, sql, budgetSql, budgetTokens, totalRows: numberFromSql(results[2].rows[0]?.[0], '订单总行数'),
    candidateRows: numberFromSql(results[3].rows[0]?.[0], '候选行数'),
    plan: results[4].rows.flat().flatMap(value => String(value).split(/\r?\n/)).filter(line => line.trim()),
  }
  response.compareEstimate = comparisonEstimate(response.totalRows, budgetTokens)
  if (!runModel) return response
  const stats = readSemanticStats(results[6])
  if (stats.status !== 'ok') throw Object.assign(problem('该次语义查询未完整执行。'), { semanticStats: stats })
  const cities = new Map()
  const orders = results[5].rows.map(([rawId, rawCity, rawCents, comment]) => {
    const city = rawCity == null ? null : String(rawCity)
    cities.set(city, (cities.get(city) || 0) + 1)
    return { id: String(rawId), city, amountCents: numberFromSql(rawCents, '订单金额'), comment }
  })
  // A legal semantic-first plan can pass rows later rejected by the SQL filter.
  if ((stats.emittedRows != null ? orders.length !== stats.emittedRows : orders.length !== stats.matched) || new Set(orders.map(order => order.id)).size !== orders.length) {
    throw problem('订单明细与内核匹配数不一致，本次结果无法核对。')
  }
  return {
    ...response, orders, stats,
    cities: [...cities].map(([city, count]) => ({ city, count })).sort((a, b) => b.count - a.count || String(a.city).localeCompare(String(b.city), 'zh-CN')),
    durationMs: Math.round(performance.now() - started),
  }
}

export async function compareSemanticExecution(args, runBatch) {
  const prepared = prepareSemanticQuery(args)
  const preview = await fulfillmentQuery(args, runBatch, false)
  if (!preview.compareEstimate.available) throw problem('执行方式对照限 16 行的小样本表，请单独准备小样本表。')
  const strategies = [
    { key: 'baseline', label: '全表语义先 · 逐行 · 不缓存', order: 'semantic_first', batch: 1, cache: 'off', sql: prepared.sql },
    { key: 'optimized', label: '优化器选择 · 冷执行', order: 'auto', batch: 0, cache: 'off', sql: prepared.sql },
    { key: 'reversed', label: '条件反写 · 刷新缓存', order: 'auto', batch: 0, cache: 'refresh', sql: prepared.reversedSql },
    { key: 'cached', label: '同口径 · 缓存重跑', order: 'auto', batch: 0, cache: 'on', sql: prepared.sql },
  ]
  const { table, amountCents, id, city, comment } = prepared.source
  const snapshotSql = `SELECT ${id}, ${city}, ${amountCents}, ${comment} FROM ${table} ORDER BY ${id};`
  const queries = ['BEGIN;', `SELECT COUNT(*) FROM ${table};`,
    `SELECT COUNT(*) FROM ${table} WHERE ${amountCents} > ${prepared.minCents};`, snapshotSql]
  for (const strategy of strategies) {
    queries.push(prepared.budgetSql, 'SET semantic_budget_rows = 16;', 'SET semantic_budget_calls = 16;', `SET semantic_plan_order = '${strategy.order}';`,
      `SET semantic_batch_size = ${strategy.batch};`, `SET semantic_cache = '${strategy.cache}';`)
    queries.push(snapshotSql)
    strategy.planIndex = queries.length
    queries.push('EXPLAIN ' + strategy.sql, strategy.sql, 'SHOW SEMANTIC STATS;', snapshotSql)
  }
  queries.push('COMMIT;')
  // Count again inside the transaction before any model call; preview is advisory.
  const results = await runBatch(queries, { semanticSqls: strategies.map(s => s.sql),
    semanticComparison: true, maxComparisonRows: 16, snapshotSql })
  const failedIndex = results.findIndex(result => result.error)
  if (failedIndex >= 0) {
    const error = queryFailure(results[failedIndex])
    const strategy = strategies.find(s => failedIndex >= s.planIndex - 7 && failedIndex <= s.planIndex + 3)
    if (strategy) error.message = `${strategy.label}未完成：${error.message}`
    if (results[failedIndex].semanticStats) error.semanticStats = readSemanticStats(results[failedIndex].semanticStats)
    throw error
  }
  if (results.length !== queries.length) throw problem('对照提前结束，没有形成完整的四轮证据。')
  results.forEach(checkResult)
  const totalRows = numberFromSql(results[1].rows[0]?.[0], '订单总行数')
  const candidateRows = numberFromSql(results[2].rows[0]?.[0], 'SQL 候选行数')
  const runs = strategies.map(({ key, label, sql, planIndex }) => {
    const stats = readSemanticStats(results[planIndex + 2])
    if (stats.status !== 'ok') throw problem('对照中有一轮语义查询未完整执行。')
    const orders = results[planIndex + 1].rows.map(([id, city, cents, comment]) => ({
      id: String(id), city: city == null ? null : String(city), amountCents: numberFromSql(cents, '订单金额'), comment,
    }))
    if ((stats.emittedRows != null ? orders.length !== stats.emittedRows : orders.length !== stats.matched) || new Set(orders.map(o => o.id)).size !== orders.length) throw problem('对照订单与内核计量无法核对。')
    return { key, label, sql, stats, orders, amountCents: orders.reduce((sum, order) => sum + order.amountCents, 0),
      durationMs: results[planIndex + 1].duration ?? null,
      plan: results[planIndex].rows.flat().flatMap(value => String(value).split(/\r?\n/)).filter(line => line.trim()) }
  })
  const signatures = runs.map(run => JSON.stringify([...run.orders].sort((a, b) => a.id.localeCompare(b.id))))
  return { source: prepared.source, totalRows, candidateRows, runs, consistent: signatures.every(s => s === signatures[0]),
    compareEstimate: comparisonEstimate(totalRows, prepared.budgetTokens),
    comparisonScope: '四轮同一连接，逐轮检查源表前后内容；默认事务不提供并发快照，期间数据变化后恢复也可能无法检测，请使用静态样本。模型可能因批次上下文产生判定差异，结果不一致时不能声称等价提速。耗时仅单次观察，不是统计基准。' }
}

async function seed(runBatch) {
  const { table, id, city, amountCents, comment } = fulfillmentSource
  const one = async sql => checkResult((await runBatch([sql]))[0])
  const existing = await one('SHOW TABLES;')
  const known = existing.rows.some(([name]) => name === table)
  if (!known) {
    await one(`CREATE TABLE ${table} (${id} CHAR(24), ${city} CHAR(32), ${amountCents} INT, ${comment} CHAR(252), PRIMARY KEY (${id}));`)
  }
  validateOrderTable(await one(`DESC ${table} FULL;`), fulfillmentSource)
  const sql = `SELECT ${id}, ${city}, ${amountCents}, ${comment} FROM ${table} ORDER BY ${id};`
  const history = await one(sql)
  const required = new Map(sample.orders.map(order => [order.id, order]))
  for (const [orderId, place, amount, text] of history.rows) {
    const order = required.get(orderId)
    if (!order || order.city !== place || order.amountCents !== Number(amount) || order.comment !== text) {
      throw problem('同名表含有与教学样本不同的订单，已保留原表。请切换数据库后载入。', 409)
    }
    required.delete(orderId)
  }
  // CREATE INDEX is atomic in MiniOB. Retrying repairs an interrupted first import.
  const [index] = await runBatch([`CREATE INDEX idx_studio_fulfillment_amount ON ${table} (${amountCents});`])
  if (!index?.error?.startsWith('SCHEMA_INDEX_NAME_REPEAT') && !index?.error?.startsWith('SCHEMA_INDEX_EXIST')) checkResult(index)
  if (required.size) {
    const inserts = [...required.values()].map(order => {
      const values = [quoteMiniobText(order.id), quoteMiniobText(order.city), order.amountCents, quoteMiniobText(order.comment)]
      return `INSERT INTO ${table} (${id}, ${city}, ${amountCents}, ${comment}) VALUES (${values.join(', ')});`
    })
    const results = await runBatch(['BEGIN;', ...inserts, 'COMMIT;'])
    results.forEach(checkResult)
    if (results.length !== inserts.length + 2) throw problem('教学订单导入提前结束，可重新载入以补齐。')
  }
  return { source: fulfillmentSource, table, inserted: required.size, totalRows: sample.orders.length }
}

export function loadFulfillmentSample(database, runBatch) {
  if (!sampleLoads.has(database)) {
    sampleLoads.set(database, seed(runBatch).finally(() => sampleLoads.delete(database)))
  }
  return sampleLoads.get(database)
}
