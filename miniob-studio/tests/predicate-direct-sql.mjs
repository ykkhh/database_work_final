import assert from 'node:assert/strict'
import { writeFile, readFile } from 'node:fs/promises'

// Deliberately use the generic SQL editor API, not the semantic workbench API.
// A zero output budget forbids new inference; a cold cache must fail explicitly.
const origin = process.env.STUDIO_URL || 'http://127.0.0.1:5173'
const database = process.env.SEMANTIC_DEMO_DATABASE || 'predicate_demo_1211'
const sql = `SET semantic_budget_tokens = 0;
SELECT order_id, city, amount_cents, review_text
FROM studio_fulfillment_reviews
WHERE amount_cents > 50000
  AND SEMANTIC_MATCH(review_text, '@delivery_delay:1')
ORDER BY order_id;
SHOW SEMANTIC STATS;`
const response = await fetch(origin + '/api/query', {method:'POST', headers:{'content-type':'application/json'}, body:JSON.stringify({database,sql})})
const result = await response.json()
assert.ok(response.ok && !result.error && !result.results?.some(r => r.error), JSON.stringify(result))
assert.equal(result.results.length, 3)
const orders = result.results[1]
const telemetry = result.results[2]
const stats = Object.fromEntries(telemetry.columns.map((name,i)=>[name,telemetry.rows[0][i]]))
const sample = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json',import.meta.url),'utf8'))
assert.deepEqual(orders.rows.map(r=>r[0]), sample.orders.filter(r=>r.amountCents>50000 && r.delayComplaint).map(r=>r.id))
assert.equal(orders.rows.reduce((sum,r)=>sum+Number(r[2]),0),456900)
assert.equal(Number(stats.provider_calls),0)
assert.equal(Number(stats.emitted_rows),5)
await writeFile(new URL('../verification/predicate-direct-sql-2026-12-12.json',import.meta.url), JSON.stringify({
  checkedAt:new Date().toISOString(), database, sql,
  provenance:'Actual generic /api/query → MySQL protocol → MiniOB. Synthetic teaching data; zero-budget cached classification, no paid inference.',
  result, checks:{sameConnectionStatements:3,orders:5,amountCents:456900,providerCalls:0},
},null,2)+'\n')
console.log('PASS directly written SQL via editor API: five orders, ¥4569, same-connection SHOW SEMANTIC STATS, zero model calls')
