import test from 'node:test'
import assert from 'node:assert/strict'
import { ObserverHarness, isConflict } from './support/observer-harness.mjs'

async function fixture(t, withKey = true) {
  const h = new ObserverHarness()
  t.after(() => h.cleanup())
  await h.start()
  const a = await h.connect()
  await a.query('CREATE TABLE parents (id INT, v INT, PRIMARY KEY (id));')
  await a.query('CREATE TABLE children (id INT, pid INT NULL, PRIMARY KEY (id)' +
    (withKey ? ', FOREIGN KEY (pid) REFERENCES parents (id)' : '') + ');')
  return { h, a, b: await h.connect() }
}

const fk = /FOREIGN_KEY_VIOLATION/
const add = 'ALTER TABLE children ADD FOREIGN KEY (pid) REFERENCES parents (id);'

test('MVCC 外键校验事务内的父子写入、回滚、更新和版本回收', async t => {
  const { a } = await fixture(t)
  await a.query("CREATE INDEX idx_pid ON children(pid);")
  await a.begin()
  await a.query('INSERT INTO parents VALUES (1, 0);')
  await a.query('INSERT INTO children VALUES (1, 1);')
  await a.rollback()
  await assert.rejects(a.query('INSERT INTO children VALUES (1, 1);'), fk)
  await a.query('INSERT INTO parents VALUES (1, 0);')
  await a.query('INSERT INTO children VALUES (1, 1);')
  await a.query('UPDATE parents SET v=2 WHERE id=1;')
  await a.query('VACUUM;')
  await assert.rejects(a.query('UPDATE parents SET id=2 WHERE id=1;'), fk)
  await assert.rejects(a.query('UPDATE children SET pid=2 WHERE id=1;'), fk)
  await assert.rejects(a.query('DELETE FROM parents;'), fk)
  await a.begin()
  await a.query('UPDATE children SET pid=NULL WHERE id=1;')
  await a.query('DELETE FROM parents;')
  await a.commit()
  await a.query('VACUUM;')
  assert.equal((await a.query('SELECT * FROM parents;')).length, 0)
})

test('MVCC 外键阻止并发插入和删除互相绕过，也检查旧快照之后的提交', async t => {
  const { a, b } = await fixture(t)
  await a.begin()
  await a.query('INSERT INTO parents VALUES (1, 0);')
  await assert.rejects(b.query('INSERT INTO children VALUES (1, 1);'), isConflict)
  await a.commit()
  await a.begin()
  await a.query('DELETE FROM parents;')
  await assert.rejects(b.query('INSERT INTO children VALUES (1, 1);'), isConflict)
  await a.rollback()
  await a.begin()
  await a.query('INSERT INTO children VALUES (1, 1);')
  await assert.rejects(b.query('DELETE FROM parents;'), isConflict)
  await a.rollback()
  await a.begin()
  await a.query('SELECT * FROM parents;')
  await b.query('INSERT INTO children VALUES (1, 1);')
  await assert.rejects(a.query('DELETE FROM parents;'), fk)
  await a.rollback()
  await a.begin()
  await a.query('SELECT * FROM parents;')
  await b.query('DELETE FROM children;')
  await b.query('DELETE FROM parents;')
  await assert.rejects(a.query('INSERT INTO children VALUES (2, 1);'), fk)
  await a.rollback()
})

test('ALTER 只校验当前版本，重启后仍然约束，支持移除', async t => {
  const { h, a, b } = await fixture(t, false)
  await a.query('INSERT INTO children VALUES (1, 9);')
  await assert.rejects(a.query(add), fk)
  await a.query('DELETE FROM children;')
  await a.query('INSERT INTO parents VALUES (2, 0);')
  await a.query('DELETE FROM parents;')
  await a.query('INSERT INTO children VALUES (2, 2);')
  await assert.rejects(a.query(add), fk)
  await a.query('INSERT INTO parents VALUES (2, 0);')
  await a.query(add)
  await a.close()
  await b.close()
  await h.restart()
  const c = await h.connect()
  await assert.rejects(c.query('DELETE FROM parents;'), fk)
  await c.query('ALTER TABLE children DROP FOREIGN KEY (pid) REFERENCES parents (id);')
  await c.query('DELETE FROM parents;')
})

test('自引用允许指向自身，阻止删除仍有子节点的父节点', async t => {
  const { a } = await fixture(t)
  await a.query('CREATE TABLE tree (id INT, pid INT, PRIMARY KEY (id), FOREIGN KEY (pid) REFERENCES tree (id));')
  await a.query('INSERT INTO tree VALUES (1, 1);')
  await a.query('INSERT INTO tree VALUES (2, 1);')
  await assert.rejects(a.query('DELETE FROM tree WHERE id=1;'), fk)
  await a.query('DELETE FROM tree WHERE id=2;')
  await a.query('DELETE FROM tree WHERE id=1;')
})
