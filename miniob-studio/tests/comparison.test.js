import assert from 'node:assert/strict'
import test from 'node:test'
import { compareGroups } from '../server/compare-groups.js'
import { analyzeDatabase } from '../server/datachat.js'
import { describeResult, chartOptions } from '../shared/result-charts.js'

const schema = [{ table: 'sales', columns: [
  { name: 'product', type: 'chars' }, { name: 'day', type: 'dates' }, { name: 'amount', type: 'floats' },
  { name: 'status', type: 'ints' }, { name: 'password', type: 'chars' },
] }]
const args = { table: 'sales', dimension: 'product', period: 'day', metric: 'amount',
  baseStart: '2025-01-01', baseEnd: '2025-01-31', currentStart: '2025-02-01', currentEnd: '2025-02-28' }
const rows = [['A','2025-01-01','0.1'], ['A','2025-01-31','0.2'], ['A','2025-02-28','0.3'],
  ['B','2025-01-15','10'], ['C','2025-02-20','10'], [null,'2025-01-18','1e-3']]
const result = data => ({ columns: ['product','day','amount'], rows: data, truncated: false })

test('完整分组的贡献之和与净变化相符，保留新增、消失和 NULL 分组', async () => {
  let count = 0
  const answer = await compareGroups(schema, args, async ({ sql }) => {
    count++
    assert.match(sql, /SUM\(amount\).*GROUP BY product, day;/)
    return result(rows)
  })
  assert.equal(count, 1)
  const c = answer.comparison
  assert.deepEqual([c.base,c.current,c.delta], ['10.301','10.3','-0.001'])
  assert.deepEqual(c.drivers.map(r => [r.key,r.delta,r.presence]), [
    ['B','-10','仅基期出现'],['C','10','本期新增'],[null,'-0.001','仅基期出现'],['A','0','两期均有']])
})
test('区间可倒序比较、计数可处理空集', async () => {
  const { comparison } = await compareGroups(schema, { ...args, period:'status', metric:'*',
    baseStart:2,baseEnd:3,currentStart:0,currentEnd:1 }, async ({ sql }) => {
    assert.match(sql, /COUNT\(\*\)/)
    return result([])
  })
  assert.equal(comparison.delta, '0')
  assert.deepEqual(comparison.drivers, [])
})
test('拒绝重叠、非法日期、敏感或不存在的字段，在执行 SQL 前返回', async () => {
  for (const changes of [{ currentStart:'2025-01-31' }, { baseStart:'2025-02-30' }, { metric:'day' },
    { dimension:'password' }, { dimension:'product; DROP TABLE sales' }, { table:'unknown' }, { period:'product' }]) {
    let called = false
    await assert.rejects(compareGroups(schema, {...args,...changes}, () => { called = true }), { status:422 })
    assert.equal(called,false)
  }
})
test('截断、全空合计或越界结果不产生归因', async () => {
  for (const invalid of [{...result(rows),truncated:true},result([['A','2025-01-01',null]]),
    result([['A','2026-01-01','1']])]) {
    await assert.rejects(compareGroups(schema,args,async () => invalid), { status:422 })
  }
})
test('DataChat 调用实际工具，模型只看前八组，用户获得全部可复算的明细', async t => {
  const driverRows = Array.from({ length:15 }, (_,i) => ['product_' + i,'2025-02-01',String(i)])
  let rounds = 0
  t.mock.method(globalThis, 'fetch', async (_, opts) => {
    const req = JSON.parse(opts.body)
    if (rounds++ === 0) {
      assert.ok(req.tools.some(tool => tool.function.name === 'compare_groups'))
      return Response.json({ choices:[{ finish_reason:'tool_calls',message:{tool_calls:[{id:'call_1',type:'function',
        function:{name:'compare_groups',arguments:JSON.stringify(args)}}]}}] })
    }
    const output = JSON.parse(req.messages.at(-1).content)
    assert.equal(output.groups,15)
    assert.equal(output.drivers.length,8)
    assert.equal(output.delta,'105')
    return Response.json({choices:[{finish_reason:'stop',message:{content:'本期合计增加 105。'}}]})
  })
  const answer = await analyzeDatabase({key:'fixture',model:'fixture'},{schema,question:'比较两期'},async () => result(driverRows))
  assert.equal(answer.queries[0].comparison.drivers.length,15)
  assert.equal(answer.queries[0].result.rows.length,15)
  assert.equal(rounds,2)
})
test('类别图保留重复标签、正负号与 SQL 顺序，折线按日期排序', () => {
  const schema = describeResult({columns:['类别','值'],rows:[['重复',5],['重复',-2],['<b>',0]]})
  const { xAxis, yAxis, series: [bars] } = chartOptions('bar', ...schema.fields, schema, 3)
  assert.equal(xAxis.type, 'value')
  assert.equal(yAxis.inverse, true)
  assert.deepEqual(yAxis.data, ['重复', '重复', '<b>'])
  assert.deepEqual(bars.data.map(item => item.value), [5, -2, 0])
  assert.notEqual(bars.data[0].itemStyle.color, bars.data[1].itemStyle.color)
  const dates = describeResult({columns:['d','n'],rows:[['2025-02-01',2],['2025-01-01',1]]})
  const line = chartOptions('line', ...dates.fields, dates, 2).series[0]
  assert.deepEqual(line.data.map(([, y]) => y), [1, 2])
})

test('直方图保留全部非空数值，热力图跳过无法计算的相关系数', () => {
  const schema = describeResult({columns:['a','b'],rows:[[1,null],[2,4],[null,8],[4,null]]})
  const histogram = chartOptions('histogram', schema.fields[0], null, schema, 4)
  assert.deepEqual(histogram.series[0].data, [2, 1])
  assert.equal(histogram.xAxis.data.at(-1).slice(-1), ']')
  const heatmap = chartOptions('heatmap', null, null, schema, 4)
  assert.deepEqual(heatmap.series[0].data.map(point => point.value), [[0, 0, 1], [1, 1, 1]])
})

function histogramFor(values) {
  const schema = describeResult({ columns: ['amount_cents'], rows: values.map(value => [value]) })
  const options = chartOptions('histogram', schema.fields[0], null, schema, values.length)
  return { labels: options.xAxis.data, counts: options.series[0].data }
}

test('直方图按标注的左闭右开区间计数，最后一箱包含最大值', () => {
  assert.deepEqual(histogramFor([1, 2, 3]), { labels: ['[1, 2)', '[2, 3]'], counts: [1, 2] })
  assert.deepEqual(histogramFor(['50002', '50001', '50000', '50001']).counts, [1, 3])
  assert.deepEqual(histogramFor(['0.1', '0.3', '0.5']), { labels: ['[0.1, 0.3)', '[0.3, 0.5]'], counts: [1, 2] })
  assert.deepEqual(histogramFor([-3, -2, -1, 0, 1, 2, 3]).counts, [2, 2, 3])
})

test('大额相近分值的区间端点和单值标签保留精度', () => {
  assert.deepEqual(histogramFor([1000001, 1000002, 1000003, 1000004]), {
    labels: ['[1,000,001, 1,000,002.5)', '[1,000,002.5, 1,000,004]'], counts: [2, 2],
  })
  assert.deepEqual(histogramFor([1000001, null, 1000001]), { labels: ['1,000,001'], counts: [2] })
})

test('直方图覆盖正负极值，相邻浮点数之间不生成空宽区间', () => {
  const extreme = histogramFor([-Number.MAX_VALUE, 0, Number.MAX_VALUE])
  assert.deepEqual(extreme.counts, [1, 2])
  assert.doesNotMatch(extreme.labels.join(''), /NaN|∞|Infinity/)
  assert.deepEqual(histogramFor([1, 1 + Number.EPSILON]), { labels: ['[1, 1.0000000000000002]'], counts: [2] })
})

test('组合图按日期对齐两轴，仅换算金额，原始行保持不变', () => {
  const rows = [['2025-02-01',15050,6],['2025-01-01',12000,4]]
  const schema = describeResult({columns:['day','SUM(total_amount_cents)','COUNT(price_cents)'],rows})
  const {series} = chartOptions('combo',schema.fields[0],schema.fields[1],schema,2,{y2:2})
  assert.deepEqual(series[0].data,[120,150.5])
  assert.deepEqual(series[1].data,[4,6])
  assert.equal(series[1].yAxisIndex,1)
  assert.equal(rows[0][1],15050)
  const donut = chartOptions('donut',schema.fields[0],schema.fields[1],schema,2,{})
  assert.equal(donut.title.text,'¥270.50')
  assert.match(donut.legend.formatter('2025-02-01'),/55.6%/)
})

test('面积图含峰值与均值，散点趋势忽略空值和常数横轴', () => {
  const schema = describeResult({columns:['x','y'],rows:[[1,3],[2,5],[3,7],[4,null]]})
  const render = type => chartOptions(type,...schema.fields,schema,4).series[0]
  assert.equal(render('area').markPoint.data[0].type,'max')
  assert.equal(render('area').markLine.data[0].type,'average')
  assert.deepEqual(render('scatter').markLine.data[0].map(p=>p.coord),[[1,3],[3,7]])
  schema.fields[0].values.fill(2)
  assert.equal(render('scatter').markLine,undefined)
})
