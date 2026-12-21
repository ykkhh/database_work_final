import assert from 'node:assert/strict'
import { readFile, mkdir, writeFile } from 'node:fs/promises'
import { resolve } from 'node:path'

// Explicit live-model opt-in. Run against a newly started observer so the first
// result is cold. Keep the guarded teaching database for a subsequent UI demo.
assert.equal(process.env.SEMANTIC_LIVE, '1', 'Set SEMANTIC_LIVE=1 to allow this live model check.')
const origin = process.env.STUDIO_URL || 'http://127.0.0.1:5173'
const database = process.env.SEMANTIC_DEMO_DATABASE || 'fulfillment_demo_1211'
assert.match(database, /^[A-Za-z_][A-Za-z0-9_]*$/)
const sample = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
async function post(path, body) {
  const response = await fetch(origin + '/api/' + path, {
    method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify(body),
  })
  const data = await response.json()
  assert.ok(response.ok && !data.error && !data.results?.some(result => result.error), JSON.stringify(data))
  return data
}
const catalog = await (await fetch(origin + '/api/catalog')).json()
if (!catalog.databases.includes(database)) await post('query', { database: 'sys', sql: 'CREATE DATABASE ' + database })
// Refuses to replace a same-name table whose contents differ from the sample.
await post('semantic/sample', { database, sample: 'reviews' })
const args = { database, minAmount: 500, budgetTokens: 8192, rule: sample.rule }
const plan = await post('semantic/plan', args)
const cold = await post('semantic/run', args)
assert.ok(cold.stats.providerCalls > 0, 'The teaching rule is already warm. Restart observer before recording a cold run.')
const hot = await post('semantic/run', { ...args, budgetTokens: 0 })
const narrow = await post('semantic/run', { ...args, minAmount: 800, budgetTokens: 0 })
assert.deepEqual(cold.orders.map(o => o.id).sort(), sample.orders.filter(o => o.amountCents > 50000 && o.delayComplaint).map(o => o.id).sort())
assert.deepEqual(hot.orders, cold.orders)
assert.equal(hot.stats.providerCalls, 0)
assert.equal(hot.stats.cacheHits, 9)
assert.deepEqual(narrow.orders.map(o => o.id).sort(), sample.orders.filter(o => o.amountCents > 80000 && o.delayComplaint).map(o => o.id).sort())
assert.equal(narrow.stats.providerCalls, 0)
assert.equal(narrow.stats.cacheHits, 5)
const evidence = {
  checkedAt: new Date().toISOString(),
  sampleProvenance: 'Explicitly synthetic teaching orders; actual WSL1 MiniOB + DeepSeek execution',
  database, plan, cold, hot, narrow,
}
const target = resolve(process.env.SEMANTIC_PROOF_OUTPUT || 'verification/fulfillment-live-2026-12-11.json')
await mkdir(resolve(target, '..'), { recursive: true })
await writeFile(target, JSON.stringify(evidence, null, 2) + '\n')
console.log(JSON.stringify({ evidence: target, cold: cold.stats, hot: hot.stats, narrow: narrow.stats, cities: cold.cities }, null, 2))
console.log('PASS real MiniOB → model bridge → DeepSeek; cold query, zero-budget replay and narrowed candidates')
