import assert from 'node:assert/strict'
import fs from 'node:fs/promises'
import os from 'node:os'
import path from 'node:path'
import test from 'node:test'
import { ChatHistoryStore, MAX_TURNS } from '../server/datachat-history.js'

test('DataChat 历史按数据库和会话持久化，只保留摘要与 SQL', async t => {
  const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'datachat-history-'))
  t.after(() => fs.rm(directory, { recursive: true, force: true }))
  const file = path.join(directory, 'history.json')
  const store = new ChatHistoryStore(file)
  const session = 'session-test-0001'
  const turns = [{
    question: '统计销量',
    answer: {
      message: '销量是 12。',
      queries: [{
        sql: 'SELECT SUM(amount) FROM sales;',
        purpose: '汇总销量',
        chart: { type: 'bar', x: 0, y: 1 },
        result: { columns: ['total'], rows: [['12']], duration: 8, truncated: false },
      }],
    },
  }]

  await store.save('shop', session, turns)
  const reopened = new ChatHistoryStore(file)
  const restored = await reopened.get('shop', session)
  assert.equal(restored.turns[0].question, '统计销量')
  assert.equal(restored.turns[0].answer.message, '销量是 12。')
  assert.equal(restored.turns[0].answer.queries[0].sql, 'SELECT SUM(amount) FROM sales;')
  assert.equal(restored.turns[0].answer.queries[0].purpose, '汇总销量')
  assert.deepEqual(restored.turns[0].answer.queries[0].result.rows, [])
  assert.equal(restored.turns[0].answer.queries[0].result.rowCount, 1)
  assert.equal(restored.turns[0].answer.queries[0].result.restored, true)
  assert.deepEqual((await reopened.get('other', session)).turns, [])

  await reopened.save('shop', session, Array.from({ length: MAX_TURNS + 5 }, (_, index) => ({
    question: `问题 ${index}`,
  })))
  const capped = await reopened.get('shop', session)
  assert.equal(capped.turns.length, MAX_TURNS)
  assert.equal(capped.turns[0].question, '问题 5')

  await reopened.clear('shop', session)
  assert.deepEqual((await reopened.get('shop', session)).turns, [])
})

test('DataChat 历史拒绝非法会话标识且可以并发写入', async t => {
  const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'datachat-history-concurrent-'))
  t.after(() => fs.rm(directory, { recursive: true, force: true }))
  const store = new ChatHistoryStore(path.join(directory, 'history.json'))
  await assert.rejects(store.save('shop', '../bad', []), { status: 400 })

  const session = 'session-test-0002'
  await Promise.all(Array.from({ length: 8 }, (_, index) =>
    store.save('shop', session, [{ question: `并发 ${index}` }])))
  const restored = await store.get('shop', session)
  assert.equal(restored.turns.length, 1)
  assert.match(restored.turns[0].question, /^并发 \d$/)
})
