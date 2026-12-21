import assert from 'node:assert/strict'
import { spawn } from 'node:child_process'
import { once } from 'node:events'
import { readFile } from 'node:fs/promises'
import { createRequire } from 'node:module'
import { fileURLToPath } from 'node:url'
import { prepareSemanticQuery } from '../shared/semantic-query.js'

const sample = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_MODULE || 'playwright-core')
const origin = process.env.STUDIO_URL || 'http://127.0.0.1:15179'
const server = process.env.STUDIO_URL ? null : spawn(process.execPath, ['server/index.js'], {
  cwd: fileURLToPath(new URL('..', import.meta.url)),
  env: { ...process.env, WEB_PORT: '15179', MINIOB_SEMANTIC_PROVIDER: '0' }, stdio: ['ignore', 'pipe', 'inherit'],
})
if (server) await Promise.race([once(server.stdout, 'data'), once(server, 'exit').then(() => { throw Error('测试站点启动失败') })])
let browser
try {
  browser = await chromium.launch({ channel: process.env.BROWSER_CHANNEL || 'msedge', headless: true })
  const page = await browser.newPage({ viewport: { width: 1440, height: 980 }, deviceScaleFactor: 1 })
  const errors = [], actions = []
  let loaded = false, connected = false, failRun = false, deferredPublication
  let planOrder = 'sql_first'
  const definitions = [{ name: 'delivery_delay', version: 1, status: 'PUBLISHED', rule: sample.rule, positive_example: '蛋糕错过了生日', negative_example: '只是担心会迟到', reference: '@delivery_delay:1' }]
  const otherDefinitions = [{ name: 'packaging', version: 1, status: 'DRAFT', rule: '另一个数据库的草稿', reference: '@packaging:1' }]
  page.on('pageerror', e => errors.push(e.message))
  await page.route('**/api/**', async route => {
    const path = new URL(route.request().url()).pathname
    if (path === '/api/catalog') {
      const database = new URL(route.request().url()).searchParams.get('database') || 'sys'
      return route.fulfill(connected ? { json: { database, databases: ['sys', 'other'], endpoint: 'fixture', tables: loaded ? ['orders'] : [] } }
        : { status: 502, json: { error: '测试实例离线' } })
    }
    const args = route.request().postDataJSON()
    actions.push(path)
    if (path === '/api/query') {
      assert.equal(args.database, 'other')
      assert.equal(args.sql, 'CLEAR DATABASE;')
      loaded = false
      otherDefinitions.length = 0
      return route.fulfill({ json: { database: 'other', rows: [], columns: [] } })
    }
    if (path === '/api/semantic/fields/load' || path === '/api/semantic/fields/save') {
      return route.fulfill({ json: { fields: ['review_text', 'order_no', 'city', 'customer_message', 'service_reply'], rules: args.rules || [], revision: null } })
    }
    if (path === '/api/semantic/definitions') return route.fulfill({ json: { definitions: args.database === 'other' ? otherDefinitions : definitions } })
    if (path === '/api/semantic/definitions/create') {
      definitions.push({ ...args, reference: '@' + args.name + ':' + args.version })
      return route.fulfill({ json: { ok: true } })
    }
    if (path === '/api/semantic/definitions/publish') {
      if (deferredPublication) await deferredPublication
      definitions.find(d => d.name === args.name && d.version === args.version).status = 'PUBLISHED'
      return route.fulfill({ json: { definitions } })
    }
    if (path === '/api/semantic/sample') { loaded = true; return route.fulfill({ json: { inserted: 12 } }) }
    assert.ok(['/api/semantic/plan', '/api/semantic/run', '/api/semantic/compare'].includes(path))
    if (!loaded) return route.fulfill({ status: 409, json: { error: '请先载入教学订单' } })
    const prepared = prepareSemanticQuery(args)
    const candidates = sample.orders.filter(order => order.amountCents > prepared.minCents)
    const orders = candidates.filter(order => order.delayComplaint)
    const plan = { ...prepared, totalRows: sample.orders.length, candidateRows: candidates.length,
      compareEstimate: {coldRuns:3,cacheRuns:1,maxProviderCalls:64,maxProviderRows:64,maxOutputTokens:4*args.budgetTokens,maxSourceRows:16,available:true},
      plan: ['SEMANTIC FILTER (browser test plan)', `SemanticFilter(optimizer=cascades_semantic, order=${planOrder}, batch=16, cache=reuse, candidates_est=9, calls_est=1, output_tokens_est=116, candidate_plans=12, expected_cost=160, risk_penalty=23, feedback_source=execution, feedback_samples=2, semantic_selectivity_est=0.5, semantic_variance=0.02)`] }
    if (!planOrder) plan.plan = ['SemanticDecision(candidate_costs=sql_first:b4:reuse/semantic_first:b16:bypass)']
    if (path.endsWith('plan')) return route.fulfill({ json: plan })
    if (path.endsWith('run') && failRun) return route.fulfill({ status: 422, json: { error: '本次判定未完成' } })
    if (path.endsWith('compare')) return route.fulfill({json:{consistent:true,comparisonScope:'界面测试专用：本页数据来自模拟 API，耗时与用量仅用于验证显示，不是真实模型性能测量。',runs:['逐行基线','优化执行','条件反写','缓存复查'].map((label,i)=>({label,sql:prepared.sql,plan:plan.plan,orders,durationMs:50-i*10,stats:{providerRows:i===3?0:i===0?sample.orders.length:candidates.length,providerCalls:i===3?0:i===0?sample.orders.length:1,cacheHits:i===3?candidates.length:0,usageKnown:true,inputTokens:i===3?0:100,outputTokens:i===3?0:20}}))}})
    const counts = new Map()
    for (const { city } of orders) counts.set(city, (counts.get(city) || 0) + 1)
    return route.fulfill({ json: { ...plan, orders, cities: [...counts].map(([city, count]) => ({ city, count })),
      stats: { candidates: candidates.length, matched: orders.length, providerCalls: 2, batchSize: 8,
        providerRows: candidates.length, cacheHits: 0, dedupHits: 0, nullRows: 0, tokens: null,
        model: 'test-fixture', usageKnown: false, chargedOutputTokens: 96, status: 'ok' }, durationMs: 25 } })
  })
  await page.goto(origin)
  const workbench = page.getByTestId('semantic-workbench')
  await workbench.getByText('还没有研判结果', { exact: true }).waitFor()
  assert.equal(await workbench.locator('tbody tr').count(), 0)
  assert.match(await workbench.locator('.sql-preview').innerText(), /SEMANTIC_MATCH\(review_text,/)
  if (process.env.SEMANTIC_SCREENSHOT) await page.screenshot({ path: process.env.SEMANTIC_SCREENSHOT })
  await page.getByRole('button', { name: '运行研判' }).click()
  assert.ok(await page.getByRole('button', { name: '确认运行' }).isDisabled())
  await page.getByRole('button', { name: '关闭运行确认' }).click()
  connected = true
  await page.reload()
  await page.getByRole('button', { name: '配置条件' }).click()
  await page.getByLabel('订单金额大于（元）').fill('800')
  await page.getByRole('button', { name: '应用条件' }).click()
  await page.getByRole('button', { name: '载入样例并预览' }).click()
  await page.getByRole('dialog',{name:'运行履约投诉研判'}).getByText('5 笔评价',{exact:true}).waitFor()
  await page.getByRole('button', { name: '确认运行' }).click()
  await workbench.getByText('当前实例结果', { exact: true }).first().waitFor()
  assert.equal(await workbench.locator('tbody tr').count(), 3)
  await workbench.getByRole('button', { name: /筛选城市 杭州/ }).click()
  assert.equal(await workbench.locator('tbody tr').count(), 2)
  await workbench.getByRole('button', { name: 'FR-2401', exact: true }).click()
  await page.getByRole('dialog', { name: '订单证据' }).getByText(sample.orders[0].comment).waitFor()
  await page.getByRole('button', { name: '关闭订单证据' }).click()
  await page.getByRole('button', { name: '执行诊断' }).click()
  await workbench.getByText('未返回', { exact: true }).first().waitFor()
  await workbench.getByText('SQL 与执行计划', { exact: true }).click()
  await page.getByRole('button', { name: 'EXPLAIN', exact: true }).click()
  await workbench.getByText('SEMANTIC FILTER (browser test plan)').waitFor()
  await workbench.getByText('已使用历史执行反馈', {exact:false}).waitFor()
  await workbench.getByRole('heading', {name:'执行前估计'}).waitFor()
  // Only the winning order can narrow the scope shown before confirmation.
  // A cancelled preview must not replace the completed run's EXPLAIN.
  planOrder = null
  await page.getByRole('button',{name:'运行研判',exact:true}).click()
  const confirm = page.getByRole('dialog',{name:'运行履约投诉研判'})
  await confirm.getByText('12 笔评价',{exact:true}).waitFor()
  await confirm.getByText('尚未确定，按全表保守估算',{exact:true}).waitFor()
  await confirm.getByRole('button',{name:'关闭运行确认'}).click()
  assert.match(await workbench.locator('.explain-output').innerText(), /order=sql_first/)
  assert.equal(await workbench.locator('.stats-grid').count(), 1)
  planOrder = 'sql_first'
  const comparesBefore = actions.filter(path=>path==='/api/semantic/compare').length
  await workbench.getByRole('button',{name:'开始对照',exact:true}).click()
  const compareDialog = page.getByRole('dialog',{name:'确认执行方式对照'})
  await compareDialog.getByText('64 批',{exact:true}).waitFor()
  await compareDialog.getByText('64 行',{exact:true}).waitFor()
  await compareDialog.getByText('静态小样本对照会逐轮核对前后数据，检测变化立即停止；这不是快照保证，并发写入时请勿作等价性能结论。',{exact:true}).waitFor()
  assert.equal(actions.filter(path=>path==='/api/semantic/compare').length,comparesBefore,'opening confirmation must not invoke the model comparison')
  await compareDialog.getByRole('button',{name:'确认四组对照并调用模型',exact:true}).click()
  await workbench.getByText('四组结果一致：返回的订单证据相同',{exact:true}).waitFor()
  assert.equal(await workbench.getByTestId('semantic-comparison').locator('tbody tr').count(),4)
  await workbench.getByTestId('semantic-comparison').getByText('优化执行 · SQL、计划与订单证据',{exact:true}).click()
  await workbench.getByTestId('semantic-comparison').locator('details[open]').getByText('订单：'+ordersFor800(),{exact:true}).waitFor()
  if (process.env.SEMANTIC_COMPARE_SCREENSHOT) await workbench.getByTestId('semantic-comparison').screenshot({ path: process.env.SEMANTIC_COMPARE_SCREENSHOT })
  planOrder = 'semantic_first'
  await page.getByRole('button',{name:'运行研判',exact:true}).click()
  await page.getByRole('dialog',{name:'运行履约投诉研判'}).getByText('12 笔评价',{exact:true}).waitFor()
  await page.getByRole('button',{name:'关闭运行确认'}).click()
  planOrder = 'sql_first'
  // A successful run followed by a failed retry must not present stale
  // amounts, evidence, comparison rows or counters as the new result.
  await page.getByRole('button',{name:'运行研判',exact:true}).click()
  await confirm.getByRole('button',{name:'确认运行'}).click()
  await workbench.getByText('当前实例结果', { exact: true }).first().waitFor()
  assert.equal(await workbench.locator('.evidence tbody tr').count(), 3)
  assert.equal(await workbench.getByTestId('semantic-comparison').locator('tbody tr').count(), 0)
  failRun = true
  await page.getByRole('button',{name:'运行研判',exact:true}).click()
  await confirm.getByRole('button',{name:'确认运行'}).click()
  await confirm.getByText('本次判定未完成',{exact:true}).waitFor()
  await confirm.getByRole('button',{name:'关闭运行确认'}).click()
  await workbench.getByText('还没有研判结果', {exact:true}).waitFor()
  assert.equal(await workbench.locator('.evidence, .metric-grid, .stats-grid').count(), 0)
  await workbench.getByText('尚未运行，不将估计数当作实际消耗。',{exact:true}).waitFor()
  failRun = false
  await page.getByRole('button', { name: '配置条件' }).click()
  await page.getByLabel('语义判断规则').fill('评价明确提到包装破损')
  await page.getByRole('button', { name: '应用条件' }).click()
  await workbench.getByText('等待实例运行', { exact: true }).first().waitFor()
  assert.equal(await workbench.locator('tbody tr').count(), 0)
  await page.getByRole('button', { name: '配置条件' }).click()
  await page.getByLabel('选用谓词版本').selectOption('@delivery_delay:1')
  await page.getByText('只是担心会迟到',{exact:false}).waitFor()
  await page.getByLabel('选用谓词版本').selectOption('')
  assert.equal(await page.getByLabel('语义判断规则').inputValue(),sample.rule)
  await page.getByLabel('选用谓词版本').selectOption('@delivery_delay:1')
  await page.getByRole('button', { name: '应用条件' }).click()
  await workbench.getByRole('region',{name:'当前研判规则'}).getByText('delivery_delay · v1 · 已发布',{exact:false}).waitFor()
  await page.getByRole('button', { name: '配置条件' }).click()
  await page.getByRole('button', { name: '新建谓词版本' }).click()
  await page.getByLabel('谓词名称',{exact:true}).fill('packaging')
  await page.getByLabel('规则',{exact:true}).fill('评价明确提到包装破损')
  await page.getByLabel('应命中的正例').fill('箱子破了')
  await page.getByLabel('应排除的反例').fill('配送迟到')
  await page.getByRole('button',{name:'保存为草稿'}).click()
  await page.getByText('待发布草稿 · 1',{exact:true}).click()
  await page.getByRole('button',{name:'发布并选用此版本'}).click()
  await page.getByText('SQL 固定引用 @packaging:1。口径变化应新建版本，方便复核历史查询。',{exact:true}).waitFor()
  if (process.env.SEMANTIC_CATALOG_SCREENSHOT) await page.getByRole('dialog',{name:'配置研判条件'}).screenshot({ path: process.env.SEMANTIC_CATALOG_SCREENSHOT })
  await page.getByRole('button',{name:'应用条件'}).click()
  // Delay a publication until another database is open. A same-name draft
  // there must not acquire the source database's status or selected rule.
  definitions.push({ name: 'late', version: 1, status: 'DRAFT', rule: '旧库延迟发布', reference: '@late:1' })
  let releasePublish
  deferredPublication = new Promise(resolve => { releasePublish = resolve })
  await page.getByRole('button', { name: '配置条件' }).click()
  await page.getByText('待发布草稿 · 1',{exact:true}).click()
  const publishing = page.waitForRequest('**/api/semantic/definitions/publish')
  await page.getByRole('button',{name:'发布并选用此版本'}).click()
  await publishing
  await page.getByRole('button',{name:'关闭配置'}).click()
  const switched = page.waitForResponse(res => res.url().endsWith('/semantic/definitions') && res.request().postDataJSON().database === 'other')
  await page.getByLabel('浏览数据库',{exact:true}).selectOption('other')
  await switched
  const banner = workbench.getByRole('region',{name:'当前研判规则'})
  assert.equal(await banner.locator('.rule-version').count(), 0)
  await page.getByRole('button', { name: '配置条件' }).click()
  await page.getByText('待发布草稿 · 1',{exact:true}).waitFor()
  const oldReply = page.waitForResponse('**/api/semantic/definitions/publish')
  releasePublish()
  await (await oldReply).finished()
  await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))))
  assert.equal(await page.getByLabel('选用谓词版本').inputValue(), '')
  assert.equal(await page.getByLabel('语义判断规则').inputValue(), sample.rule)
  assert.equal(await page.getByLabel('选用谓词版本').locator('option').count(), 1)
  await page.getByRole('button',{name:'关闭配置'}).click()
  await page.getByRole('button',{name:'运行研判',exact:true}).click()
  await confirm.getByRole('button',{name:'确认运行'}).click()
  await workbench.getByText('当前实例结果', { exact: true }).first().waitFor()
  // CLEAR DATABASE keeps the same selected name, so only the refresh epoch
  // can invalidate the previously rendered orders and reload the catalog.
  const refreshed = page.waitForResponse(res => res.url().endsWith('/semantic/definitions') && res.request().postDataJSON().database === 'other')
  await page.locator('.tree-root').click({button:'right'})
  await page.getByRole('button',{name:'清空数据库',exact:true}).click()
  await page.getByRole('button',{name:'确认清空',exact:true}).click()
  await refreshed
  await workbench.getByRole('button', { name: '载入样例并预览' }).waitFor()
  assert.equal(await workbench.locator('.evidence, .metric-grid, .stats-grid').count(), 0)
  assert.equal(actions.filter(path => path === '/api/query').length, 1)
  console.log('PASS browser: unselected alternative is not a winner, cancelled preview preserves matching evidence, failed retry clears stale data, delayed publication cannot cross databases, clear invalidates current results.')
  connected = false
  await page.setViewportSize({ width: 390, height: 844 })
  await page.reload()
  await page.getByRole('heading', { name: '语义分析' }).waitFor()
  assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth))
  if (process.env.SEMANTIC_MOBILE_SCREENSHOT) await page.screenshot({ path: process.env.SEMANTIC_MOBILE_SCREENSHOT })
  assert.ok(actions.includes('/api/semantic/sample') && actions.includes('/api/semantic/run'))
  assert.deepEqual(errors, [])
  console.log('PASS browser: empty results before execution, city filter, source order, missing sample, query settings, run confirmation, EXPLAIN estimates versus measured telemetry, model comparison confirmation and four-run evidence, versioned predicate selection/draft/publish, invalidation and mobile layout. All API responses are mocked; no paid model calls.')
} finally { await browser?.close(); server?.kill() }

function ordersFor800() { return sample.orders.filter(o=>o.amountCents>80000 && o.delayComplaint).map(o=>o.id).join('、') }
