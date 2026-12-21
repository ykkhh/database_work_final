import assert from 'node:assert/strict'
import {randomBytes} from 'node:crypto'
import {readFile} from 'node:fs/promises'
import {splitSqlScript} from '../server/sql-script.js'

// Live test. The test owns only this newly created database.
const origin = process.env.STUDIO_URL || 'http://127.0.0.1:5173'
const db = 'qa_' + randomBytes(7).toString('hex')
async function post(path, payload) {
  const res = await fetch(origin + path, {method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(payload)})
  const data = await res.json()
  if (!res.ok || data.error || data.results?.some(r=>r.error)) {
    throw Error(data.error || data.results?.find(r=>r.error)?.error || 'HTTP ' + res.status)
  }
  return data
}
const sql = (statement,database=db) => post('/api/query',{sql:statement,database})
const rows = async stmt => (await sql(stmt)).rows
const report = check => console.log('PASS ' + check)
await sql('CREATE DATABASE ' + db + ';','sys')
try {
  const source = await readFile(new URL('../examples/shop-miniob.sql',import.meta.url),'utf8')
  assert.ok(splitSqlScript(source).length > 20)
  const shop = await post('/api/semantic/sample', { database: db })
  assert.equal(shop.insertedRows, 1934)
  assert.equal((await post('/api/semantic/sample', { database: db })).insertedRows, 0)
  const shopPlan = await post('/api/semantic/plan', { database: db, source: shop.source, rule: '配送延误' })
  assert.deepEqual([shopPlan.totalRows, shopPlan.candidateRows], [480, 265])
  for (const statement of splitSqlScript(source).filter(item => /^SELECT/i.test(item.sql))) await sql(statement.sql)
  report('完整电商样例及已有建表、插入、连接和子查询')
  const duplicate = await post('/api/join-audit',{database:db,
    sql:'SELECT SUM(o.total_amount_cents) FROM orders o JOIN order_items i ON i.order_id=o.id;'})
  assert.deepEqual(duplicate.audit.steps.map(s=>s.rows),[480,798])
  assert.equal(duplicate.audit.steps[1].example.orderNo,'ORD20240101002')
  assert.deepEqual(duplicate.audit.steps[1].example.matches.map(row=>Number(row[0])).sort(),[2,3])
  assert.equal(duplicate.audit.baseline,'87406400')
  assert.deepEqual(duplicate.audit.choices.map(c=>c.cents),['47563000','47563000'])
  for (const choice of duplicate.audit.choices) assert.equal(String((await rows(choice.sql))[0][0]),choice.cents)
  // Keep the original three-way check bounded on MiniOB's nested-loop executor.
  const original = await post('/api/join-audit',{database:db,
    sql:'SELECT SUM(o.total_amount_cents) FROM orders o JOIN users u ON o.user_id=u.id JOIN order_items i ON i.order_id=o.id WHERE o.id <= 48 AND u.id <= 18 AND i.id <= 68;'})
  assert.deepEqual(original.audit.steps.map(s=>s.rows),[48,48,68])
  assert.equal(original.audit.baseline,'16555300')
  assert.deepEqual(original.audit.choices.map(c=>c.cents),['10122500','10122500'])
  report('订单 JOIN 的重复步骤、真实订单明细及两种口径的修正 SQL')
  assert.equal((await rows('DESC order_items FULL;')).some(row=>row.includes('orders.id')), shop.foreignKeys)
  assert.equal((await sql('DESC order_items;')).columns.length,3)
  if (shop.foreignKeys) await assert.rejects(sql('INSERT INTO order_items VALUES (900, 999, 1, 1, 9);'))
  assert.equal((await rows('SELECT id FROM order_items WHERE id=900;')).length,0)
  report(shop.foreignKeys ? '网关可区分主外键，拒绝孤儿写入，裸 DESC 保持原有格式' : '商城样例兼容无外键模式，裸 DESC 保持原有格式')
  await sql('CREATE TABLE movement (id INT, team INT NULL, period INT, amount INT, PRIMARY KEY(id));')
  const records = Array.from({length:161},(_,i)=>[i,i%12 === 0 ? null : i%19,i%7,(i*97)%23-7])
  await sql(records.map(([id,team,p,a])=>'INSERT INTO movement VALUES ('+[id,team ?? 'NULL',p,a].join(',')+');').join('\n'))
  const full = await rows('SELECT id, amount, team FROM movement ORDER BY amount DESC, team ASC;')
  assert.equal(full.length,records.length)
  for (const k of [0,1,9,16,160,161,200]) {
    assert.deepEqual(await rows('SELECT id, amount, team FROM movement ORDER BY amount DESC, team ASC LIMIT '+k+';'), full.slice(0,k))
  }
  report('真实 SQL 的稳定 Top-K 等价于完整排序后截取，覆盖 NULL、重复和边界')
  const expected = new Map()
  for (const [,team,period,amount] of records) {
    const key = JSON.stringify([team,period])
    expected.set(key,(expected.get(key)||0)+amount)
  }
  const actual = await rows('SELECT team, period, SUM(amount) AS amount FROM movement GROUP BY team, period;')
  assert.equal(actual.length,expected.size)
  for (const [team,p,a] of actual) {
    const key = JSON.stringify([team == null ? null : Number(team),Number(p)])
    assert.equal(Number(a),expected.get(key)); expected.delete(key)
  }
  assert.equal(expected.size,0)
  report('超过采样阈值的分组，逐组核对整数及空键')
  const args = {database:db,table:'movement',dimension:'team',period:'period',metric:'amount',
    baseStart:'0',baseEnd:'2',currentStart:'3',currentEnd:'6'}
  const {comparison} = await post('/api/compare',args)
  const base = records.reduce((sum,[,,p,a])=>sum+(p<=2?a:0),0)
  const current = records.reduce((sum,[,,p,a])=>sum+(p>=3?a:0),0)
  assert.equal(Number(comparison.base),base)
  assert.equal(Number(comparison.current),current)
  assert.equal(comparison.drivers.reduce((sum,r)=>sum+Number(r.delta),0),current-base)
  report('使用真实网关和数据库核对两期合计及贡献和')
  await sql('ALTER TABLE movement RENAME COLUMN amount TO revenue;')
  await sql('UPDATE movement SET revenue=123 WHERE id=1;')
  assert.equal(Number((await rows('SELECT revenue FROM movement WHERE id=1;'))[0][0]),123)
  await sql('DELETE FROM movement;')
  assert.equal(Number((await rows('SELECT COUNT(*) FROM movement;'))[0][0]),0)
  report('修改原表字段、修改记录、清空并保留表')
  const teaching = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
  const study = { database: db, minAmount: 500, budgetTokens: 8192, rule: teaching.rule }
  const seeded = await post('/api/semantic/sample', { database: db, sample: 'reviews' })
  assert.equal(seeded.inserted, 12)
  assert.equal((await post('/api/semantic/sample', { database: db, sample: 'reviews' })).inserted, 0)
  const plan = await post('/api/semantic/plan', study)
  assert.equal(plan.totalRows, 12)
  assert.equal(plan.candidateRows, 9)
  assert.match(plan.plan.join('\n'), /SemanticFilter/)
  assert.match(plan.plan.join('\n'), /INDEX_SCAN/)
  const none = await post('/api/semantic/run', { ...study, minAmount: 99999, budgetTokens: 0 })
  assert.deepEqual(none.orders, [])
  assert.equal(none.stats.providerCalls, 0)
  report('履约案例重复载入、真实物理计划、金额范围索引、零候选零模型调用')
  if (process.env.SEMANTIC_LIVE === '1') {
    const first = await post('/api/semantic/run', study)
    assert.equal(first.stats.candidates, 9)
    assert.ok(first.stats.providerCalls > 0)
    assert.equal(first.stats.matched, first.orders.length)
    const hot = await post('/api/semantic/run', { ...study, budgetTokens: 0 })
    assert.deepEqual(hot.orders, first.orders)
    assert.equal(hot.stats.cacheHits, 9)
    assert.equal(hot.stats.providerCalls, 0)
    console.log(JSON.stringify({ qualified: first.orders.map(o => o.id), stats: first.stats, warm: hot.stats }))
    report('同一数据上实测 MiniOB → 模型桥 → DeepSeek 的冷查询与零预算缓存重跑')
  }
} finally { await sql('DROP DATABASE ' + db + ';','sys') }
