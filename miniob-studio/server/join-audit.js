import { splitSqlScript } from './sql-script.js'

function fail(message) { throw Object.assign(new Error(message), { status: 422 }) }

// Deliberately parse the supported SELECT grammar in full. A rewrite must preserve every filter.
function parseAudit(sql, schema) {
  if (typeof sql !== 'string' || sql.length > 8000 || sql.includes('\0')) fail('请输入一条订单金额查询。')
  const statements = splitSqlScript(sql)
  if (statements.length !== 1) fail('每次只核查一条 SELECT。')
  const source = statements[0].sql.replace(/;$/, '').trim()
  const tokens = source.match(/'(?:[^']*)'|[a-z_][a-z_0-9]*|-?\d+(?:\.\d+)?|<>|!=|>=|<=|[().=<>]|\s+|./gis)
    .filter(t => !/^\s+$/.test(t))
  let pos = 0
  const peek = () => tokens[pos]?.toLowerCase()
  const take = word => { if (peek() === word) { pos++; return true } return false }
  const expect = word => { if (!take(word)) fail('此处需要 ' + word + '，当前仅支持订单 SUM、等值 INNER JOIN 和 AND 筛选。') }
  const id = () => {
    const token = peek()
    if (!token || !/^[a-z_]\w*$/.test(token)) fail('需要表名、别名或字段名。')
    pos++; return token
  }
  const ref = () => { const alias = id(); expect('.'); return { alias, name: id() } }
  const relations = new Map()
  const table = () => {
    const name = id()
    if (!schema.some(t => t.table === name)) fail('当前库没有表 ' + name)
    let alias = name
    if (take('as') || (peek() && !['join','inner','where','on'].includes(peek()))) alias = id()
    if (relations.has(alias)) fail('表别名重复。')
    const value = {name, alias, text: name + (alias === name ? '' : ' ' + alias)}
    relations.set(alias,value)
    return value
  }
  const field = r => {
    const rel = relations.get(r.alias)
    if (!schema.find(t => t.table === rel?.name)?.columns.some(c => c.name === r.name)) fail('无法确认字段 ' + r.alias + '.' + r.name)
    return r.alias + '.' + r.name
  }
  expect('select'); expect('sum'); expect('(')
  const amount = ref()
  expect(')')
  if (take('as') || peek() !== 'from') id()
  expect('from')
  const order = table()
  if (order.name !== 'orders' || amount.alias !== order.alias || amount.name !== 'total_amount_cents') fail('请选择以 orders 为主表、对订单总额 total_amount_cents 求和的查询。')
  field(amount)
  const stages = [{relation:order, from:'FROM ' + order.text}]
  let item
  while (peek() === 'join' || peek() === 'inner') {
    take('inner'); expect('join')
    const rel = table()
    expect('on')
    const left = ref(); expect('='); const right = ref()
    if ((left.alias === rel.alias) === (right.alias === rel.alias)) fail('每一步 JOIN 必须把新表与前面的表连接。')
    const join = 'JOIN ' + rel.text + ' ON ' + field(left) + ' = ' + field(right)
    if (stages.length >= 5) fail('单次最多核查四步 JOIN。')
    stages.push({relation:rel, left, right, join, from:stages.at(-1).from + '\n' + join})
    if (rel.name === 'order_items') {
      if (item) fail('多份订单明细别名需要分别核查。')
      item = rel
    }
  }
  if (stages.length < 2) fail('查询至少需要一步 JOIN。')
  const filters = []
  if (take('where')) {
    do {
      const column = ref()
      const op = tokens[pos++]
      const literal = tokens[pos++]
      if (!['=','<>','!=','<','>','<=','>='].includes(op) || !/^(?:-?\d+(?:\.\d+)?|'[^']*')$/.test(literal ?? '')) fail('筛选支持字段与数字或单引号文本的比较。')
      filters.push({alias:column.alias,text:field(column)+' '+op+' '+literal})
    } while (take('and'))
  }
  if (pos !== tokens.length) fail('无法完整保留这条 SQL 的语义。请使用等值 INNER JOIN 和 AND 条件，去掉分组、排序或子查询。')
  for (const s of stages) field({alias:s.relation.alias,name:'id'})
  for (const name of ['order_no','total_amount_cents']) field({alias:order.alias,name})
  if (item) for (const name of ['quantity','unit_price_cents']) field({alias:item.alias,name})
  const seen = new Set()
  for (const stage of stages) {
    seen.add(stage.relation.alias)
    const applicable = filters.filter(f=>seen.has(f.alias))
    stage.clause = stage.from + (applicable.length ? '\nWHERE '+applicable.map(f=>f.text).join(' AND ') : '')
  }
  return {original:source+';', stages, order, item, filters}
}

const integer = value => {
  if (value == null || !/^-?\d+$/.test(String(value)) || (typeof value === 'number' && !Number.isSafeInteger(value))) fail('订单标识或金额不是可准确核对的整数。')
  return BigInt(value)
}

// Each supported INNER JOIN links one new table to exactly one earlier table.
// Root that tree at the desired grain. Each IN checks for a matching branch
// without multiplying the root row or rerunning the entire JOIN for every ID.
function sumAtGrain(root, expression, stages, filters) {
  function select(table, column, parent) {
    const conditions = filters.filter(f => f.alias === table.alias).map(f => f.text)
    for (const {left, right} of stages.slice(1)) {
      const [local, other] = left.alias === table.alias ? [left, right] : [right, left]
      if (local.alias !== table.alias || other.alias === parent) continue
      const next = stages.find(s => s.relation.alias === other.alias).relation
      const branch = select(next, other.alias + '.' + other.name, table.alias)
      conditions.push(local.alias + '.' + local.name + ' IN (' + branch + ')')
    }
    return 'SELECT ' + column + ' FROM ' + table.text + (conditions.length ? '\nWHERE ' + conditions.join(' AND ') : '')
  }
  return select(root, expression) + ';'
}

export async function auditOrderJoin(sql, schema, executeBatch) {
  const {original, stages, order, item, filters} = parseAudit(sql, schema)
  const a = order.alias
  const plans = stages.map((s,i) => {
    const ids = stages.slice(1,i+1).map(step => step.relation.alias+'.id')
    const columns = [a+'.id',a+'.order_no',a+'.total_amount_cents',...ids]
    if (s === stages.at(-1) && item) columns.push(item.alias+'.quantity',item.alias+'.unit_price_cents')
    return 'SELECT '+columns.join(', ')+'\n'+s.clause+';'
  })
  const choices = [{key:'order',label:'订单总额',sql:sumAtGrain(order,'SUM(total_amount_cents)',stages,filters)}]
  if (item) choices.push({key:'item',label:'商品明细小计',sql:sumAtGrain(item,'SUM(quantity * unit_price_cents)',stages,filters)})
  const queries = [...plans,original,...choices.map(c=>c.sql)]
  const results = await executeBatch(queries)
  if (!Array.isArray(results) || results.some(r=>r?.error)) fail(results?.find(r=>r?.error)?.error || '查询执行失败。')
  if (results.length !== queries.length || results.some(r=>!Array.isArray(r?.rows) || r.truncated)) fail('诊断数据不完整或超过返回上限，请缩小 WHERE 范围再核查。')
  const maps = []
  const witnesses = []
  const steps = stages.map((stage,i) => {
    const counts = new Map()
    const paths = new Map()
    const examples = new Map()
    let cents = 0n
    for (const row of results[i].rows) {
      const [id,,amount] = row
      const key = String(integer(id))
      counts.set(key,(counts.get(key)||0)+1)
      cents += integer(amount)
      if (i) {
        const path = JSON.stringify([key,...row.slice(3,2+i)])
        const matches = paths.get(path) || []
        matches.push(row)
        paths.set(path,matches)
        if (matches.length > 1 && !examples.has(key)) examples.set(key,matches)
      }
    }
    if (!i && [...counts.values()].some(n=>n!==1)) fail('orders.id 存在重复，无法按订单身份核对。')
    for (const key of counts.keys()) {
      if (i && !maps[i-1].has(key)) fail('分步查询的订单集合发生变化，请重试。')
    }
    maps.push(counts)
    witnesses.push(examples)
    return {join:stage.join || stage.from,rows:results[i].rows.length,orders:counts.size,cents:String(cents),expandedOrders:examples.size}
  })
  const finalRows = results[stages.length-1].rows
  const uniqueOrders = new Map(), uniqueItems = new Map()
  const itemIndex = stages.findIndex(s=>s.relation === item)
  for (const row of finalRows) {
    const key = String(integer(row[0]))
    const value = integer(row[2])
    if (uniqueOrders.has(key) && uniqueOrders.get(key)!==value) fail('同一订单金额不一致，请核对主键后重试。')
    uniqueOrders.set(key,value)
    if (item) {
      const line = String(integer(row[2+itemIndex]))
      const subtotal = integer(row.at(-1))*integer(row.at(-2))
      if (uniqueItems.has(line) && uniqueItems.get(line)!==subtotal) fail('同一明细的小计不一致，无法核对。')
      uniqueItems.set(line,subtotal)
    }
  }
  function verified(result,expected) {
    if (result.rows.length !== 1 || result.rows[0].length !== 1) fail('未取得完整合计。')
    const value = result.rows[0][0]
    if (finalRows.length ? integer(value)!==expected : value !== null) fail('SQL 合计与逐行金额不一致，请检查数据是否变化或金额是否溢出。')
    return value === null ? null : String(value)
  }
  const baseline = verified(results[stages.length],BigInt(steps.at(-1).cents))
  for (const [i,choice] of choices.entries()) {
    const values = choice.key==='order' ? uniqueOrders : uniqueItems
    const sum = [...values.values()].reduce((s,v)=>s+v,0n)
    choice.cents = verified(results[stages.length+1+i],sum)
    choice.difference = baseline === null ? null : String(BigInt(choice.cents)-BigInt(baseline))
  }
  for (const [i,step] of steps.entries()) {
    const examples = witnesses[i]
    const key = [...examples.keys()].find(k=>(maps.at(-1).get(k)||0)>1) ?? examples.keys().next().value
    if (!key) continue
    const evidence = examples.get(key)
    const row = evidence[0]
    step.example = {id:key,orderNo:row[1],cents:String(row[2]),before:maps[i-1].get(key),after:maps[i].get(key),matchesForInput:evidence.length,
      columns:stages.slice(1,i+1).map(s=>s.relation.alias+'.id'),matches:evidence.slice(0,5).map(r=>r.slice(3,3+i))}
  }
  return {sql:original,result:results[stages.length],audit:{steps,baseline,choices,duplicateOrders:[...maps.at(-1).values()].filter(n=>n>1).length}}
}
