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

const TABLE = 'versioned_items'
const OPTIONS = { concurrency: false, timeout: 30000 }

async function scenario(body) {
  const harness = new ObserverHarness()
  try {
    await harness.start()
    await body(harness)
  } catch (error) {
    error.message = `${error.message}\n\nObserver tail:\n${harness.tailLogs(80)}`
    throw error
  } finally {
    await harness.cleanup()
  }
}

async function selectValues(session, table = TABLE, where = '') {
  const rows = await session.query(`SELECT value FROM ${table} ${where} ORDER BY id;`)
  return rows.map(row => String(row[0]))
}

async function vacuum(session) {
  const [row] = await session.query('VACUUM;')
  return {
    oldestActiveSnapshot: Number(row[0]),
    removedVersions: Number(row[1]),
    retainedVersions: Number(row[2]),
  }
}

test('MVCC UPDATE 生成版本，旧快照不漂移且回滚恢复原行', OPTIONS, async () => {
  await scenario(async harness => {
    const admin = await createFixture(harness, TABLE)
    await insertRows(admin, TABLE, [[1, 'old'], [2, 'stay']])
    const reader = await harness.connect()
    const writer = await harness.connect()
    const newer = await harness.connect()
    try {
      await reader.begin()
      assert.deepEqual(await selectValues(reader), ['old', 'stay'])

      await writer.begin()
      await writer.query(`UPDATE ${TABLE} SET value = 'new' WHERE id = 1;`)
      assert.deepEqual(await selectValues(writer), ['new', 'stay'], '写事务只应看到自己的新版本')
      assert.deepEqual(await selectValues(reader), ['old', 'stay'], '旧快照应继续看到旧版本')
      assert.deepEqual(await selectValues(admin), ['old', 'stay'], '未提交 UPDATE 不应影响自动提交查询')

      await writer.rollback()
      assert.deepEqual(await selectValues(admin), ['old', 'stay'], '回滚 UPDATE 应恢复旧行')

      await writer.begin()
      await writer.query(`UPDATE ${TABLE} SET value = 'new' WHERE id = 1;`)
      await writer.commit()
      assert.deepEqual(await selectValues(reader), ['old', 'stay'], 'UPDATE 提交后旧快照仍读到旧值')
      assert.deepEqual(await selectValues(newer), ['new', 'stay'], '新快照只能看到新版本')
      assert.deepEqual(await selectIds(newer, TABLE), ['1', '2'], '扫描不能同时返回新旧两个版本')

      await reader.commit()
      assert.deepEqual(await selectValues(reader), ['new', 'stay'])
    } finally {
      await Promise.allSettled([reader.close(), writer.close(), newer.close(), admin.close()])
    }
  })
})

test('MVCC UPDATE 更新索引列、主键列并执行写冲突检查', OPTIONS, async () => {
  await scenario(async harness => {
    const admin = await createFixture(harness, TABLE)
    await insertRows(admin, TABLE, [[1, 'alpha'], [2, 'beta']])
    await admin.query(`CREATE INDEX idx_${TABLE}_value ON ${TABLE}(value);`)

    const first = await harness.connect()
    const second = await harness.connect()
    const stale = await harness.connect()
    const newer = await harness.connect()
    try {
      await first.begin()
      await first.query(`UPDATE ${TABLE} SET value = 'gamma' WHERE id = 1;`)
      await second.begin()
      let conflict
      try {
        await second.query(`UPDATE ${TABLE} SET value = 'other' WHERE id = 1;`)
      } catch (error) {
        conflict = error
      }
      assert.ok(conflict && isConflict(conflict), `并发 UPDATE 应拒绝后写者：${messageText(conflict)}`)
      await second.rollback()
      await first.commit()

      assert.deepEqual(await selectValues(admin, TABLE, "WHERE value = 'gamma'"), ['gamma'],
        '更新后索引应从新键找到新版本')
      assert.deepEqual(await selectValues(admin, TABLE, "WHERE value = 'alpha'"), [],
        '更新后旧索引键不应命中新快照')

      await stale.begin()
      assert.deepEqual(await selectValues(stale, TABLE, 'WHERE id = 1'), ['gamma'])
      await admin.query(`UPDATE ${TABLE} SET value = 'delta' WHERE id = 1;`)
      await admin.query(`UPDATE ${TABLE} SET value = 'epsilon' WHERE id = 1;`)

      let staleConflict
      try {
        await stale.query(`UPDATE ${TABLE} SET value = 'stale-write' WHERE id = 1;`)
      } catch (error) {
        staleConflict = error
      }
      assert.ok(staleConflict && isConflict(staleConflict),
        `快照之后已提交的更新应阻止旧快照覆盖写：${messageText(staleConflict)}`)
      await stale.rollback()

      await admin.query(`UPDATE ${TABLE} SET id = 10 WHERE id = 2;`)
      assert.deepEqual(await selectIds(newer, TABLE), ['1', '10'], 'MVCC UPDATE 应支持主键键值变更')
    } finally {
      await Promise.allSettled([first.close(), second.close(), stale.close(), newer.close(), admin.close()])
    }
  })
})

test('VACUUM 保护最老活跃快照，事务结束后回收废弃版本', OPTIONS, async () => {
  await scenario(async harness => {
    const admin = await createFixture(harness, TABLE)
    await insertRows(admin, TABLE, [[1, 'v1'], [2, 'delete-me']])
    const reader = await harness.connect()
    const writer = await harness.connect()
    try {
      await reader.begin()
      assert.deepEqual(await selectValues(reader), ['v1', 'delete-me'])

      await writer.begin()
      await writer.query(`UPDATE ${TABLE} SET value = 'v2' WHERE id = 1;`)
      await writer.query(`DELETE FROM ${TABLE} WHERE id = 2;`)
      await writer.commit()

      const protectedStats = await vacuum(admin)
      assert.equal(protectedStats.removedVersions, 0, '活跃旧快照仍需要 UPDATE 与 DELETE 前的版本')
      assert.ok(protectedStats.oldestActiveSnapshot >= 0)
      assert.deepEqual(await selectValues(reader), ['v1', 'delete-me'])

      await reader.commit()
      assert.deepEqual(await selectValues(reader), ['v2'])
      const collected = await vacuum(admin)
      assert.ok(collected.removedVersions >= 2, `应回收 UPDATE 的旧版本和已删除版本：${JSON.stringify(collected)}`)
      assert.deepEqual(await selectValues(admin), ['v2'], 'VACUUM 后当前版本和索引仍可读取')
      assert.deepEqual(await vacuum(admin).then(result => result.removedVersions), 0, '重复 VACUUM 不应重复计数')
    } finally {
      await Promise.allSettled([reader.close(), writer.close(), admin.close()])
    }
  })
})

test('崩溃恢复保留已提交 UPDATE 并撤销未提交 UPDATE', OPTIONS, async () => {
  await scenario(async harness => {
    const admin = await createFixture(harness, TABLE)
    await insertRows(admin, TABLE, [[1, 'before-1'], [2, 'before-2']])
    await admin.query(`UPDATE ${TABLE} SET value = 'committed-1' WHERE id = 1;`)

    const incomplete = await harness.connect()
    await incomplete.begin()
    await incomplete.query(`UPDATE ${TABLE} SET value = 'pending-2' WHERE id = 2;`)
    incomplete.destroy()

    await harness.crash()
    await harness.start()
    const recovered = await harness.connect()
    try {
      assert.deepEqual(await selectValues(recovered), ['committed-1', 'before-2'],
        '恢复应保留已提交版本，并用日志撤销未完成 UPDATE')
    } finally {
      await recovered.close()
      await admin.close()
    }
  })
})

test('切换到 MVCC 后旧表仍可读取和写入，新表自动获得版本字段', OPTIONS, async () => {
  const harness = new ObserverHarness({ transactionModel: 'vacuous' })
  try {
    await harness.start()
    const legacy = await createFixture(harness, TABLE)
    await insertRows(legacy, TABLE, [[1, 'legacy']])
    await legacy.close()

    await harness.stop()
    harness.transactionModel = 'mvcc'
    await harness.start()
    const upgraded = await harness.connect()
    try {
      assert.deepEqual(await selectValues(upgraded), ['legacy'])
      await upgraded.query(`UPDATE ${TABLE} SET value = 'still-readable' WHERE id = 1;`)
      await upgraded.query(`INSERT INTO ${TABLE} VALUES (2, 'new-row');`)
      assert.deepEqual(await selectValues(upgraded), ['still-readable', 'new-row'])
    } finally {
      await upgraded.close()
    }
  } catch (error) {
    error.message = `${error.message}\n\nObserver tail:\n${harness.tailLogs(80)}`
    throw error
  } finally {
    await harness.cleanup()
  }
})
