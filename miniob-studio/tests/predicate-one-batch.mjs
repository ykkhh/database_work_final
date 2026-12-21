// One real inference at most. Only the existing, exact synthetic fixture may be sent.
import assert from 'node:assert/strict'
import { readFile, writeFile } from 'node:fs/promises'
import { prepareSemanticQuery } from '../shared/semantic-query.js'
import { readSemanticStats } from '../server/fulfillment.js'

assert.equal(process.env.SEMANTIC_LIVE, '1', 'Opt in with SEMANTIC_LIVE=1 for one real batch.')
const origin = 'http://127.0.0.1:5173'
const database = process.env.SEMANTIC_DEMO_DATABASE || 'fulfillment_demo_1211'
const sample = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
const { sql } = prepareSemanticQuery({ rule: sample.rule, minAmount: 500 })
async function query(statement) {
  const response = await fetch(origin + '/api/query', {
    method: 'POST', headers: { 'content-type': 'application/json' },
    body: JSON.stringify({ sql: statement, database }),
  })
  const data = await response.json()
  const failed = data.results?.find(r => r.error || r.truncated)
  if (!response.ok || data.error || data.truncated || failed) throw Error(failed?.error || data.error || 'Incomplete result')
  return data
}

const fixture = await query('SELECT order_id, city, amount_cents, review_text FROM studio_fulfillment_reviews ORDER BY order_id;')
const rows = sample.orders.map(o => [o.id, o.city, String(o.amountCents), o.comment])
assert.ok(JSON.stringify(fixture.rows.map(r => r.map(String))) === JSON.stringify(rows), 'Teaching table differs. No model request sent.')
const candidates = rows.filter(row => Number(row[2]) > 50000)
const expected = sample.orders.filter(o => o.amountCents > 50000 && o.delayComplaint).map(o => o.id)
async function run(cold) {
  const script = [
    "SET semantic_plan_order = 'sql_first';",
    'SET semantic_batch_size = 16;',
    "SET semantic_cache = '" + (cold ? 'refresh' : 'on') + "';",
    'SET semantic_budget_rows = ' + candidates.length + ';',
    'SET semantic_budget_calls = ' + (cold ? 1 : 0) + ';',
    'SET semantic_budget_tokens = ' + (cold ? 512 : 0) + ';',
    sql, 'SHOW SEMANTIC STATS;',
  ].join('\n')
  const { results } = await query(script)
  assert.equal(results.length, 8)
  const stats = readSemanticStats(results.at(-1))
  const orders = results.at(-2).rows.map(r => r.map(String))
  assert.equal(stats.status, 'ok')
  assert.equal(stats.providerCalls, cold ? 1 : 0)
  assert.equal(stats.providerRows, cold ? candidates.length : 0)
  assert.equal(stats.cacheHits, cold ? 0 : candidates.length)
  assert.equal(stats.emittedRows, orders.length)
  assert.ok(orders.every(row => candidates.some(c => JSON.stringify(c) === JSON.stringify(row))))
  const ids = orders.map(row => row[0])
  return { script, stats, ids, amountCents: orders.reduce((sum, row) => sum + Number(row[2]), 0) }
}
const cold = await run(true)
const warm = await run(false)
assert.deepEqual(warm.ids, cold.ids)
assert.equal(warm.amountCents, cold.amountCents)
const output = {
  checkedAt: new Date().toISOString(), database,
  scope: 'One DeepSeek batch over the nine eligible synthetic reviews. Boolean decisions below are inferred from returned order IDs. Reference labels are used for checking only.',
  rows: rows.length, candidates: candidates.length, cold, warm,
  checks: candidates.map(([id]) => ({id, returned: cold.ids.includes(id), reference: expected.includes(id)})),
}
if (process.env.SEMANTIC_PROOF_OUTPUT) await writeFile(process.env.SEMANTIC_PROOF_OUTPUT, JSON.stringify(output, null, 2) + '\n')
console.log(JSON.stringify({ orders: cold.ids, amountCents: cold.amountCents, coldCalls: cold.stats.providerCalls,
  inputTokens: cold.stats.inputTokens, outputTokens: cold.stats.outputTokens, warmCalls: warm.stats.providerCalls, hits: warm.stats.cacheHits }))
assert.deepEqual(cold.ids, expected, 'This model run differed from the teaching labels.')
