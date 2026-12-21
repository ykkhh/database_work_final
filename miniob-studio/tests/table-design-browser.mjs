import assert from 'node:assert/strict'
import { createRequire } from 'node:module'

// Only the browser UI is live. Intercept every API before navigation so these
// destructive-action and delayed-response cases cannot touch a real database.
const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_MODULE || 'playwright-core')
const origin = process.env.STUDIO_URL || 'http://127.0.0.1:5173'
const browser = await chromium.launch({ channel: process.env.BROWSER_CHANNEL || 'msedge', headless: true })
try {
  const page = await browser.newPage({ viewport: { width: 1400, height: 900 }, serviceWorkers: 'block' })
  page.setDefaultTimeout(10000)
  const errors = []
  const queries = []
  const tables = { sys: ['sys_orders'], practice: ['orders'], other: ['items'] }
  const later = () => {
    let resolve
    const wait = new Promise(done => { resolve = done })
    return { wait, resolve }
  }
  const firstCatalog = later(), slowQuery = later()
  let refuseClear = true
  page.on('pageerror', error => errors.push(error.message))
  await page.route('**/api/**', async route => {
    const request = route.request()
    const url = new URL(request.url())
    const body = request.postDataJSON() || {}
    if (url.pathname === '/api/catalog') {
      const database = url.searchParams.get('database') || 'sys'
      if (database === 'practice') await firstCatalog.wait
      return route.fulfill({ json: { database, databases: Object.keys(tables), tables: tables[database], endpoint: 'fixture' } })
    }
    if (url.pathname === '/api/semantic/definitions') return route.fulfill({ json: { definitions: [] } })
    if (url.pathname !== '/api/query') {
      errors.push('Unexpected API ' + url.pathname)
      return route.abort()
    }
    const { sql, database } = body
    queries.push(body)
    if (sql === 'CLEAR DATABASE;' && database === 'practice') {
      if (refuseClear) return route.fulfill({ status: 422, json: { error: '数据库占用中' } })
      tables.practice = []
      return route.fulfill({ json: { database, columns: [], rows: [], message: '执行成功' } })
    }
    if (sql === 'CLEAR DATABASE; SELECT missing FROM items;' && database === 'other') {
      tables.other = []
      return route.fulfill({ json: { database, total: 2, results: [
        { database, sql: 'CLEAR DATABASE;', line: 1, columns: [], rows: [] },
        { database, sql: 'SELECT missing FROM items;', line: 1, error: 'SCHEMA_TABLE_NOT_EXIST' },
      ] } })
    }
    if (sql === 'SELECT slow FROM orders;') await slowQuery.wait
    else if (!sql.startsWith('SELECT ')) errors.push('Unexpected statement ' + sql)
    return route.fulfill({ json: { database, columns: ['value'], rows: [['old_' + database]], duration: 1 } })
  })
  const button = name => page.getByRole('button', { name, exact: true })
  const menu = page.locator('.object-menu')
  const pick = page.getByLabel('浏览数据库', { exact: true })
  const editor = page.locator('.cm-content:visible')
  const result = page.getByRole('region', { name: '执行结果', exact: true })
  const run = async sql => {
    await editor.fill(sql)
    await button('执行 SQL').click()
  }
  const openClear = async () => {
    await page.locator('.tree-root').click({ button: 'right' })
    await button('清空数据库').click()
  }
  await page.goto(origin)
  await page.locator('.tree-root').click({ button: 'right' })
  assert.ok(await button('清空数据库').isDisabled())
  assert.ok(await button('删除数据库').isDisabled())
  await page.keyboard.press('Escape')
  await pick.selectOption('practice')
  await page.getByText('正在读取数据库对象…', { exact: true }).waitFor()
  await pick.click({ button: 'right' })
  assert.equal(await menu.count(), 0)
  assert.ok(await button('DataChat').isDisabled())
  assert.equal(queries.length, 0)
  firstCatalog.resolve()
  await button('orders').waitFor()
  console.log('PASS sys clear/drop protected; no old database action while switching')

  await button('SQL 编辑器').click()
  await run('SELECT * FROM sys_orders;')
  await result.getByText('old_sys', { exact: true }).waitFor()
  await button('新建查询').click()
  await run('SELECT * FROM orders;')
  await result.getByText('old_practice', { exact: true }).waitFor()
  await button('orders').click()
  await result.getByText('old_practice', { exact: true }).waitFor()
  await button('DataChat').click()
  await button('新建查询').click()
  const request = page.waitForRequest(r => r.url().endsWith('/api/query') && r.postDataJSON()?.sql === 'SELECT slow FROM orders;')
  await run('SELECT slow FROM orders;')
  await request
  await openClear()
  await button('确认清空').click()
  await page.getByText('数据库占用中', { exact: true }).waitFor()
  await button('取消').click()
  assert.equal(await button('关闭 orders').count(), 1)
  assert.equal(await button('关闭 DataChat · practice').count(), 1)
  await button('查询 2').click()
  await result.getByText('old_practice', { exact: true }).waitFor()
  refuseClear = false
  await openClear()
  await button('确认清空').click()
  await page.getByText('已清空数据库 practice', { exact: true }).waitFor()
  assert.equal(await button('关闭 orders').count(), 0)
  assert.equal(await button('关闭 DataChat · practice').count(), 0)
  assert.equal(await button('orders').count(), 0)
  assert.equal(await editor.innerText(), 'SELECT * FROM orders;')
  await result.getByText('等待查询结果', { exact: true }).waitFor()
  const late = page.waitForResponse(r => r.url().endsWith('/api/query') && r.request().postDataJSON()?.sql === 'SELECT slow FROM orders;')
  slowQuery.resolve()
  await (await late).finished()
  await button('查询 3').click()
  await result.getByText('等待查询结果', { exact: true }).waitFor()
  assert.equal(await editor.innerText(), 'SELECT slow FROM orders;')
  await button('查询 1').click()
  await result.getByText('old_sys', { exact: true }).waitFor()
  assert.deepEqual(queries.filter(q => q.sql === 'CLEAR DATABASE;').map(q => q.database), ['practice', 'practice'])
  console.log('PASS failed clear preserves tabs; success clears only target data, preserves drafts and ignores late replies')

  await pick.selectOption('other')
  await button('items').click()
  await result.getByText('old_other', { exact: true }).waitFor()
  await button('新建查询').click()
  await run('CLEAR DATABASE; SELECT missing FROM items;')
  await result.getByText(/脚本已停止/).waitFor()
  assert.equal(await button('关闭 items').count(), 0)
  assert.equal(await button('items').count(), 0)
  assert.deepEqual(errors, [])
  console.log('PASS successful CLEAR DATABASE in an otherwise failed script invalidates old table results')
} finally {
  await browser.close()
}
