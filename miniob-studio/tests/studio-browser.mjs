import assert from 'node:assert/strict'
import { createRequire } from 'node:module'
import { spawn } from 'node:child_process'
import { once } from 'node:events'
import { fileURLToPath } from 'node:url'
import { compareGroups } from '../server/compare-groups.js'
import { orderFixture } from './order-fixture.js'

// Browser-level regression, with deterministic API fixtures. Run against a built Studio.
const require = createRequire(import.meta.url)
const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'playwright-core')
const server = process.env.STUDIO_URL ? null : spawn(process.execPath, ['server/index.js'], {
  cwd: fileURLToPath(new URL('..', import.meta.url)), env: {...process.env,WEB_PORT:'15177'}, stdio:['ignore','pipe','inherit'],
})
if (server) await Promise.race([once(server.stdout,'data'), once(server,'exit').then(() => { throw Error('测试站点启动失败') })])
const browser = await chromium.launch({ channel: process.env.BROWSER_CHANNEL || 'msedge', headless: true })
const orders = orderFixture()
try {
  const page = await browser.newPage({ viewport:{width:1360,height:900} })
  const errors = []
  page.on('pageerror', e => errors.push(e.message))
  const sales = [['id','ints','4','NO','PK','','TABLE'],['product','chars','12','NO','','','TABLE'],
    ['day','dates','4','NO','','','TABLE'],['amount','ints','4','NO','','','TABLE'],
    ['shop','ints','4','NO','FK','shops.id','TABLE']]
  const shops = [['id','ints','4','NO','PK','','TABLE']]
  const schema = [{table:'sales',columns:sales.map(([name,type]) => ({name,type}))}]
  const result = {columns:['product','day','amount'],rows:[
    ['机械键盘','2025-01-01','320'],['机械键盘','2025-02-01','380'],
    ['显示器','2025-01-01','240'],['显示器','2025-02-01','170'],
    ['扩展坞','2025-02-01','75'],['转接线','2025-01-01','35'],
  ],duration:1}
  const charts = {
    line: { type: 'line', x: 1, y: 2 },
    donut: { type:'donut', x:3, y:2, title:'销售额构成' },
    combo: { type:'combo', x:1, y:2, y2:3, title:'销售额与件数' },
    area: { type:'area', x:1, y:2, title:'销售额走势' },
    histogram: { type: 'histogram', x: 3 },
    heatmap: { type: 'heatmap' },
    scatter: { type: 'scatter', x: 2, y: 3 },
    bar: { type: 'bar', x: 0, y: 3 },
  }
  const statements = []
  await page.route('**/api/**', async route => {
    const req = route.request()
    const path = new URL(req.url()).pathname
    const body = req.postDataJSON() || {}
    let data
    if (path.startsWith('/api/datachat/history')) data = {turns:[]}
    if (path === '/api/catalog') data = {database:'sys',databases:['sys'],tables:['sales','shops'],endpoint:'fixture'}
    if (path === '/api/semantic/definitions') data = { definitions: [] }
    if (path === '/api/ask' && body.question === '比较两期销量差异') {
      const answer = await compareGroups(schema, {
        table:'sales', dimension:'product', period:'day', metric:'amount',
        baseStart:'2025-01-01', baseEnd:'2025-01-31', currentStart:'2025-02-01', currentEnd:'2025-02-28',
      }, async () => result)
      data = { queries: [answer] }
    } else if (path === '/api/ask' && body.question.startsWith('SELECT SUM(o.total_amount_cents)')) {
      data = { queries: [await orders.audit(body.question)] }
    } else if (path === '/api/ask') data = {
      message: '## 查询结论\n\n销量合计为 **1220**。\n\n- 使用 `amount`\n\n| 指标 | 数值 |\n| --- | ---: |\n| 合计 | 1220 |\n\n```sql\nSELECT SUM(amount) FROM sales;\n```\n\n<span>原始标记</span>',
      queries: [{ sql: 'SELECT invalid_column FROM sales;', result: {error:'SCHEMA_FIELD_NOT_EXIST'} },
        { sql: 'SELECT product, day, amount, units FROM sales;', purpose: '查询各商品每日销售额与销量',
        result: { ...result, columns: [...result.columns, 'units'], rows: result.rows.map((row, index) => [...row, index + 1]) },
        chart: charts[body.question] ?? charts.line }],
    }
    if (path === '/api/query') {
      statements.push(body.sql)
      data = /DESC|DESCRIBE|SHOW.*COLUMN/i.test(body.sql)
        ? {columns:['Field','Type','Length','Nullable','Key','References','Object'], rows:/shops/i.test(body.sql) ? shops : sales}
        : {columns:sales.map(r=>r[0]),rows:[['1','A','2025-01-01','50','3']],duration:1}
      data.database = body.database || 'sys'
    }
    assert.ok(data, 'unexpected endpoint ' + path)
    await route.fulfill({json:data})
  })
  await page.goto(process.env.STUDIO_URL || 'http://127.0.0.1:15177')
  await page.getByRole('button',{name:'表关联图',exact:true}).click()
  const relationGraph = page.getByRole('img', {name:'表与字段关系'})
  const relationArrow = relationGraph.locator('path[marker-end]')
  await relationArrow.waitFor({state:'visible'})
  assert.equal(await relationArrow.locator('title').textContent(), 'sales.shop → shops.id')
  assert.equal(await page.getByRole('dialog', {name:'表关联图'}).locator('ul').count(), 0)
  await page.getByRole('button',{name:'关闭',exact:true}).click()
  await page.locator('.tree-root').click({button:'right'})
  await page.locator('.object-menu').getByRole('button',{name:'新建表',exact:true}).click()
  await page.getByRole('dialog',{name:'新建表',exact:true}).getByText('数据库 sys',{exact:true}).waitFor()
  await page.getByLabel('表名',{exact:true}).fill('inventory')
  await page.getByLabel('字段 1 名称').fill('id')
  await page.getByRole('checkbox',{name:'主键'}).first().check()
  await page.getByRole('button',{name:'创建表',exact:true}).click()
  assert.ok(statements.some(sql=>/CREATE TABLE/i.test(sql) && /PRIMARY KEY/i.test(sql)))
  await page.getByRole('complementary',{name:'对象浏览器'}).getByRole('button',{name:'sales',exact:true}).click({button:'right'})
  await page.getByRole('button',{name:'设计表',exact:true}).click()
  const dialog = page.getByRole('dialog',{name:'设计表',exact:true})
  const managerTabs = await dialog.getByRole('navigation', {name:'表设计页面'}).getByRole('button').allTextContents()
  assert.deepEqual(managerTabs.map(label => label.trim()), ['字段', '外键'])
  await dialog.getByRole('textbox',{name:'字段名 amount',exact:true}).fill('total')
  await dialog.getByRole('textbox',{name:'字段名 product',exact:true}).fill('product_name')
  assert.ok(!statements.some(sql => /RENAME COLUMN/i.test(sql)))
  await dialog.getByRole('button',{name:'保存',exact:true}).click()
  await dialog.waitFor({state:'hidden'})
  assert.ok(statements.some(sql => /ALTER TABLE sales RENAME COLUMN amount TO total/i.test(sql)))
  assert.ok(statements.some(sql => /ALTER TABLE sales RENAME COLUMN product TO product_name/i.test(sql)))
  const clearDialog = page.getByRole('dialog', {name:'清空表',exact:true})
  await page.getByRole('complementary',{name:'对象浏览器'}).getByRole('button',{name:'sales',exact:true}).click({button:'right'})
  await page.getByRole('button',{name:'清空表',exact:true}).click()
  await clearDialog.getByText('sys.sales', {exact:true}).waitFor()
  await clearDialog.getByRole('button',{name:'取消',exact:true}).click()
  assert.ok(!statements.includes('DELETE FROM sales;'))
  await page.getByRole('complementary',{name:'对象浏览器'}).getByRole('button',{name:'sales',exact:true}).click({button:'right'})
  await page.getByRole('button',{name:'清空表',exact:true}).click()
  await clearDialog.getByRole('button',{name:'确认清空',exact:true}).click()
  await clearDialog.waitFor({state:'hidden'})
  assert.ok(statements.includes('DELETE FROM sales;'))
  await page.getByRole('button',{name:'SQL 编辑器',exact:true}).click()
  await page.getByRole('button',{name:'新建查询',exact:true}).click()
  const editor = page.locator('.cm-content:visible')
  const script = 'SELECT id FROM sales;\nSELECT missing_field FROM sales;'
  await editor.fill(script)
  await editor.press('Control+Home')
  await editor.press('Shift+End')
  const submitted = page.waitForResponse(response => new URL(response.url()).pathname === '/api/query')
  await editor.press('Control+Enter')
  await submitted
  assert.equal(statements.at(-1), 'SELECT id FROM sales;')
  assert.equal(await editor.innerText(), script)
  await page.getByRole('button',{name:'DataChat',exact:true}).click()
  await page.getByRole('textbox', { name: '向 sys 提问' }).fill('查询销量并画图')
  await page.getByRole('button', { name: '发送', exact: true }).click()
  const markdown = page.locator('.assistant-markdown')
  await markdown.getByRole('heading', { name: '查询结论' }).waitFor()
  await markdown.getByRole('table').waitFor()
  assert.equal(await markdown.locator('strong').textContent(), '1220')
  assert.match(await markdown.locator('pre').textContent(), /SELECT SUM/)
  assert.equal(await markdown.locator('span').count(), 0, 'raw HTML remains text')
  assert.equal(await page.locator('.assistant-answer').count(),1)
  assert.doesNotMatch(await page.locator('.assistant-response').textContent(), /invalid_column|SCHEMA_FIELD_NOT_EXIST/)
  assert.equal(await page.locator('.sql-purpose').textContent(), '查询各商品每日销售额与销量')
  const requested = page.locator('.result-chart').first()
  await requested.locator('.chart-plot svg').waitFor()
  assert.equal(await requested.getByRole('combobox').count(), 0)
  assert.match(await requested.locator('figcaption').textContent(), /按 day 查看 amount折线图/)
  if (process.env.DATACHAT_SCREENSHOT) {
    await markdown.locator('..').screenshot({ path: process.env.DATACHAT_SCREENSHOT })
  }
  await page.getByText('生成的 SQL', { exact: true }).click()
  await page.getByLabel('生成的 SQL', { exact: true }).waitFor()
  await page.getByText('生成的 SQL', { exact: true }).click()
  assert.equal(await page.getByText('对比两期，找出变化最大的分组',{exact:true}).count(),0)
  assert.equal(await page.getByText('重复计数侦探 · 核查订单 JOIN',{exact:true}).count(),0)
  const ask = async question => {
    await page.getByRole('textbox', { name: '向 sys 提问' }).fill(question)
    await page.getByRole('button', { name: '发送', exact: true }).click()
  }
  await ask('比较两期销量差异')
  const card = page.getByRole('region',{name:'两期分组贡献'})
  await card.getByText('+30',{exact:true}).waitFor()
  await card.getByText('仅基期出现').waitFor()
  if (process.env.CONTRIBUTION_SCREENSHOT) await card.screenshot({path:process.env.CONTRIBUTION_SCREENSHOT})
  const comparisonTurn = card.locator('xpath=ancestor::article[contains(@class, "assistant-turn")]')
  assert.equal(await comparisonTurn.getByRole('button', { name: '图表', exact: true }).count(), 0)
  for (const [type, title] of Object.entries({ donut:'销售额构成', combo:'销售额与件数', area:'销售额走势', histogram:'units 的分布', heatmap:'相关性热力图', scatter:'按 amount 查看 units', bar:'按 product 查看 units' })) {
    await ask(type)
    const chart = page.locator('.assistant-turn').filter({hasText:type}).last().locator('.result-chart')
    await chart.locator('.chart-plot svg').waitFor()
    assert.ok((await chart.locator('figcaption').textContent()).includes(title))
    assert.equal(await chart.locator('select').count(), 0)
    if (type === 'bar' && process.env.CHART_SCREENSHOT) await chart.screenshot({path:process.env.CHART_SCREENSHOT})
  }
  await ask('SELECT SUM(o.total_amount_cents) FROM orders o\nJOIN users u ON u.id = o.user_id\nJOIN order_items i ON i.order_id = o.id;')
  const auditCard = page.getByRole('region',{name:'重复计数诊断'})
  await auditCard.getByText(/ORD20240101002/).waitFor()
  await auditCard.getByRole('radio',{name:'订单总额'}).check()
  await auditCard.getByRole('heading',{name:/订单总额 · ¥475,630.00/}).waitFor()
  await auditCard.getByRole('radio',{name:'商品明细小计'}).check()
  await auditCard.getByRole('heading',{name:/商品明细小计 · ¥475,630.00/}).waitFor()
  if (process.env.AUDIT_SCREENSHOT) {
    await page.setViewportSize({width:1360,height:1500})
    await auditCard.screenshot({path:process.env.AUDIT_SCREENSHOT})
  }
  await auditCard.getByRole('button',{name:'在编辑器打开修正 SQL'}).click()
  await page.locator('.cm-content:visible').filter({hasText:'SUM(quantity * unit_price_cents)'}).first().waitFor()
  assert.deepEqual(errors,[])
  console.log('PASS browser: table tools, SQL selection shortcut, period comparison, Markdown, ECharts, order evidence, both grains and corrected SQL editor.')
} finally { orders.db.close(); await browser.close(); server?.kill() }
