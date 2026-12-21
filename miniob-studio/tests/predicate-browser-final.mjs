import assert from 'node:assert/strict'
import { createRequire } from 'node:module'
import { mkdir, readFile, writeFile } from 'node:fs/promises'
import { resolve } from 'node:path'

// Real UI -> real gateway -> real observer. No response fixtures and no database mutations.
// Warm @delivery_delay:1 in the existing database first; this script permits only zero-budget runs.
assert.equal(process.env.SEMANTIC_BROWSER_LIVE, '1', 'Set SEMANTIC_BROWSER_LIVE=1 after warming the existing predicate cache.')
const origin = process.env.STUDIO_URL || 'http://127.0.0.1:5173'
const database = process.env.SEMANTIC_DEMO_DATABASE || 'predicate_demo_1211'
assert.match(database, /^[A-Za-z_][A-Za-z0-9_]*$/)
const artifacts = resolve('verification/predicate-browser-final-2026-12-11')
await mkdir(artifacts, {recursive:true})
const sample = JSON.parse(await readFile(new URL('../shared/fulfillment-case.json', import.meta.url), 'utf8'))
const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_MODULE || 'playwright-core')
const report = { startedAt:new Date().toISOString(), origin, database, provenance:'Actual browser, gateway and observer responses. Synthetic teaching orders. All semantic runs have zero output budget; no mocked responses.', checks:[], screenshots:[], responses:{}, blockedRequests:[], pageErrors:[] }
let browser, page
function check(name, evidence) { report.checks.push({name,evidence}); console.log('PASS '+name) }
async function responseTo(path, action) {
  const [response] = await Promise.all([page.waitForResponse(r=>new URL(r.url()).pathname === '/api/'+path && r.request().method()==='POST' && r.request().postDataJSON()?.database===database),action()])
  const data = await response.json()
  assert.ok(response.ok(),data.error || 'HTTP '+response.status())
  assert.ok(!data.error,data.error)
  return {data,request:response.request().postDataJSON()}
}
async function screenshot(name, target=page, fullPage=true) {
  await target.screenshot({path:resolve(artifacts,name+'.png'),...(target===page?{fullPage}:{})})
  report.screenshots.push(name+'.png')
}
try {
  browser = await chromium.launch({channel:'msedge',headless:true})
  page = await browser.newPage({viewport:{width:1440,height:980},deviceScaleFactor:1})
  page.setDefaultTimeout(20000)
  page.on('pageerror',error=>report.pageErrors.push(error.message))
  // Cost and mutation guard only: accepted requests continue untouched to the real services.
  await page.route('**/api/**',route=>{
    const request=route.request(),path=new URL(request.url()).pathname
    if (request.method()==='GET') return route.continue()
    const body=request.postDataJSON()
    const readOnly=['/api/semantic/definitions','/api/semantic/plan'].includes(path)
    const zeroRun=path==='/api/semantic/run' && body?.database===database && body?.rule==='@delivery_delay:1' && body?.budgetTokens===0
    if (readOnly || zeroRun) return route.continue()
    report.blockedRequests.push({path,method:request.method()})
    return route.abort('blockedbyclient')
  })
  await page.goto(origin)
  await page.getByText('已连接',{exact:true}).waitFor()
  const switched = page.waitForResponse(r=>{
    const u=new URL(r.url());return u.pathname==='/api/catalog' && u.searchParams.get('database')===database
  })
  await page.getByLabel('浏览数据库',{exact:true}).selectOption(database)
  const catalog=await (await switched).json()
  assert.equal(catalog.database,database)
  assert.ok(catalog.tables.includes('studio_fulfillment_reviews'))
  report.endpoint=catalog.endpoint
  await page.getByRole('button',{name:'语义分析',exact:true}).click()
  const workbench=page.getByTestId('semantic-workbench')
  const definitions=await responseTo('semantic/definitions',()=>page.getByRole('button',{name:'配置条件',exact:true}).click())
  const definition=definitions.data.definitions.find(d=>d.name==='delivery_delay' && Number(d.version)===1)
  assert.equal(definition.status,'PUBLISHED')
  report.responses.definition=definition
  await page.getByLabel('选用谓词版本').selectOption('@delivery_delay:1')
  await page.getByLabel('订单金额大于（元）',{exact:true}).fill('500')
  await page.getByLabel('输出 token 预算',{exact:true}).fill('0')
  await screenshot('01-real-published-predicate',page.getByRole('dialog',{name:'配置研判条件',exact:true}))
  await page.getByRole('button',{name:'应用条件',exact:true}).click()
  check('真实目录中选择已发布版本并设置零输出预算',{reference:definition.reference,status:definition.status})

  const preview=await responseTo('semantic/plan',()=>page.getByRole('button',{name:'运行研判',exact:true}).click())
  assert.equal(preview.request.budgetTokens,0)
  assert.match(preview.data.plan.join('\n'),/optimizer=cascades_semantic/)
  assert.match(preview.data.plan.join('\n'),/definition=@delivery_delay:1/)
  assert.equal(preview.data.totalRows,12)
  assert.equal(preview.data.candidateRows,9)
  report.responses.preview=preview.data
  await screenshot('02-real-zero-budget-confirmation',page.getByRole('dialog',{name:'运行履约投诉研判',exact:true}))
  const run=await responseTo('semantic/run',()=>page.getByRole('button',{name:'确认运行',exact:true}).click())
  assert.equal(run.request.budgetTokens,0)
  assert.equal(run.request.rule,'@delivery_delay:1')
  assert.equal(run.data.stats.providerCalls,0)
  assert.equal(run.data.stats.providerRows,0)
  assert.equal(run.data.stats.chargedOutputTokens,0)
  assert.equal(run.data.stats.emittedRows,5)
  assert.equal(run.data.orders.length,5)
  assert.equal(run.data.orders.reduce((sum,o)=>sum+o.amountCents,0),456900)
  assert.deepEqual(run.data.orders.map(o=>o.id).sort(),sample.orders.filter(o=>o.amountCents>50000 && o.delayComplaint).map(o=>o.id).sort())
  report.responses.run=run.data
  await workbench.getByText('当前实例结果',{exact:true}).first().waitFor()
  assert.equal(await workbench.locator('.evidence tbody tr').count(),5)
  await screenshot('03-real-orders-desktop',page,false)
  await screenshot('04-real-orders-full',workbench)
  check('真实零预算查询返回五笔订单、4569元且零模型调用',run.data.stats)

  await workbench.getByText('SQL 与执行计划', { exact: true }).click()
  await workbench.getByRole('button',{name:'EXPLAIN',exact:true}).click()
  await workbench.locator('.explain-output').getByText(/optimizer=cascades_semantic/).waitFor()
  await screenshot('05-real-decision-insight',workbench.getByTestId('predicate-plan-insight'))
  await workbench.getByRole('button',{name:'执行诊断',exact:true}).click()
  assert.equal(await workbench.locator('.stats-grid>div').filter({hasText:'供应商调用批数'}).locator('strong').innerText(),'0')
  assert.equal(await workbench.locator('.stats-grid>div').filter({hasText:'最终返回订单'}).locator('strong').innerText(),'5')
  await screenshot('06-real-explain-and-telemetry',workbench)
  check('真实EXPLAIN、计划决策依据和执行诊断可见',{plan:run.data.plan,emittedRows:run.data.stats.emittedRows})

  await workbench.getByRole('button',{name:'订单证据',exact:true}).click()
  await page.setViewportSize({width:390,height:844})
  await workbench.getByRole('heading',{name:'履约投诉研判',exact:true}).waitFor()
  assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'Mobile page overflows horizontally')
  await page.evaluate(()=>{window.scrollTo(0,0);document.querySelector('.workspace')?.scrollTo(0,0)})
  await screenshot('07-real-mobile-viewport',page,false)
  await screenshot('08-real-mobile-full')
  check('390像素真实实例移动布局无页面横向溢出',{width:390,height:844})
  assert.deepEqual(report.pageErrors,[])
  assert.deepEqual(report.blockedRequests,[])
  report.status='passed'
} catch(error) {
  report.status='failed';report.error=String(error.stack || error)
  if(page) await screenshot('failure-current-page').catch(()=>{})
  throw error
} finally {
  report.finishedAt=new Date().toISOString()
  await writeFile(resolve(artifacts,'report.json'),JSON.stringify(report,null,2)+'\n')
  await browser?.close()
}
console.log('PASS real predicate browser validation; no mocks, no mutations, zero provider calls.')
