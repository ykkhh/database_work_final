// One grouped scan gives both periods the same statement-level view of the data.
const identifier = /^[A-Za-z_][A-Za-z0-9_]*$/
const sensitive = /(?:password|passwd|secret|token|api_key|^pwd$)/i
const calendar = /^\d{4}-\d{2}-\d{2}$/
function fail(message) { throw Object.assign(new Error(message), { status: 422 }) }

function periodValue(value, date) {
  if (date) {
    if (typeof value === 'string' && calendar.test(value) && Number.isFinite(Date.parse(value)) &&
        new Date(value).toISOString().slice(0, 10) === value) return value
  } else if (/^-?\d{1,10}$/.test(String(value))) {
    const number = Number(value)
    if (number >= -2147483648 && number <= 2147483647) return number
  }
  fail(date ? '请输入有效的 YYYY-MM-DD 日期。' : '范围必须是 32 位整数。')
}

export function comparisonColumns(schema) {
  return schema.filter(table => identifier.test(table.table)).map(({ table, columns }) => ({
    table, columns: columns.filter(({ name }) => identifier.test(name) && !sensitive.test(name)),
  }))
}

export async function compareGroups(schema, args, execute) {
  const table = comparisonColumns(schema).find(item => item.table === args.table)
  if (!table) fail('请选择当前库中的表。')
  const field = name => table.columns.find(column => column.name === name)
  const { dimension, period, metric } = args
  const periodType = field(period)?.type || ''
  const isDate = /date/i.test(periodType)
  if (!field(dimension) || dimension === period || (!isDate && !/int/i.test(periodType))) {
    fail('分组字段和区间字段必须不同，区间字段须为日期或整数。')
  }
  if (metric !== '*' && !/int|float|double|decimal/i.test(field(metric)?.type || '')) fail('合计字段必须为数值。')
  const [a, b, c, d] = ['baseStart', 'baseEnd', 'currentStart', 'currentEnd'].map(key => periodValue(args[key], isDate))
  if (a > b || c > d || !(b < c || d < a)) fail('两个闭区间必须各自有序，且互不重叠。')
  const literal = v => isDate ? "'" + v + "'" : String(v)
  const range = (lo, hi) => '(' + period + ' >= ' + literal(lo) + ' AND ' + period + ' <= ' + literal(hi) + ')'
  const agg = metric === '*' ? 'COUNT(*)' : 'SUM(' + metric + ')'
  const sql = 'SELECT ' + dimension + ', ' + period + ', ' + agg + ' AS amount FROM ' + table.table +
    ' WHERE ' + range(a,b) + ' OR ' + range(c,d) + ' GROUP BY ' + dimension + ', ' + period + ';'
  const result = await execute({ sql, line: 1, column: 1 })
  if (result.error) fail(result.error)
  if (result.truncated) fail('分组结果已截断，无法核对总量。请缩小两个区间。')
  if (result.columns?.length !== 3) fail('查询未返回预期的三列。')
  // Accumulate the decimals actually returned by MiniOB without binary summation drift.
  const entries = new Map()
  let scale = 0
  const groups = result.rows.map(([key, periodKey, raw]) => {
    const value = periodValue(periodKey, isDate)
    const base = a <= value && value <= b
    if (!base && !(c <= value && value <= d)) fail('返回的分组超出了指定区间。')
    const match = /^(-?)(\d+)(?:\.(\d+))?(?:e([+-]?\d+))?$/i.exec(String(raw))
    if (!match || String(raw).length > 128 || Math.abs(Number(match[4] || 0)) > 308) fail('指标含有空值或无效数字，无法分解变化。')
    const places = (match[3]?.length || 0) - Number(match[4] || 0)
    scale = Math.max(scale, places)
    return { key, base, places, units: BigInt(match[1] + match[2] + (match[3] || '')) }
  })
  const format = value => {
    const digits = (value < 0n ? -value : value).toString().padStart(scale + 1, '0')
    const decimal = scale ? (digits.slice(0, -scale) + '.' + digits.slice(-scale)).replace(/0+$/, '').replace(/\.$/, '') : digits
    return (value < 0n ? '-' : '') + decimal
  }
  let baseline = 0n, current = 0n
  for (const { key, base, places, units } of groups) {
    const amount = units * 10n ** BigInt(scale - places)
    const entry = entries.get(key) || { key, base: 0n, current: 0n, seenBase: false, seenCurrent: false }
    if (base) { entry.base += amount; baseline += amount; entry.seenBase = true }
    else { entry.current += amount; current += amount; entry.seenCurrent = true }
    entries.set(key, entry)
  }
  const ranked = [...entries.values()].map(entry => ({ ...entry, delta: entry.current - entry.base }))
  const abs = n => n < 0n ? -n : n
  ranked.sort((left, right) => abs(left.delta) < abs(right.delta) ? 1 : abs(left.delta) > abs(right.delta) ? -1 :
    String(left.key).localeCompare(String(right.key), 'zh-CN'))
  const comparison = {
    dimension, metric: agg, period, baseRange: [a,b], currentRange: [c,d],
    base: format(baseline), current: format(current), delta: format(current - baseline),
    drivers: ranked.map(({ key, base, current, delta, seenBase, seenCurrent }) => ({
      key, base: format(base), current: format(current), delta: format(delta),
      presence: !seenBase ? '本期新增' : !seenCurrent ? '仅基期出现' : '两期均有',
    })),
  }
  return { sql, result, comparison }
}
