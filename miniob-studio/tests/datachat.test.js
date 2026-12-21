import assert from 'node:assert/strict'
import test from 'node:test'
import { normalizeSchemaRows } from '../server/api.js'
import { analyzeDatabase, DATACHAT_LIMITS } from '../server/datachat.js'

test('完整 DESC 元数据被规范化，旧版三列表结构仍可兼容', () => {
  assert.deepEqual(normalizeSchemaRows([
    ['id', 'ints', '4', 'NO', 'PK', '', 'TABLE'],
    ['shop', 'ints', '4', 'YES', 'FK', 'shops.id, shops.legacy_id', 'TABLE'],
  ]), [
    { name: 'id', type: 'ints', length: '4', nullable: false, key: 'PK', references: [], object: 'TABLE' },
    { name: 'shop', type: 'ints', length: '4', nullable: true, key: 'FK', references: ['shops.id', 'shops.legacy_id'], object: 'TABLE' },
  ])
  assert.deepEqual(normalizeSchemaRows([['amount', 'ints', '4']]), [
    { name: 'amount', type: 'ints', length: '4', nullable: null, key: '', references: [], object: 'TABLE' },
  ])
})

test('DataChat 获得完整约束、多查询历史和受限结果诊断', async t => {
  let round = 0
  t.mock.method(globalThis, 'fetch', async (_, options) => {
    const body = JSON.parse(options.body)
    if (round++ === 0) {
      const context = JSON.parse(body.messages[1].content)
      assert.equal(context.schema[0].columns[1].key, 'FK')
      assert.deepEqual(context.schema[0].columns[1].references, ['shops.id'])
      assert.equal(context.history[0].queries.length, 2)
      assert.equal(context.history[0].queries[1].resultTruncated, true)
      return Response.json({ choices: [{ finish_reason: 'tool_calls', message: { tool_calls: [{
        id: 'query-1', type: 'function', function: { name: 'run_sql', arguments: '{"sql":"SELECT amount FROM sales;","purpose":"查询销售金额"}' },
      }] } }] })
    }
    const tool = JSON.parse(body.messages.at(-1).content)
    assert.equal(tool.durationMs, 17)
    assert.equal(tool.resultTruncated, true)
    assert.equal(tool.previewLimited, false)
    return Response.json({ choices: [{ finish_reason: 'stop', message: { content: '查询完成。' } }] })
  })

  const schema = [{
    table: 'sales', object: 'TABLE', columns: [
      { name: 'id', type: 'ints', nullable: false, key: 'PK', references: [] },
      { name: 'shop', type: 'ints', nullable: false, key: 'FK', references: ['shops.id'] },
      { name: 'amount', type: 'ints', nullable: false, key: '', references: [] },
    ],
  }]
  const history = [{
    question: '前一个问题', message: '上一轮结论', sql: 'SELECT shop FROM sales;',
    queries: [
      { sql: 'SELECT id FROM sales;', chart: null, rowCount: 2, resultTruncated: false, error: false },
      { sql: 'SELECT shop FROM sales;', chart: { type: 'bar', x: 0, y: 1 }, rowCount: 1000, resultTruncated: true, error: false },
    ],
  }]
  const answer = await analyzeDatabase(
    { key: 'fixture', model: 'fixture' },
    { schema, question: '继续分析', history },
    async () => ({ columns: ['amount'], rows: [['1']], truncated: true, duration: 17 }),
  )
  assert.equal(answer.message, '查询完成。', JSON.stringify(answer))
  assert.equal(answer.queries[0].purpose, "查询销售金额")
  assert.deepEqual(answer.limits, DATACHAT_LIMITS)
})

test('查询错误把受控诊断返回给模型，并阻止第九次 SQL', async t => {
  let round = 0
  let executions = 0
  t.mock.method(globalThis, 'fetch', async (_, options) => {
    const body = JSON.parse(options.body)
    if (round < 9) {
      const index = round++
      const calls = [{
        id: `query-${index}`, type: 'function',
        function: { name: 'run_sql', arguments: JSON.stringify({ sql: `SELECT ${index};` }) },
      }]
      return Response.json({ choices: [{ finish_reason: 'tool_calls', message: { tool_calls: calls } }] })
    }
    const outputs = body.messages.filter(message => message.role === 'tool').map(message => JSON.parse(message.content))
    assert.equal(outputs[0].diagnostic.code, 'SCHEMA_TABLE_NOT_EXIST')
    assert.equal(outputs[0].diagnostic.extra, undefined)
    assert.equal(outputs[7].diagnostic.code, 'SCHEMA_TABLE_NOT_EXIST')
    assert.match(outputs[8].error, /次数上限/)
    return Response.json({ choices: [{ finish_reason: 'stop', message: { content: '请先核对表名。' } }] })
  })

  const answer = await analyzeDatabase(
    { key: 'fixture', model: 'fixture' },
    { schema: [{ table: 'sales', columns: [{ name: 'id', type: 'ints' }] }], question: '查询' },
    async () => {
      executions++
      return {
        columns: [], rows: [], truncated: false, duration: 3,
        error: 'SCHEMA_TABLE_NOT_EXIST',
        diagnostic: { source: 'miniob', code: 'SCHEMA_TABLE_NOT_EXIST', extra: 'do not expose' },
      }
    },
  )
  assert.equal(executions, 8)
  assert.equal(answer.message, '请先核对表名。')
  assert.equal(answer.queries.length, 8)
})

test('模型选择图表与统计字段，缺失或不适用的轴返回纠正提示', async t => {
  const choices = [
    { type: 'bar', x: 'city' },
    { type: 'line', x: 'day', y: 'city' },
    { type: 'scatter', x: 'amount', y: 'amount' },
    { type: 'histogram', x: 'missing' },
    { type: 'histogram', x: 'amount' },
  ]
  let round = 0
  t.mock.method(globalThis, 'fetch', async (_, options) => {
    const messages = JSON.parse(options.body).messages
    const last = messages.at(-1)
    if (round > 1) {
      const output = JSON.parse(last.content)
      if (round > choices.length) {
        assert.equal(output.chart, 'histogram')
        return Response.json({ choices: [{ finish_reason: 'stop', message: { content: '金额分布' } }] })
      }
      assert.match(output.error, /候选字段/)
      assert.ok(output.x.includes('amount'))
    }
    const name = round ? 'visualize_result' : 'run_sql'
    const args = round ? { query: 1, ...choices[round - 1] } : { sql: 'SELECT city, day, units, amount FROM sales;' }
    const call = { id: String(++round), type: 'function', function: { name, arguments: JSON.stringify(args) } }
    return Response.json({ choices: [{ finish_reason: 'tool_calls', message: { tool_calls: [call] } }] })
  })
  const answer = await analyzeDatabase({ key: 'fixture', model: 'fixture' }, { question: '看看金额分布' },
    async () => ({ columns: ['city','day','units','amount'], rows: [['上海','2025-01-01',3,50],['杭州','2025-01-02',6,180]] }))
  assert.equal(answer.message, '金额分布')
  assert.deepEqual(answer.queries[0].chart, { type: 'histogram', x: 3, y: undefined })
})

test('拒绝重复分类占比和重复指标组合图，保留模型修正的标题和第二指标', async t => {
  const calls = [
    {sql:'SELECT city, amount, units FROM sales;'},
    {query:1,type:'donut',x:'city',y:'amount',title:'城市占比'},
    {query:1,type:'combo',x:'city',y:'amount',y2:'amount',title:'销售额'},
    {query:1,type:'combo',x:'city',y:'amount',y2:'units',title:'金额与销量',yFormat:'cents'},
  ]
  let i = 0
  t.mock.method(globalThis, 'fetch', async (_, options) => {
    const last = JSON.parse(options.body).messages.at(-1)
    if (i === 2) assert.match(JSON.parse(last.content).error,/环形图/)
    if (i === 3) assert.match(JSON.parse(last.content).error,/y2/)
    if (i === calls.length) return Response.json({choices:[{finish_reason:'stop',message:{content:'已绘图'}}]})
    const name = i ? 'visualize_result' : 'run_sql'
    const call = {id:String(i+1),type:'function',function:{name,arguments:JSON.stringify(calls[i++])}}
    return Response.json({choices:[{finish_reason:'tool_calls',message:{tool_calls:[call]}}]})
  })
  const answer = await analyzeDatabase({key:'fixture',model:'fixture'},{question:'分析销售情况'},
    async () => ({columns:['city','amount','units'],rows:[['杭州',15000,3],['杭州',18000,4]]}))
  assert.equal(answer.message,'已绘图')
  assert.deepEqual(answer.queries[0].chart,{type:'combo',x:0,y:1,y2:2,title:'金额与销量',yFormat:'cents'})
})
