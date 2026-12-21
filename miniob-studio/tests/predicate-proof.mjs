import assert from 'node:assert/strict'
import { readFile, writeFile } from 'node:fs/promises'

assert.equal(process.env.SEMANTIC_LIVE, '1', 'Set SEMANTIC_LIVE=1 to allow real model calls.')
const origin = process.env.STUDIO_URL || 'http://127.0.0.1:5173'
const database = process.env.SEMANTIC_DEMO_DATABASE || 'predicate_demo_1211'
assert.match(database, /^[A-Za-z_][A-Za-z0-9_]*$/)
const sample = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
async function post(route, args, expected = 200) {
  const response = await fetch(origin + '/api/' + route, { method: 'POST', headers: {'content-type':'application/json'}, body: JSON.stringify({ database, ...args }) })
  const data = await response.json()
  assert.equal(response.status, expected, JSON.stringify(data))
  if (expected === 200) assert.ok(!data.error && !data.results?.some(r => r.error), JSON.stringify(data))
  return data
}
const catalog = await (await fetch(origin + '/api/catalog')).json()
if (!catalog.databases.includes(database)) await post('query', { database: 'sys', sql: `CREATE DATABASE ${database};` })
await post('semantic/sample', { sample: 'reviews' })
await post('query', { sql: 'ANALYZE TABLE studio_fulfillment_reviews;' })
let { definitions } = await post('semantic/definitions', {})
const named = definitions.find(d => d.name === 'delivery_delay' && d.version === 1)
const definition = { name: 'delivery_delay', version: 1, rule: sample.rule,
  positiveExample: sample.orders[0].comment, negativeExample: sample.orders[2].comment }
if (named) {
  assert.equal(named.rule, definition.rule, 'Existing definition differs; it was not replaced.')
  assert.equal(named.positive_example, definition.positiveExample)
  assert.equal(named.negative_example, definition.negativeExample)
} else await post('semantic/definitions/create', definition)
const args = { rule: '@delivery_delay:1', minAmount: 500, budgetTokens: 8192 }
let rejectedDraft = null
if (!named || named.status === 'DRAFT') {
  rejectedDraft = await post('semantic/plan', args, 422)
  assert.match(rejectedDraft.error, /SEMANTIC_DEFINITION_UNPUBLISHED/)
  await post('semantic/definitions/publish', { name: 'delivery_delay', version: 1 })
}
const plan = await post('semantic/plan', args)
assert.match(plan.plan.join('\n'), /optimizer=cascades_semantic/)
assert.match(plan.plan.join('\n'), /definition=@delivery_delay:1/)
console.log('Published predicate resolves in the real binder; starting four real model execution strategies.')
const comparison = await post('semantic/compare', args)
const target = new URL('../verification/predicate-live-2026-12-11.json', import.meta.url)
const evidence = { checkedAt: new Date().toISOString(), database, provenance: 'Synthetic teaching orders; actual WSL1 observer, SQL catalog, Cascades optimizer and DeepSeek calls.', definition, rejectedDraft, plan, comparison }
await writeFile(target, JSON.stringify(evidence, null, 2) + '\n')
assert.equal(comparison.consistent, true, 'Preserved inconsistent model output in evidence; cannot claim equivalent optimization.')
const expectedIds = sample.orders.filter(o => o.amountCents > 50000 && o.delayComplaint).map(o => o.id).sort()
for (const run of comparison.runs) {
  assert.deepEqual(run.orders.map(o => o.id).sort(), expectedIds)
  assert.equal(run.amountCents, 456900)
  assert.equal(run.stats.emittedRows, 5)
}
assert.equal(comparison.runs[0].stats.providerRows, 12)
assert.equal(comparison.runs[0].stats.providerCalls, 12)
assert.ok(comparison.runs[1].stats.providerCalls < 12)
assert.equal(comparison.runs[2].stats.cacheHits, 0)
assert.equal(comparison.runs[3].stats.providerCalls, 0)
const narrow = await post('semantic/run', { ...args, minAmount: 800, budgetTokens: 0 })
assert.deepEqual(narrow.orders.map(o => o.id).sort(), sample.orders.filter(o => o.amountCents > 80000 && o.delayComplaint).map(o => o.id).sort())
assert.equal(narrow.stats.providerCalls, 0)
evidence.narrow = narrow
await writeFile(target, JSON.stringify(evidence, null, 2) + '\n')
console.log(JSON.stringify(comparison.runs.map(({ key, stats, durationMs, amountCents }) => ({ key, stats, durationMs, amountCents })), null, 2))
console.log('PASS real predicate catalog → Cascades plans → four strategies → identical five orders/¥4569 → narrowed zero-call follow-up')
