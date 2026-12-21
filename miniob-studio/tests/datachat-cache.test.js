import assert from 'node:assert/strict'
import test from 'node:test'
import {
  DataChatLruCache,
  invalidationTargets,
  normalizeDataChatSql,
} from '../server/datachat-cache.js'

const value = (number = 1) => ({ columns: ['n'], rows: [[String(number)]], duration: 3 })

test('只规范化安全 SQL，语义谓词和非 SELECT 不进入 DataChat 缓存', () => {
  assert.equal(normalizeDataChatSql('  SELECT "A" FROM t ;  '), 'SELECT "A" FROM t')
  assert.equal(normalizeDataChatSql('select "A" from t;'), 'select "A" from t')
  assert.equal(normalizeDataChatSql('SELECT 1; DELETE FROM t;'), null)
  assert.equal(normalizeDataChatSql('SELECT SEMANTIC_MATCH(text, \'延迟\') FROM t;'), null)
  assert.equal(normalizeDataChatSql('SHOW TABLES;'), null)
  assert.equal(normalizeDataChatSql('INSERT INTO t VALUES (1);'), null)
})

test('写操作按数据库失效，只读和事务结束语句不触发失效', () => {
  assert.deepEqual(invalidationTargets('SELECT * FROM t', 'shop'), [])
  assert.deepEqual(invalidationTargets('INSERT INTO t VALUES (1)', 'shop'), ['shop'])
  assert.deepEqual(invalidationTargets('CLEAR DATABASE;', 'shop'), ['shop'])
  assert.deepEqual(invalidationTargets('DROP DATABASE olddb;', 'sys'), ['sys', 'olddb'])
  assert.deepEqual(invalidationTargets('BEGIN;', 'shop'), [])
})

test('命中刷新最近使用顺序，超过条目上限时淘汰真正的最久未用项', async () => {
  const cache = new DataChatLruCache({ maxEntries: 2, ttlMs: 10000, maxBytes: 1024 * 1024 })
  let loads = 0
  const load = number => async () => { loads++; return value(number) }
  await cache.run('shop', 'SELECT 1', load(1))
  await cache.run('shop', 'SELECT 2', load(2))
  assert.equal((await cache.run('shop', 'SELECT 1', load(1))).cache.hit, true)
  await cache.run('shop', 'SELECT 3', load(3))
  assert.equal((await cache.run('shop', 'SELECT 1', load(1))).cache.hit, true)
  assert.equal((await cache.run('shop', 'SELECT 2', load(2))).cache.hit, false)
  assert.equal(loads, 4)
  assert.equal(cache.snapshot().counters.evictions, 2)
})

test('短 TTL 过期后重新执行，数据库之间不会串用结果', async () => {
  let now = 1000
  const cache = new DataChatLruCache({ ttlMs: 500, maxEntries: 10, now: () => now })
  let loads = 0
  const load = async () => { loads++; return value(loads) }
  assert.equal((await cache.run('shop', 'SELECT 1', load)).cache.hit, false)
  assert.equal((await cache.run('other', 'SELECT 1', load)).cache.hit, false)
  now = 1499
  assert.equal((await cache.run('shop', 'SELECT 1', load)).cache.hit, true)
  now = 1500
  assert.equal((await cache.run('shop', 'SELECT 1', load)).cache.hit, false)
  assert.equal(loads, 3)
  assert.equal(cache.snapshot().counters.expired, 1)
})

test('写操作使数据库条目立即失效，并阻止失效前开始的慢查询回填旧结果', async () => {
  const cache = new DataChatLruCache({ ttlMs: 10000, maxEntries: 10 })
  let release
  const waiting = new Promise(resolve => { release = resolve })
  const first = cache.run('shop', 'SELECT 1', async () => {
    await waiting
    return value(1)
  })
  cache.invalidateDatabase('shop')
  release()
  await first
  assert.equal(cache.snapshot().entries, 0)
  const next = await cache.run('shop', 'SELECT 1', async () => value(2))
  assert.equal(next.cache.hit, false)
  assert.equal(next.rows[0][0], '2')
})

test('相同键的并发查询只执行一次，错误和超大结果不缓存', async () => {
  const cache = new DataChatLruCache({ ttlMs: 10000, maxEntries: 10, maxBytes: 200 })
  let release
  const waiting = new Promise(resolve => { release = resolve })
  let loads = 0
  const deferred = cache.run('shop', 'SELECT 1', async () => {
    loads++
    await waiting
    return value(1)
  })
  const coalesced = cache.run('shop', 'SELECT 1', async () => {
    loads++
    return value(9)
  })
  release()
  const [first, second] = await Promise.all([deferred, coalesced])
  assert.equal(loads, 1)
  assert.equal(first.cache.coalesced, false)
  assert.equal(second.cache.coalesced, true)
  assert.equal(cache.snapshot().counters.coalesced, 1)

  let calls = 0
  const error = await cache.run('shop', 'SELECT 2', async () => {
    calls++
    return { error: 'SCHEMA_TABLE_NOT_EXIST' }
  })
  assert.equal(error.error, 'SCHEMA_TABLE_NOT_EXIST')
  await cache.run('shop', 'SELECT 2', async () => { calls++; return value(2) })
  assert.equal(calls, 2)

  const large = await cache.run('shop', 'SELECT 3', async () => ({
    columns: ['text'], rows: [['x'.repeat(500)]],
  }))
  assert.equal(large.cache.hit, false)
  assert.equal(cache.snapshot().counters.oversize, 1)
})

test('禁用缓存时始终执行查询，清空会清除数据和进行中的登记', async () => {
  const cache = new DataChatLruCache({ enabled: false })
  let loads = 0
  const result = await cache.run('shop', 'SELECT 1', async () => { loads++; return value() })
  assert.equal(result.cache.enabled, false)
  assert.equal(loads, 1)

  const active = new DataChatLruCache()
  active.inflight.set('manual', { database: 'shop' })
  assert.equal(active.clear(), 1)
  assert.equal(active.snapshot().inflight, 0)
  assert.equal(active.snapshot().entries, 0)
})
