// Explicit, paid check using synthetic reviews. --case sends all candidates over ¥500 in one batch.
import assert from 'node:assert/strict'
import { once } from 'node:events'
import { readFile } from 'node:fs/promises'
import { createSemanticProvider } from '../server/semantic-provider.js'
import { deepseekConfig } from '../server/deepseek.js'

const example = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
const fullCase = process.argv.includes('--case')
const sample = fullCase ? example.orders.filter(order => order.amountCents > 50000) : [example.orders[0], example.orders[2]]
const { model } = await deepseekConfig({ semantic: true })
const server = createSemanticProvider({ timeoutMs: 28000 })
server.listen(0, '127.0.0.1')
await once(server, 'listening')
try {
  const endpoint = 'http://127.0.0.1:' + server.address().port + '/semantic/v1'
  const headers = { 'X-MiniOB-Semantic': '1', 'Content-Type': 'application/json' }
  const deployment = await fetch(endpoint + '/model', { headers })
  const { identity, error } = await deployment.json()
  assert.ok(deployment.ok && identity, error || '无法取得模型标识')
  const response = await fetch(endpoint + '/classify', {
    method: 'POST', headers,
    body: JSON.stringify({ identity, rule: example.rule, rows: sample.map((order, id) => ({ id, text: order.comment })), max_output_tokens: fullCase ? 192 : 96 }),
  })
  const result = await response.json()
  assert.ok(response.ok, result.error || '无法取得分类结果')
  assert.equal(result.identity, identity)
  console.log(JSON.stringify({ model, orders: sample.map((row, i) => ({ id: row.id, reference: row.delayComplaint,
    modelMatch: result.verdicts[i]?.matched })), usage: result.usage, chargedOutputTokens: result.charged_output_tokens }))
  assert.deepEqual(result.verdicts, sample.map((row, id) => ({ id, matched: row.delayComplaint })))
} finally { server.close() }
