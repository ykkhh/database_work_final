import test from 'node:test'
import assert from 'node:assert/strict'
import { orderFixture } from './order-fixture.js'


import { auditOrderJoin } from '../server/join-audit.js'
import { analyzeDatabase } from '../server/datachat.js'

function fixture(t) {
  const f = orderFixture()
  t.after(()=>f.db.close())
  return f
}
const original = 'SELECT SUM(o.total_amount_cents) FROM orders o JOIN order_items i ON o.id = i.order_id'
test('项目订单按每步 JOIN 实查，被重复计算的两条明细可追溯',async t=>{
  const {audit}=fixture(t)
  const {audit:a}=await audit(original.replace('JOIN order_items','JOIN users u ON o.user_id = u.id JOIN order_items'))
  assert.deepEqual(a.steps.map(s=>s.rows),[480,480,798])
  assert.equal(a.steps[1].expandedOrders,0)
  const e=a.steps[2].example
  assert.deepEqual([e.orderNo,e.before,e.after],['ORD20240101002',1,2])
  assert.deepEqual(e.matches,[[2,2],[2,3]])
  assert.deepEqual([a.baseline,...a.choices.map(c=>c.cents)],['87406400','47563000','47563000'])
})
test('原过滤条件、同金额不同订单、无明细订单、订单折扣和后续扇出',async t=>{
  const {db,audit}=fixture(t)
  db.exec("UPDATE orders SET total_amount_cents=100 WHERE id IN (1,2); INSERT INTO orders(id,order_no,total_amount_cents,status,user_id) VALUES(501,'empty',100,1,1)")
  const {audit:a}=await audit(original+' WHERE o.id <= 2 AND i.quantity >= 1;')
  assert.equal(a.baseline,'300')
  assert.deepEqual(a.choices.map(c=>c.cents),['200','1009700'])
  const more=await audit(original+' JOIN products p ON p.category_id = i.product_id')
  assert.ok(more.audit.steps[2].expandedOrders>0)
  const direct=db.prepare('SELECT SUM(quantity*unit_price_cents) AS amount FROM order_items WHERE product_id IN (SELECT category_id FROM products)').get()
  assert.equal(more.audit.choices[1].cents,String(direct.amount))
})
test('空集保留 NULL，没有重复时不指认 JOIN',async t=>{
  const {audit}=fixture(t)
  const a=(await audit(original+' WHERE o.id = 900')).audit
  assert.deepEqual([a.baseline,a.choices[0].cents,a.duplicateOrders],[null,null,0])
  assert.equal((await audit(original+' WHERE o.id = 1')).audit.steps[1].example,undefined)
})
test('不支持的 SQL 或截断数据不会生成修正金额',async t=>{
  const {schema,batch}=fixture(t)
  for (const sql of [original+' LIMIT 1',original+'; DELETE FROM orders;',original.replace('JOIN','LEFT JOIN'),original+' WHERE o.id = 1 OR o.id = 2']) {
    await assert.rejects(auditOrderJoin(sql,schema,()=>assert.fail('不应执行')),{status:422})
  }
  await assert.rejects(auditOrderJoin(original,schema,async qs=>(await batch(qs)).map((r,i)=>({...r,truncated:i===1}))),{status:422})
})
test('DataChat 核查用户提交的语句并返回选择卡',async t=>{
  const {schema,audit}=fixture(t)
  let round=0
  t.mock.method(globalThis,'fetch',async(_,opts)=>{
    const body=JSON.parse(opts.body)
    if (round++===0) {
      assert.ok(body.tools.some(t=>t.function.name==='audit_order_join'))
      return Response.json({choices:[{finish_reason:'tool_calls',message:{tool_calls:[{id:'audit1',type:'function',
        function:{name:'audit_order_join',arguments:JSON.stringify({sql:original})}}]}}]})
    }
    assert.equal(JSON.parse(body.messages.at(-1).content).duplicateOrders,285)
    return Response.json({choices:[{finish_reason:'stop',message:{content:'请选择统计口径。'}}]})
  })
  const answer=await analyzeDatabase({key:'test',model:'test'},{question:original,schema},null,audit)
  assert.equal(answer.queries[0].audit.choices.length,2)
})
