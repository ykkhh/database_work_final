import assert from 'node:assert/strict'
import { randomBytes } from 'node:crypto'
import { createRequire } from 'node:module'
import { mkdir, readFile, writeFile } from 'node:fs/promises'
import { resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

// Real browser -> Studio API -> observer integration. The audit turn forwards to the real audit endpoint without calling the chat model.
// Mutations belong to the new qa_ui_* database; the warmed demo is read-only.
// All model runs have a zero output budget, enforced before network submission.
// Start the real services and warm the teaching rule in SEMANTIC_DEMO_DATABASE first.
const origin = process.env.STUDIO_URL || 'http://127.0.0.1:5173'
const basicOnly = process.argv.includes('--basic-only')
const demoDatabase = process.env.SEMANTIC_DEMO_DATABASE
if (!basicOnly) {
  assert.ok(demoDatabase, 'Set SEMANTIC_DEMO_DATABASE to an existing, warmed teaching database.')
  assert.match(demoDatabase, /^[A-Za-z_][A-Za-z0-9_]*$/)
}
const database = 'qa_ui_' + randomBytes(6).toString('hex')
const artifacts = resolve(process.env.OBSERVER_BROWSER_ARTIFACTS || fileURLToPath(new URL('../.cache/observer-browser', import.meta.url)))
await mkdir(artifacts, { recursive: true })
const sample = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_MODULE || 'playwright-core')
const report = { startedAt: new Date().toISOString(), origin, database, demoDatabase, basicOnly, checks: [], screenshots: [], realResponses: {} }
let browser, page, ownedDatabase = false
const pageErrors = [], unsafeRuns = []

function check(name, evidence) {
  report.checks.push({ name, evidence })
  console.log('PASS ' + name)
}
function good(data) {
  const failure = data.error || data.results?.find(item => item.error)?.error
  if (failure) throw Object.assign(new Error(failure), { actualResponse: data })
  return data
}
async function post(path, body) {
  const response = await fetch(origin + '/api/' + path, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body),
  })
  const data = await response.json()
  assert.ok(response.ok, data.error || 'HTTP ' + response.status)
  return good(data)
}
const sql = (statement, db = database) => post('query', { database: db, sql: statement })
async function actionResponse(path, action, { failure = false } = {}) {
  const [response] = await Promise.all([
    page.waitForResponse(response => new URL(response.url()).pathname === '/api/' + path && response.request().method() === 'POST'),
    action(),
  ])
  const data = await response.json()
  if (!failure) { assert.ok(response.ok(), data.error || 'HTTP ' + response.status()); good(data) }
  return { status: response.status(), data, request: response.request().postDataJSON() }
}
async function screenshot(name, target = page, fullPage = true) {
  const path = resolve(artifacts, name + '.png')
  await target.screenshot({ path, ...(target === page ? { fullPage } : {}) })
  report.screenshots.push(path)
}
async function chooseDatabase(name) {
  const response = page.waitForResponse(response => {
    const url = new URL(response.url())
    return url.pathname === '/api/catalog' && url.searchParams.get('database') === name
  })
  await page.getByLabel('浏览数据库', { exact: true }).selectOption(name)
  assert.equal((await (await response).json()).database, name)
}
async function editorSql(statement, { shortcut = false, selectedLine = false } = {}) {
  const editor = page.locator('.cm-content:visible')
  await editor.fill(statement)
  if (selectedLine) { await editor.press('Control+Home'); await editor.press('Shift+End') }
  return actionResponse('query', () => shortcut ? editor.press('Control+Enter') : page.getByRole('button', { name: '执行 SQL', exact: true }).click(), { failure: true })
}
async function settings({ rule = sample.rule, amount = 500, table } = {}) {
  await page.getByRole('button', { name: '配置条件', exact: true }).click()
  if (table) await page.getByLabel('选择分析表').selectOption(table)
  await page.getByLabel('语义判断规则', { exact: true }).fill(rule)
  await page.getByLabel('订单金额大于（元）', { exact: true }).fill(String(amount))
  await page.getByLabel('每条查询的输出 token 预算', { exact: true }).fill('0')
  await page.getByRole('button', { name: '应用条件', exact: true }).click()
}
async function runSemantic({ failure = false } = {}) {
  await page.getByRole('button', { name: '运行研判', exact: true }).click()
  const run = await actionResponse('semantic/run', () => page.getByRole('button', { name: '确认运行', exact: true }).click(), { failure })
  assert.equal(run.request.budgetTokens, 0)
  return run
}

try {
  const catalogResponse = await fetch(origin + '/api/catalog?database=' + encodeURIComponent(basicOnly ? 'sys' : demoDatabase))
  const catalog = await catalogResponse.json()
  assert.ok(catalogResponse.ok, catalog.error)
  if (!basicOnly) {
    assert.equal(catalog.database, demoDatabase)
    assert.ok(catalog.tables.includes('studio_fulfillment_reviews'))
  }
  report.endpoint = catalog.endpoint
  const preservedRows = basicOnly ? null : (await sql('SELECT * FROM studio_fulfillment_reviews ORDER BY order_id;', demoDatabase)).rows
  browser = await chromium.launch({ channel: 'msedge', headless: true })
  page = await browser.newPage({ viewport: { width: 1440, height: 980 }, deviceScaleFactor: 1 })
  page.setDefaultTimeout(15000)
  page.on('pageerror', error => pageErrors.push(error.message))
  // This is a cost guard, not a mock: safe requests continue to the real observer.
  await page.route('**/api/semantic/run', route => {
    if (route.request().postDataJSON()?.budgetTokens !== 0) {
      unsafeRuns.push('Rejected a semantic request without a zero output budget.')
      return route.abort('blockedbyclient')
    }
    return route.continue()
  })
  await page.goto(origin)
  await page.getByText('已连接', { exact: true }).waitFor()
  await page.getByRole('button', { name: '新建数据库', exact: true }).click()
  await page.getByLabel('数据库名称', { exact: true }).fill(database)
  await actionResponse('query', () => page.getByRole('button', { name: '创建数据库', exact: true }).click())
  ownedDatabase = true
  await page.getByRole('dialog', { name: '新建数据库', exact: true }).waitFor({ state: 'hidden' })
  assert.equal(await page.getByLabel('浏览数据库', { exact: true }).inputValue(), database)

  await page.getByRole('button', { name: '新建表', exact: true }).click()
  const create = page.getByRole('dialog', { name: '新建表', exact: true })
  await create.getByLabel('表名', { exact: true }).fill('ui_inventory')
  await create.getByRole('button', { name: '添加字段', exact: true }).click()
  await create.getByLabel('字段 2 名称').fill('name')
  await create.getByLabel('字段 2 类型').selectOption('CHAR')
  await create.getByLabel('字段 2 长度').fill('48')
  await create.getByRole('button', { name: '添加字段', exact: true }).click()
  await create.getByLabel('字段 3 名称').fill('amount')
  const created = await actionResponse('query', () => create.getByRole('button', { name: '创建表', exact: true }).click())
  assert.match(created.request.sql, /PRIMARY KEY \(id\)/)
  const inventoryNode = page.getByRole('complementary', { name: '对象浏览器' })
    .getByRole('button', { name: 'ui_inventory', exact: true })
  await inventoryNode.click()
  const manage = page.getByRole('dialog', { name: '设计表', exact: true })
  await sql("INSERT INTO ui_inventory VALUES (1, '真实浏览器验收', 57);")
  await inventoryNode.click({ button: 'right' })
  await page.getByRole('button', { name: '设计表', exact: true }).click()
  await manage.getByRole('textbox', { name: '字段名 amount', exact: true }).fill('revenue')
  await actionResponse('query', () => manage.getByRole('button', { name: '保存', exact: true }).click())
  await manage.waitFor({ state: 'hidden' })
  const changed = await sql('SELECT id, name, revenue FROM ui_inventory;')
  assert.deepEqual(changed.rows.map(row => row.map(String)), [['1', '真实浏览器验收', '57']])
  report.realResponses.tableEdit = changed
  await page.getByRole('button', { name: '表结构', exact: true }).click()
  await page.getByRole('region', { name: '执行结果', exact: true }).getByText('revenue', { exact: true }).waitFor()
  await screenshot('01-real-table-schema')
  check('真实 UI 建库、建表和字段重命名', changed.rows)

  await page.getByRole('button', { name: '新建查询', exact: true }).click()
  await page.getByLabel('查询数据库', { exact: true }).selectOption(database)
  const selected = await editorSql('SELECT id, revenue FROM ui_inventory WHERE id = 1;\nSELECT does_not_exist FROM ui_inventory;', { shortcut: true, selectedLine: true })
  good(selected.data)
  assert.equal(Number(selected.data.rows[0][1]), 57)
  assert.ok(!selected.request.sql.includes('does_not_exist'))
  const script = await editorSql('SELECT id, revenue FROM ui_inventory;\nSELECT does_not_exist FROM ui_inventory;\nINSERT INTO ui_inventory VALUES (2, \'must not run\', 999);')
  assert.equal(script.data.results.length, 2)
  assert.ok(script.data.results[1].error)
  assert.equal(Number((await sql('SELECT COUNT(*) FROM ui_inventory;')).rows[0][0]), 1)
  await page.getByRole('region', { name: '执行结果', exact: true }).getByText(/脚本已停止/).waitFor()
  report.realResponses.sqlSelection = selected.data
  report.realResponses.sqlError = script.data
  await screenshot('02-real-sql-error-stops-script')
  check('SQL 选区与快捷键执行；真实错误停止后续语句', { selectedSql: selected.request.sql, error: script.data.results[1].error })

  await page.getByRole('button', { name: '语义分析', exact: true }).click()
  await settings()
  await page.getByRole('button', { name: '运行研判', exact: true }).click()
  await page.getByRole('dialog', { name: '运行履约投诉研判', exact: true }).getByText(/shop-miniob.sql/).waitFor()
  await actionResponse('semantic/sample', () => page.getByRole('button', { name: '载入教学样例', exact: true }).click())
  await page.getByText('教学样表已就绪，可确认运行。', { exact: true }).waitFor()
  await page.getByRole('button', { name: '关闭运行确认', exact: true }).click()
  check('缺少教学表的真实提示与 UI 导入恢复', { database })
  await sql("INSERT INTO orders (id,order_no,user_id,total_amount_cents,status,city,review_text) VALUES (901,'FR-UI-EXTRA',1,60000,3,'杭州','浏览器验收新增订单');")
  const refreshed = await actionResponse('semantic/plan', () => page.getByRole('button', { name: '运行研判', exact: true }).click())
  assert.equal(refreshed.data.candidateRows, 266)
  await page.getByRole('dialog', { name: '运行履约投诉研判', exact: true }).getByText('266 笔', { exact: true }).waitFor()
  await screenshot('03a-real-refreshed-confirmation')
  await page.getByRole('button', { name: '关闭运行确认', exact: true }).click()
  await sql("DELETE FROM orders WHERE id = 901;")
  check('同库数据改变后，运行确认重新读取候选数', { previousCandidates: 265, currentCandidates: refreshed.data.candidateRows })

  if (!basicOnly) {
  await page.getByRole('button', { name: 'DataChat', exact: true }).click()
  const auditSql = 'SELECT SUM(o.total_amount_cents) FROM orders o\nJOIN order_items i ON i.order_id = o.id;'
  await page.route('**/api/ask', async route => {
    const request = route.request().postDataJSON()
    assert.equal(request.question, auditSql)
    const answer = await post('join-audit', { database: request.database, sql: request.question })
    await route.fulfill({ json: { queries: [answer] } })
  }, { times: 1 })
  await page.getByRole('textbox', { name: '向 ' + database + ' 提问', exact: true }).fill(auditSql)
  const audited = await actionResponse('ask', () => page.getByRole('button', { name: '发送', exact: true }).click())
  const audit = audited.data.queries[0].audit
  assert.deepEqual(audit.steps.map(step => step.rows), [480, 798])
  assert.equal(audit.baseline, '87406400')
  assert.equal(audit.steps[1].example.orderNo, 'ORD20240101002')
  const auditCard = page.getByRole('region', { name: '重复计数诊断', exact: true })
  await auditCard.getByRole('radio', { name: '订单总额', exact: true }).check()
  await auditCard.getByRole('heading', { name: '订单总额 · ¥475,630.00', exact: true }).waitFor()
  await page.setViewportSize({ width: 1440, height: 1500 })
  await screenshot('03-real-order-join-evidence', auditCard)
  await page.setViewportSize({ width: 1440, height: 980 })
  await auditCard.getByRole('radio', { name: '商品明细小计', exact: true }).check()
  await auditCard.getByRole('button', { name: '在编辑器打开修正 SQL', exact: true }).click()
  const corrected = await actionResponse('query', () => page.getByRole('button', { name: '执行 SQL', exact: true }).click())
  assert.equal(String(corrected.data.rows[0][0]), '47563000')
  report.realResponses.orderAudit = audited.data.queries[0]
  report.realResponses.correctedSql = corrected.data
  check('真实订单 JOIN 证据、两种金额口径及修正 SQL 执行', { rows: audit.steps.map(step => step.rows), beforeCents: audit.baseline, correctedCents: corrected.data.rows[0][0] })

  await page.getByRole('button', { name: '语义分析', exact: true }).click()
  await chooseDatabase(demoDatabase)
  await settings({table:'studio_fulfillment_reviews'})
  const warm = await runSemantic()
  assert.equal(warm.data.totalRows, 12)
  assert.equal(warm.data.candidateRows, 9)
  assert.equal(warm.data.stats.providerCalls, 0)
  assert.equal(warm.data.stats.cacheHits, 9)
  assert.equal(warm.data.stats.chargedOutputTokens, 0)
  assert.deepEqual(warm.data.orders.map(order => order.id), sample.orders.filter(order => order.amountCents > 50000 && order.delayComplaint).map(order => order.id))
  const workbench = page.getByTestId('semantic-workbench')
  await workbench.getByText('当前实例结果', { exact: true }).first().waitFor()
  await screenshot('04-real-semantic-orders')
  await screenshot('04b-real-semantic-desktop', page, false)
  await workbench.getByText('SQL 与执行计划', { exact: true }).click()
  await workbench.getByRole('button', { name: 'EXPLAIN', exact: true }).click()
  await workbench.getByText(/SemanticFilter/).waitFor()
  await workbench.getByRole('button', { name: '执行诊断', exact: true }).click()
  assert.match(warm.data.plan.join('\n'), /INDEX_SCAN/)
  await screenshot('05-real-semantic-plan-stats')
  report.realResponses.warmSemantic = warm.data
  check('真实语义结果、物理计划与零预算缓存统计', warm.data.stats)

  await settings({ rule: sample.rule + ' 验收标记 ' + database })
  const failed = await runSemantic({ failure: true })
  assert.equal(failed.status, 422)
  assert.equal(failed.data.diagnostic.code, 'SEMANTIC_BUDGET_EXCEEDED')
  assert.equal(failed.data.stats.providerCalls, 0)
  await page.getByRole('dialog', { name: '运行履约投诉研判', exact: true }).getByText('SEMANTIC_BUDGET_EXCEEDED', { exact: true }).waitFor()
  await screenshot('06-real-semantic-budget-error')
  report.realResponses.budgetFailure = failed.data
  await page.getByRole('button', { name: '关闭运行确认', exact: true }).click()
  await settings({ amount: 99999 })
  const empty = await runSemantic()
  assert.deepEqual(empty.data.orders, [])
  assert.equal(empty.data.stats.providerCalls, 0)
  assert.equal(empty.data.stats.candidates, 0)
  check('真实预算拒绝、零候选恢复，均未提交模型调用', { error: failed.data.diagnostic, emptyStats: empty.data.stats })

  await settings()
  await runSemantic()
  await page.setViewportSize({ width: 390, height: 844 })
  await workbench.getByRole('heading', { name: '语义分析', exact: true }).waitFor()
  assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), 'Mobile page overflows horizontally.')
  await screenshot('07-real-semantic-mobile')
  assert.deepEqual((await sql('SELECT * FROM studio_fulfillment_reviews ORDER BY order_id;', demoDatabase)).rows, preservedRows)
  check('390px 真实结果布局、demo 数据保持一致', { viewport: { width: 390, height: 844 } })
  }
  assert.deepEqual(pageErrors, [])
  assert.deepEqual(unsafeRuns, [])
  check('无浏览器异常，所有语义运行预算为零', { errors: pageErrors, unsafeRuns })
  report.status = 'passed'
} catch (error) {
  report.status = 'failed'
  report.failure = { message: error.message, stack: error.stack, response: error.actualResponse }
  if (page) await screenshot('failure-current-page').catch(() => {})
  throw error
} finally {
  let cleanupFailure
  report.finishedAt = new Date().toISOString()
  report.pageErrors = pageErrors
  report.unsafeRuns = unsafeRuns
  if (ownedDatabase) {
    try { await sql('DROP DATABASE ' + database + ';', 'sys'); report.temporaryDatabaseRemoved = true }
    catch (error) {
      cleanupFailure = error
      report.cleanupError = error.message
      if (report.status === 'passed') report.status = 'cleanup-failed'
    }
  }
  await writeFile(resolve(artifacts, 'report.json'), JSON.stringify(report, null, 2) + '\n')
  await browser?.close()
  console.log('Evidence: ' + resolve(artifacts, 'report.json'))
  if (report.status === 'cleanup-failed') throw cleanupFailure
}
