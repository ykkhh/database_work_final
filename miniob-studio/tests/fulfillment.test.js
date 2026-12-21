import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { DatabaseSync } from 'node:sqlite'
import test from 'node:test'
import { fulfillmentQuery, loadFulfillmentSample, readSemanticStats, compareSemanticExecution } from '../server/fulfillment.js'
import { fulfillmentSource, prepareSemanticQuery } from '../shared/semantic-query.js'

const fixture = JSON.parse(readFileSync(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
const args = { database: 'fulfillment_test', rule: fixture.rule, minAmount: 500, budgetTokens: 8192 }
const { table } = fulfillmentSource

// Exercise Studio's actual SQL construction and result accounting independently of observer.
// The reference classifier uses only the explicitly labelled teaching data.
function referenceDatabase() {
  const db = new DatabaseSync(':memory:')
  const calls = []
  let checked = 0, matched = 0, emitted = 0
  const labels = new Map(fixture.orders.map(order => [order.comment, order.delayComplaint]))
  db.function('SEMANTIC_MATCH', (text, rule) => {
    assert.equal(rule, fixture.rule)
    checked++
    const hits = labels.get(text) === true
    matched += Number(hits)
    return Number(hits)
  })
  const run = async statements => {
    const results = []
    for (const sql of statements) {
      calls.push(sql)
      let rows = [], columns = []
      if (sql.startsWith('SHOW TABLES')) {
        rows = db.prepare("SELECT name FROM sqlite_master WHERE type='table'").all().map(row => [row.name])
      } else if (sql.startsWith('DESC ')) {
        const name = sql.split(' ')[1]
        rows = db.prepare('SELECT * FROM pragma_table_info(?)').all(name).map(row => [
          row.name, row.type === 'INT' ? 'ints' : 'chars', '4', 'NO', row.pk ? 'PK' : '', '', 'TABLE',
        ])
        if (!rows.length) { results.push({ error: 'SCHEMA_TABLE_NOT_EXIST' }); break }
      } else if (sql.startsWith('EXPLAIN ')) {
        rows = [['reference plan']]
      } else if (sql.startsWith('SET ')) {
        checked = matched = emitted = 0
      } else if (sql === 'SHOW SEMANTIC STATS;') {
        const stats = { candidates: checked, matched, cache_hits: 0, dedup_hits: 0, null_rows: 0,
          provider_rows: checked, provider_calls: 1, batch_size: 16, token_budget: 8192, charged_output_tokens: 99,
          usage_known: 0, model: 'test-only', status: 'ok', emitted_rows: emitted }
        columns = Object.keys(stats)
        rows = [Object.values(stats)]
      } else if (sql.startsWith('SELECT ')) {
        rows = db.prepare(sql).all().map(row => Object.values(row))
        if (sql.includes('SEMANTIC_MATCH(')) emitted = rows.length
      } else {
        try { db.exec(sql) }
        catch (e) {
          results.push({ error: /index .* already exists/.test(e.message) ? 'SCHEMA_INDEX_NAME_REPEAT' : e.message })
          break
        }
      }
      results.push({ rows, columns })
    }
    return results
  }
  return { db, calls, run }
}

test('preview and execute the same SQL; teaching labels reconcile to five orders and two cities', async t => {
  const { db, calls, run } = referenceDatabase()
  t.after(() => db.close())
  await assert.rejects(fulfillmentQuery(args, run, false), /没有履约案例表/)
  const concurrent = await Promise.all([loadFulfillmentSample('a', run), loadFulfillmentSample('a', run)])
  assert.equal(concurrent[0].inserted, 12)
  assert.equal(calls.filter(x => x.startsWith('CREATE TABLE ')).length, 1)
  assert.equal((await loadFulfillmentSample('a', run)).inserted, 0)
  const plan = await fulfillmentQuery(args, run, false)
  assert.equal(plan.totalRows, 12)
  assert.equal(plan.candidateRows, 9)
  assert.ok(!calls.includes(plan.sql))
  const actual = await fulfillmentQuery(args, run, true)
  assert.equal(actual.sql, plan.sql)
  assert.deepEqual(actual.cities, [{ city: '杭州', count: 3 }, { city: '成都', count: 2 }])
  assert.equal(actual.orders.reduce((n, o) => n + o.amountCents, 0), 456900)
  assert.equal(actual.stats.matched, 5)
  assert.equal(actual.stats.tokens, null)
  assert.ok(calls.indexOf(actual.sql) < calls.indexOf('SHOW SEMANTIC STATS;'))
})

test('interrupted sample loads repair missing fixture rows and preserve unrelated data', async t => {
  const { db, run } = referenceDatabase()
  t.after(() => db.close())
  await loadFulfillmentSample('b', run)
  db.exec(`DELETE FROM ${table} WHERE order_id='FR-2403'`)
  assert.equal((await loadFulfillmentSample('b', run)).inserted, 1)
  db.exec(`UPDATE ${table} SET review_text='用户修改' WHERE order_id='FR-2403'`)
  await assert.rejects(loadFulfillmentSample('b', run), /保留原表/)
  assert.equal(db.prepare(`SELECT review_text FROM ${table} WHERE order_id='FR-2403'`).get().review_text, '用户修改')
})

test('custom source mappings, exact cents, quote delimiters and budget bounds', () => {
  const source = { table: 'orders', id: 'id', city: 'region', amountCents: 'amount', comment: 'summary' }
  const built = prepareSemanticQuery({ source, minAmount: '800.01', rule: "didn't arrive", budgetTokens: 0 })
  assert.match(built.sql, /FROM orders\nWHERE amount > 80001/)
  assert.match(built.sql, /SEMANTIC_MATCH\(summary, "didn't arrive"\)/)
  assert.equal(built.budgetSql, 'SET semantic_budget_tokens = 0;')
  for (const bad of [{ minAmount: -1 }, { minAmount: '1.001' }, { budgetTokens: -1 }, { rule: '含\'"两种引号' }, { rule: '送'.repeat(350) },
    { source: { ...source, table: 'orders; SELECT 1' } }, { source: { ...source, id: 'amount' } }]) {
    assert.throws(() => prepareSemanticQuery({ ...args, ...bad }))
  }
})

test('invalid stats and truncated results cannot become successful findings', async t => {
  assert.throws(() => readSemanticStats({ columns: [], rows: [] }), /没有返回/)
  const { db, run } = referenceDatabase()
  t.after(() => db.close())
  await loadFulfillmentSample('c', run)
  async function capped(sql) {
    const results = await run(sql)
    if (sql.includes('SHOW SEMANTIC STATS;')) results[5].truncated = true
    return results
  }
  await assert.rejects(fulfillmentQuery(args, capped, true), /上限/)
})

test('comparison keeps four runs in one transaction and reports differences without claiming equivalence', async t => {
  const { db, run } = referenceDatabase()
  t.after(() => db.close())
  await loadFulfillmentSample('compare', run)
  const batches = []
  const recorded = async (sql, options) => { batches.push({ sql, options }); return run(sql) }
  const result = await compareSemanticExecution(args, recorded)
  assert.equal(result.consistent, true)
  assert.equal(result.runs.length, 4)
  assert.ok(result.runs.every(r => r.amountCents === 456900 && r.orders.length === 5))
  const execution = batches.find(b => b.options?.semanticComparison)
  assert.equal(execution.sql[0], 'BEGIN;')
  assert.equal(execution.sql.at(-1), 'COMMIT;')
  assert.equal(execution.sql.filter(s => s === 'SHOW SEMANTIC STATS;').length, 4)
  assert.equal(result.compareEstimate.maxProviderCalls, 64)
  const drifted = await compareSemanticExecution(args, async (sql, options) => {
    const results = await run(sql)
    if (options?.semanticComparison) {
      const stats = sql.findLastIndex(s => s === 'SHOW SEMANTIC STATS;')
      results[stats - 1].rows.pop()
      const matched = results[stats].columns.indexOf('matched')
      results[stats].rows[0][matched]--
      const emitted = results[stats].columns.indexOf('emitted_rows')
      results[stats].rows[0][emitted]--
    }
    return results
  })
  assert.equal(drifted.consistent, false)
})

test('comparison stops on failed or incomplete evidence and rejects oversized source before model calls', async t => {
  const { db, run } = referenceDatabase()
  t.after(() => db.close())
  await loadFulfillmentSample('compare-errors', run)
  await assert.rejects(compareSemanticExecution(args, async (sql, options) => {
    if (options?.semanticComparison) return [{ error: 'SEMANTIC_PROVIDER_ERROR' }]
    return run(sql)
  }), /模型桥/)
  await assert.rejects(compareSemanticExecution(args, async (sql, options) => {
    const results = await run(sql)
    return options?.semanticComparison ? results.slice(0, -1) : results
  }), /四轮证据/)
  for (let i = 0; i < 5; i++) db.exec(`INSERT INTO ${table} VALUES ('EXTRA${i}','杭州',100,'普通评价')`)
  let executed = false
  await assert.rejects(compareSemanticExecution(args, async (sql, options) => {
    if (options?.semanticComparison) executed = true
    return run(sql)
  }), /16 行/)
  assert.equal(executed, false)
})
