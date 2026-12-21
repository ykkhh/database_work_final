import { test } from 'node:test'
import assert from 'node:assert/strict'
import { orderFixture } from './order-fixture.js'
import { splitSqlScript } from '../server/sql-script.js'

test('商城的订单、服务月份、商品单价和逐单金额一致', t => {
  const {db} = orderFixture()
  t.after(() => db.close())
  assert.deepEqual(db.prepare('PRAGMA foreign_key_check').all(), [])
  assert.equal(db.prepare('SELECT COUNT(DISTINCT order_month) AS n FROM order_service').get().n, 36)
  assert.deepEqual(db.prepare(`SELECT o.id FROM orders o
    LEFT JOIN order_items i ON i.order_id = o.id
    LEFT JOIN products p ON p.id = i.product_id
    LEFT JOIN order_service s ON s.id = o.id
    GROUP BY o.id
    HAVING COUNT(i.id) = 0 OR s.id IS NULL OR substr(o.created_at,1,7) <> substr(s.order_month,1,7)
       OR SUM(i.quantity * i.unit_price_cents) <> o.total_amount_cents
       OR MAX(i.unit_price_cents <> p.price_cents) = 1`).all(), [])
})

test('大脚本仅增加 INSERT 容量，保留错误定位和总量上限', () => {
  const inserts = 'INSERT INTO t VALUES (1);\n'.repeat(2300)
  const selects = 'SELECT 1;\n'.repeat(200)
  const statements = splitSqlScript(inserts + selects)
  assert.equal(statements.at(-1).line, 2500)
  assert.throws(() => splitSqlScript(inserts + selects + 'INSERT INTO t VALUES (2);'), /2500/)
  assert.throws(() => splitSqlScript(selects + 'SELECT 2;'), /200/)
})
