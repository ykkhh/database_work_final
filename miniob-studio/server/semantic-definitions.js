import { quoteMiniobText } from '../shared/semantic-query.js'

const invalid = message => Object.assign(new Error(message), { status: 400 })
function identity(args) {
  if (typeof args.name !== 'string' || !/^[A-Za-z_][A-Za-z0-9_]{0,62}$/.test(args.name)) throw invalid('口径名称须以字母或下划线开头，只含字母、数字和下划线，最多 63 个字符。')
  if (!Number.isSafeInteger(args.version) || args.version < 1 || args.version > 2147483647) throw invalid('口径版本须为 1 至 2147483647 的整数。')
  return `${args.name} VERSION ${args.version}`
}
function literal(value, label) {
  if (typeof value !== 'string' || !value.trim() || /[\u0000-\u001f\u007f]/.test(value) || Buffer.byteLength(value) > 1024) throw invalid(`${label}须为非空单行文本，UTF-8 长度不超过 1024 字节。`)
  return quoteMiniobText(value.trim())
}
function checked(result) {
  if (!result || result.error || result.truncated) throw Object.assign(new Error(result?.error || '口径目录返回不完整。'), { status: 422 })
  return result
}
export async function semanticDefinitions(action, args, runBatch) {
  if (action === 'create') {
    const name = identity(args)
    const rule = literal(args.rule, '判断规则')
    const positive = literal(args.positiveExample, '正例')
    const negative = literal(args.negativeExample, '反例')
    checked((await runBatch([`CREATE SEMANTIC ${name} AS ${rule} POSITIVE ${positive} NEGATIVE ${negative} DRAFT;`]))[0])
  } else if (action === 'publish') {
    checked((await runBatch([`ALTER SEMANTIC ${identity(args)} PUBLISHED;`]))[0])
  } else if (action !== 'list') throw invalid('未知的口径操作。')
  const result = checked((await runBatch(['SHOW SEMANTIC DEFINITIONS;']))[0])
  const definitions = result.rows.map(row => {
    const item = Object.fromEntries(result.columns.map((column, i) => [String(column).toLowerCase(), row[i]]))
    return { ...item, version: Number(item.version), status: String(item.status).toUpperCase(), reference: `@${item.name}:${item.version}` }
  })
  return { definitions }
}
