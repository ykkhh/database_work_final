import test from 'node:test'
import assert from 'node:assert/strict'
import {
  ObserverHarness,
  createFixture,
  insertRows,
  isConflict,
  messageText,
  selectIds,
} from './support/observer-harness.mjs'

const TABLE = 'snapshot_items'
const TEST_OPTIONS = { concurrency: false, timeout: 30000 }

async function scenario(t, name, body, harnessOptions = {}) {
  const harness = new ObserverHarness(harnessOptions)
  let failed = false
  try {
    await harness.start()
    await body(harness)
  } catch (error) {
    failed = true
    error.message = `${error.message}\n\nObserver tail:\n${harness.tailLogs(80)}`
    throw error
  } finally {
    await harness.cleanup({ failed })
  }
}

test('多连接事务可见性、回滚和提交', TEST_OPTIONS, async t => {
  await scenario(t, '未提交插入不可见，回滚撤销，提交建立新快照', async harness => {
    const admin = await createFixture(harness, TABLE)
    await insertRows(admin, TABLE, [[1, 'base']])
    const reader = await harness.connect()
    const writer = await harness.connect()
    const newer = await harness.connect()
    try {
      await reader.begin()
      assert.deepEqual(await selectIds(reader, TABLE), ['1'])

      await writer.begin()
      await writer.query(`INSERT INTO ${TABLE} VALUES (2, 'rolled back');`)
      assert.deepEqual(await selectIds(reader, TABLE), ['1'], '未提交插入不应被其它事务看到')
      assert.deepEqual(await selectIds(writer, TABLE), ['1', '2'], '写事务应看到自己的未提交插入')

      await writer.rollback()
      assert.deepEqual(await selectIds(writer, TABLE), ['1'], '回滚应删除未提交插入')
      assert.deepEqual(await selectIds(reader, TABLE), ['1'])

      await writer.begin()
      await writer.query(`INSERT INTO ${TABLE} VALUES (3, 'committed later');`)
      await writer.commit()

      assert.deepEqual(await selectIds(reader, TABLE), ['1'], '已开始的读事务不应看到之后提交的新插入')
      assert.deepEqual(await selectIds(newer, TABLE), ['1', '3'], '新事务应看到已提交插入')

      await reader.commit()
      assert.deepEqual(await selectIds(reader, TABLE), ['1', '3'], '读事务结束后新查询应看到已提交状态')
    } finally {
      await Promise.allSettled([reader.close(), writer.close(), newer.close(), admin.close()])
    }
  })
})

test('删除中的旧行与读事务旧快照', TEST_OPTIONS, async t => {
  await scenario(t, '未提交删除保留旧行，提交删除后旧读事务仍可重复读取', async harness => {
    const admin = await createFixture(harness, TABLE)
    await insertRows(admin, TABLE, [[1, 'old'], [2, 'stay']])
    const reader = await harness.connect()
    const writer = await harness.connect()
    const newer = await harness.connect()
    try {
      await reader.begin()
      assert.deepEqual(await selectIds(reader, TABLE), ['1', '2'])

      await writer.begin()
      await writer.query(`DELETE FROM ${TABLE} WHERE id = 1;`)
      assert.deepEqual(await selectIds(reader, TABLE), ['1', '2'], '只读事务应继续看到正在被删除的旧行')
      assert.deepEqual(await selectIds(admin, TABLE), ['1', '2'], '未提交删除不应影响自动提交的只读查询')

      await writer.rollback()
      assert.deepEqual(await selectIds(admin, TABLE), ['1', '2'], '回滚删除应恢复旧行')

      await writer.begin()
      await writer.query(`DELETE FROM ${TABLE} WHERE id = 1;`)
      await writer.commit()

      assert.deepEqual(await selectIds(reader, TABLE), ['1', '2'], '提交删除不应改变已开始的读事务快照')
      assert.deepEqual(await selectIds(newer, TABLE), ['2'], '新事务不应看到已提交删除的行')

      await reader.commit()
      assert.deepEqual(await selectIds(reader, TABLE), ['2'])
    } finally {
      await Promise.allSettled([reader.close(), writer.close(), newer.close(), admin.close()])
    }
  })
})

test('多连接写写冲突', TEST_OPTIONS, async t => {
  await scenario(t, '第一个删除事务未结束时，第二个写事务被明确拒绝', async harness => {
    const admin = await createFixture(harness, TABLE)
    await insertRows(admin, TABLE, [[1, 'owned']])
    const first = await harness.connect()
    const second = await harness.connect()
    try {
      await first.begin()
      await first.query(`DELETE FROM ${TABLE} WHERE id = 1;`)
      await second.begin()
      let conflict
      try {
        await second.query(`DELETE FROM ${TABLE} WHERE id = 1;`)
      } catch (error) {
        conflict = error
      }
      assert.ok(conflict, '第二个写事务应收到并发冲突')
      assert.ok(isConflict(conflict), `错误应包含并发冲突代码，实际为：${messageText(conflict)}`)
      await second.rollback()
      await first.rollback()
      assert.deepEqual(await selectIds(admin, TABLE), ['1'], '两个事务回滚后原行应保持完整')
    } finally {
      await Promise.allSettled([first.close(), second.close(), admin.close()])
    }
  })
})

test('多个连接并发提交不同记录', TEST_OPTIONS, async t => {
  await scenario(t, '六个并发事务各自插入并提交互不覆盖', async harness => {
    const admin = await createFixture(harness, TABLE)
    const workers = await Promise.all(Array.from({ length: 6 }, () => harness.connect()))
    try {
      await Promise.all(workers.map(worker => worker.begin()))
      await Promise.all(workers.map((worker, index) =>
        worker.query(`INSERT INTO ${TABLE} VALUES (${10 + index}, 'worker ${index}');`)))
      await Promise.all(workers.map(worker => worker.commit()))
      assert.deepEqual(await selectIds(admin, TABLE), ['10', '11', '12', '13', '14', '15'])
    } finally {
      await Promise.allSettled([...workers.map(worker => worker.close()), admin.close()])
    }
  })
})

test('异常断连保持服务可用且未提交数据不可见', TEST_OPTIONS, async t => {
  await scenario(t, '客户端销毁连接后，未提交插入不可见，其它事务仍可继续', async harness => {
    const admin = await createFixture(harness, TABLE)
    const orphan = await harness.connect()
    await orphan.begin()
    await orphan.query(`INSERT INTO ${TABLE} VALUES (90, 'orphan');`)
    orphan.destroy()
    assert.deepEqual(await selectIds(admin, TABLE), [], '断连事务的未提交插入不应泄漏给其它会话')

    await admin.begin()
    await admin.query(`INSERT INTO ${TABLE} VALUES (91, 'healthy');`)
    await admin.commit()
    assert.deepEqual(await selectIds(admin, TABLE), ['91'], '断连不应影响后续连接的提交')
    await admin.close()
  })
})

test('强杀后的日志重做与未完成事务回滚', TEST_OPTIONS, async t => {
  await scenario(t, '已提交插入保留，未提交插入删除掉，未提交删除恢复', async harness => {
    const admin = await createFixture(harness, TABLE)
    await admin.begin()
    await insertRows(admin, TABLE, [[1, 'committed one'], [2, 'committed two']])
    await admin.commit()

    const incomplete = await harness.connect()
    await incomplete.begin()
    await incomplete.query(`INSERT INTO ${TABLE} VALUES (3, 'not committed');`)
    await incomplete.query(`DELETE FROM ${TABLE} WHERE id = 2;`)
    incomplete.destroy()
    const recoveryCount = text => (text.match(/Successfully recover db/gi) || []).length
    const beforeRestart = recoveryCount(await harness.readObserverLog())

    await harness.crash()
    await harness.start()

    const recovered = await harness.connect()
    try {
      assert.deepEqual(await selectIds(recovered, TABLE), ['1', '2'],
        '恢复后应保留已提交记录，并撤销未完成事务的插入和删除')
      assert.ok(recoveryCount(await harness.readObserverLog()) > beforeRestart,
        'observer 日志应新增一次数据库恢复记录')
    } finally {
      await recovered.close()
    }
  })
})
