import { mkdir, readFile, rename, rm, writeFile } from 'node:fs/promises'
import { createHash, randomUUID } from 'node:crypto'
import { fieldRuleText, prepareSemanticQuery, shopSource, shopTextFields, quoteMiniobText } from '../shared/semantic-query.js'
import { readSemanticStats } from './fulfillment.js'

const directory = new URL('../.data/field-rules/', import.meta.url)
const identifier = /^[A-Za-z_][A-Za-z0-9_]*$/
const error = (message, status = 400) => Object.assign(new Error(message), { status })
const saves = new Map()

async function readConfig(file) {
  try {
    return JSON.parse(await readFile(file, 'utf8'))
  } catch (e) {
    if (e.code === 'ENOENT') return { revision: null, rules: [] }
    throw error('无法读取字段配置，请检查 Studio 数据目录。', 500)
  }
}

function checkRevision(config, revision) {
  if (config.revision !== revision) throw error('配置已在其他窗口更新，请重新加载后再操作。', 409)
}

// Serialize saves to the same table, including the revision check.
async function saveConfig(file, revision, rules, options) {
  const previous = saves.get(file.href)
  const save = (async () => {
    if (previous) await previous.catch(() => {})
    checkRevision(await readConfig(file), revision)
    const config = { revision: randomUUID(), rules, options }
    const temp = new URL(config.revision + '.tmp', directory)
    try {
      await mkdir(directory, { recursive: true })
      await writeFile(temp, JSON.stringify(config), { mode: 0o600 })
      await rename(temp, file)
      return config
    } catch {
      await rm(temp, { force: true }).catch(() => {})
      throw error('字段配置保存失败，请检查 Studio 数据目录。', 500)
    }
  })()
  saves.set(file.href, save)
  try {
    return await save
  } finally {
    if (saves.get(file.href) === save) saves.delete(file.href)
  }
}

function normalizeRules(rules, fields) {
  if (!Array.isArray(rules)) throw error('请提供字段规则列表。')
  const used = new Set()
  return rules.map(item => {
    if (!fields.includes(item?.field)) throw error('请选择当前表中的文本字段。')
    if (used.has(item.field)) throw error('每个字段只能配置一条规则。')
    used.add(item.field)
    const rule = { field: item.field }
    for (const key of ['rule', 'positiveExample', 'negativeExample']) {
      const value = item[key] ?? ''
      if (typeof value !== 'string' || /[\x00-\x1f\x7f]/.test(value)) throw error('规则与例子须使用单行文字。')
      rule[key] = value.trim()
    }
    if (!rule.rule) throw error('请填写判断规则。')
    if (rule.rule.startsWith('@') && (!/^@[A-Za-z_][A-Za-z0-9_]*:[1-9]\d*$/.test(rule.rule) ||
        rule.positiveExample || rule.negativeExample)) throw error('引用已发布版本时请使用该版本的正反例。')
    return rule
  })
}

function queryFor(table, item, options) {
  const rule = fieldRuleText(item)
  if (Buffer.byteLength(rule) > 1024) throw error(item.field + ' 的规则和例子合计超过 1024 字节，请缩短。')
  const amount = options?.order ? options.source.amountCents + ' > ' + options.minCents + '\n  AND ' : ''
  return 'SELECT * FROM ' + table + '\nWHERE ' + amount + 'SEMANTIC_MATCH(' + item.field + ', ' + quoteMiniobText(rule) + ');'
}

export async function fieldRules(action, args, endpoint, runBatch) {
  const { database, table, revision } = args
  if (typeof table !== 'string' || !identifier.test(table)) throw error('请选择有效的数据表。')
  const key = createHash('sha256').update(JSON.stringify([endpoint, database, table])).digest('hex')
  const file = new URL(key + '.json', directory)
  let [schema] = await runBatch(['DESC ' + table + ' FULL;'])
  if (table === shopSource.table && schema.error?.includes('SCHEMA_TABLE_NOT_EXIST')) {
    const { id, amountCents } = shopSource
    schema = { rows: [id, amountCents, ...shopTextFields].map(name =>
      [name, name === amountCents ? 'ints' : 'chars', null, null, name === id ? 'PK' : '', null, 'TABLE']) }
  }
  if (schema.error || schema.truncated || !schema.rows.length || schema.rows.some(row => row[6] !== 'TABLE')) {
    throw error('请从当前数据库选择一张可读取的基础表。', 422)
  }
  const fields = schema.rows.filter(([name, type]) => identifier.test(name) && ['chars', 'texts'].includes(type))
    .map(([name]) => name)
  let config = await readConfig(file)
  if (action !== 'load') checkRevision(config, revision)
  if (action === 'save') {
    const rules = normalizeRules(args.rules, fields)
    const options = { order: !!args.options?.order, budgetTokens: args.options?.budgetTokens ?? 8192 }
    if (!Number.isSafeInteger(options.budgetTokens) || options.budgetTokens < 0 || options.budgetTokens > 1000000) {
      throw error('每条查询的输出预算须为 0 至 1000000 的整数。')
    }
    if (options.order && rules.length) {
      const source = { ...args.options.source, table, comment: rules[0].field }
      const minAmount = args.options.minAmount ?? 500
      const prepared = prepareSemanticQuery({ source, minAmount, rule: fieldRuleText(rules[0]) })
      const keys = schema.rows.filter(row => String(row[4]).split(/,\s*/).includes('PK'))
      if (keys.length !== 1 || keys[0][0] !== source.id || !fields.includes(source.city) ||
          !schema.rows.some(([name, type]) => name === source.amountCents && type === 'ints')) {
        throw error('请核对订单字段。订单号须为单列主键，城市为文本，金额为整数分值。')
      }
      Object.assign(options, { source: prepared.source, minAmount, minCents: prepared.minCents })
    }
    for (const item of rules) queryFor(table, item, options)
    config = await saveConfig(file, revision, rules, options)
  }
  const rules = config.rules.map(item => ({
    ...item, sql: fields.includes(item.field) ? queryFor(table, item, config.options) : null,
  }))
  if (action !== 'run') return { fields, revision: config.revision, rules, options: config.options }
  const item = rules.find(rule => rule.field === args.field)
  if (!item?.sql) throw error('字段已变化，请重新加载并保存规则。', 409)
  const budget = 'SET semantic_budget_tokens = ' + (config.options?.budgetTokens ?? 8192) + ';'
  const [setting, result, stats] = await runBatch([budget, item.sql, 'SHOW SEMANTIC STATS;'], { semanticSql: item.sql })
  if (setting.error || result?.error) throw error(setting.error || result.error, 422)
  return { ...result, stats: stats && !stats.error && !stats.truncated ? readSemanticStats(stats) : null }
}
