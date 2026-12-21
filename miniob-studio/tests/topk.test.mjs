import test from 'node:test'
import assert from 'node:assert/strict'
import { ObserverHarness } from './support/observer-harness.mjs'

async function setup(t, transactionModel) {
  const harness = new ObserverHarness({ transactionModel })
  t.after(() => harness.cleanup())
  await harness.start()
  const session = await harness.connect()
  await session.query('CREATE TABLE scores (id INT, score INT, label CHAR(200));')
  // Repeated scores exercise ties both within and across page boundaries.
  await session.begin()
  for (let id = 0; id < 240; id++) {
    await session.query(`INSERT INTO scores VALUES (${id}, ${Math.floor(id / 7)}, 'row-${id}');`)
  }
  await session.commit()
  return { session, harness }
}

async function stats(session) {
  const [row] = await session.query('SHOW TOPK STATS;')
  return row
}

test('Top-K modes preserve stable ties and multi-column ordering', async t => {
  const { session } = await setup(t, 'vacuous')
  for (const order of ['score DESC', 'score ASC, id DESC']) {
    const sql = `SELECT * FROM scores ORDER BY ${order} LIMIT 11;`
    await session.query("SET topk_mode='full_sort';")
    const expected = await session.query(sql)
    assert.equal(expected.length, 11)
    for (const mode of ['eager_heap', 'lazy_heap', 'page_heap', 'bound_heap']) {
      await session.query(`SET topk_mode='${mode}';`)
      assert.deepEqual(await session.query(sql), expected)
      const row = await stats(session)
      assert.equal(row[0], mode)
      assert.equal(Number(row[3]), 11)
    }
  }
  await session.query("SET topk_mode='bound_heap';")
  assert.deepEqual(await session.query('SELECT id FROM scores ORDER BY score LIMIT 0;'), [])
  assert.equal(Number((await stats(session))[1]), 0)
  const filtered = await session.query('SELECT id FROM scores WHERE id < 3 ORDER BY score LIMIT 10;')
  assert.deepEqual(filtered, [['0'], ['1'], ['2']])
  assert.notEqual((await stats(session))[0], 'bound_heap')
  await session.close()
})

test('cached bounds prune pages and invalidate after update', async t => {
  const { session } = await setup(t, 'vacuous')
  await session.query("SET topk_mode='bound_heap';")
  const sql = 'SELECT id FROM scores ORDER BY score DESC LIMIT 1;'
  const first = await session.query(sql)
  assert.equal((await stats(session))[4], 'build')
  assert.deepEqual(await session.query(sql), first)
  const hit = await stats(session)
  assert.equal(hit[4], 'hit')
  assert.ok(Number(hit[6]) > 0)
  await session.query('UPDATE scores SET score=999 WHERE id=0;')
  assert.deepEqual(await session.query(sql), [['0']])
  assert.equal((await stats(session))[4], 'build')
  await session.close()
})

test('MVCC page Top-K honors old snapshots during UPDATE and VACUUM', async t => {
  const { session, harness } = await setup(t, 'mvcc')
  const reader = await harness.connect()
  await reader.query("SET topk_mode='bound_heap';")
  await reader.begin()
  const sql = 'SELECT id FROM scores ORDER BY score DESC LIMIT 1;'
  const first = await reader.query(sql)
  assert.deepEqual(first, [['238']])
  assert.equal((await stats(reader))[0], 'page_heap')
  await session.query('UPDATE scores SET score=999 WHERE id=0;')
  await session.query('VACUUM;')
  assert.deepEqual(await reader.query(sql), first)
  await reader.commit()
  await session.query('VACUUM;')
  assert.deepEqual(await reader.query(sql), [['0']])
  await reader.close()
  await session.close()
})
