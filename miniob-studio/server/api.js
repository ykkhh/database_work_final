import mysql from 'mysql2'
import { performance } from 'node:perf_hooks'
import { splitSqlScript, validateStatement } from './sql-script.js'
import { deepseekConfig } from './deepseek.js'
import { analyzeDatabase, DATACHAT_LIMITS } from './datachat.js'
import { auditOrderJoin } from './join-audit.js'
import { comparisonColumns, compareGroups } from './compare-groups.js'
import { fulfillmentQuery, loadFulfillmentSample, compareSemanticExecution } from './fulfillment.js'
import { semanticDefinitions } from './semantic-definitions.js'
import { datachatCache, invalidationTargets } from './datachat-cache.js'
import { chatHistoryStore } from './datachat-history.js'
import { loadShopSample } from './shop-sample.js'
import { fieldRules } from './field-rules.js'
const socketPath = process.env.MINIOB_SOCKET
const host = process.env.MINIOB_HOST || '127.0.0.1'
const port = Number(process.env.MINIOB_PORT || 6789)
const endpoint = socketPath || `${host}:${port}`
const maxRows = 1000
const maxResultBytes = 4 * 1024 * 1024
const requestLimit = 128 * 1024
const databaseName = /^[A-Za-z_][A-Za-z0-9_]*$/

function execute(connection, sql, budget) {
  return new Promise((resolve, reject) => {
    const startedAt = performance.now()
    const rows = []
    let columns = []
    let message = ''
    let affectedRows = null
    let truncated = false

    connection.query(sql)
      .on('fields', fields => { columns = fields?.map(field => field.name) ?? [] })
      .on('result', row => {
        if (!Array.isArray(row)) {
          message = row.info || '执行成功'
          affectedRows = row.affectedRows ?? null
          return
        }
        if (truncated) return
        const bytes = Buffer.byteLength(JSON.stringify(row))
        if (rows.length === maxRows || bytes > budget.bytes) truncated = true
        else {
          budget.bytes -= bytes
          rows.push(row)
        }
      })
      .on('error', reject)
      .on('end', () => resolve({
        columns, rows, message, affectedRows, truncated,
        duration: Math.round(performance.now() - startedAt),
      }))
  })
}

function sqlError(error) {
  return error.sqlMessage || error.message
}

function diagnostic(error, statement = error.statement) {
  if (error.diagnostic) return error.diagnostic
  const fromMiniob = typeof error.sqlMessage === 'string'
  const code = fromMiniob ? error.sqlMessage.match(/^[A-Z][A-Z0-9_]+\b/)?.[0] : error.code
  const location = fromMiniob && /^(?:SQL_SYNTAX) > line (\d+), column (\d+):/.exec(error.sqlMessage)
  const line = location ? Number(location[1]) : undefined
  return {
    source: fromMiniob ? 'miniob' : error.status ? 'gateway' : 'connection',
    code,
    position: location ? {
      line: (statement?.line ?? 1) + line - 1,
      column: (line === 1 ? (statement?.column ?? 1) - 1 : 0) + Number(location[2]),
    } : undefined,
  }
}

async function runStatements(statements, database = 'sys', options = {}) {
  const connection = mysql.createConnection({
    ...(socketPath ? { socketPath } : { host, port }),
    user: 'miniob',
    connectTimeout: 3000,
    rowsAsArray: true,
    charset: 'UTF8_GENERAL_CI',
    flags: '-LOCAL_FILES,-MULTI_STATEMENTS',
  })
  const results = []
  const budget = { bytes: maxResultBytes }
  let transactionOpen = false
  let stopped = false
  let forceClose = false
  let notice = ''
  let currentStatement
  let comparisonSnapshot

  const hasSemanticQuery = options.semanticSql || options.semanticSqls || statements.some(statement => /\bSEMANTIC_MATCH\s*\(/i.test(statement.sql))
  const clearsDatabase = statements.some(statement => /^CLEAR\s+DATABASE\s*;?$/i.test(statement.sql))
  const timeout = options.semanticComparison ? 600000 : hasSemanticQuery ? 180000 : statements.length === 1 && !clearsDatabase ? 12000 : 60000
  let timer
  const failedConnection = new Promise((_, reject) => {
    connection.on('error', reject)
    timer = setTimeout(() => reject(Object.assign(new Error('等待 MiniOB 响应超时。'), { code: 'OB_TIMEOUT' })), timeout)
  })

  async function run() {
    if (database !== 'sys') await execute(connection, `USE \`${database}\`;`, budget)
    for (const statement of statements) {
      if (stopped) return
      currentStatement = statement
      const startedAt = performance.now()
      try {
        validateStatement(statement.sql)
        const result = await execute(connection, statement.sql, budget)
        if (stopped) return
        if (options.semanticComparison && results.length === 1) {
          const count = Number(result.rows[0]?.[0])
          if (!Number.isSafeInteger(count) || count < 0 || count > options.maxComparisonRows) {
            throw Object.assign(new Error('对照执行前发现表已变化或超过 16 行，已在调用模型前停止。'), { status: 422 })
          }
        }
        if (options.semanticComparison && statement.sql === options.snapshotSql) {
          const fingerprint = JSON.stringify(result.rows)
          if (result.truncated || result.rows.length > options.maxComparisonRows ||
              (comparisonSnapshot != null && fingerprint !== comparisonSnapshot)) {
            throw Object.assign(new Error('对照期间源表内容发生变化，已停止；请在静态小样本上重新运行。'), { status: 409 })
          }
          comparisonSnapshot = fingerprint
        }
        const command = statement.sql.match(/^[A-Za-z]+/)?.[0].toUpperCase()
        if (command === 'BEGIN') transactionOpen = true
        else if (command === 'COMMIT' || command === 'ROLLBACK') transactionOpen = false
        const use = /^USE\s+(?:`([A-Za-z_][A-Za-z0-9_]*)`|([A-Za-z_][A-Za-z0-9_]*))\s*;?$/i.exec(statement.sql)
        if (use) database = use[1] ?? use[2]
        for (const target of invalidationTargets(statement.sql, database)) {
          datachatCache.invalidateDatabase(target)
        }
        results.push({ ...statement, ...result, database })
      } catch (error) {
        if (statements.length === 1 || (!error.sqlMessage && !error.status)) throw error
        let semanticStats
        if ((statement.sql === options.semanticSql || options.semanticSqls?.includes(statement.sql)) && error.sqlMessage) {
          try {
            semanticStats = await execute(connection, 'SHOW SEMANTIC STATS;', budget)
          } catch { /* The original query error is useful even if the connection closed. */ }
        }
        results.push({
          ...statement, database, error: sqlError(error), diagnostic: diagnostic(error, statement),
          duration: Math.round(performance.now() - startedAt),
          ...(semanticStats ? { semanticStats } : {}),
        })
        break
      }
    }
    if (transactionOpen && !stopped) {
      try {
        await execute(connection, 'ROLLBACK;', budget)
        notice = '已向 MiniOB 执行 ROLLBACK 结束未关闭的事务。'
      } catch (error) {
        notice = '结束事务失败：' + sqlError(error)
      }
    }
  }

  try {
    await Promise.race([run(), failedConnection])
  } catch (error) {
    forceClose = !error.sqlMessage && !error.status
    if (statements.length === 1 || !results.length || results.length === statements.length) {
      error.statement = currentStatement
      throw error
    }
    const statement = statements[results.length]
    results.push({ ...statement, database, error: sqlError(error), diagnostic: diagnostic(error, statement) })
  } finally {
    stopped = true
    clearTimeout(timer)
    if (forceClose) connection.destroy()
    else connection.end()
  }

  if (statements.length === 1) {
    const { sql, line, column, ...result } = results[0]
    return notice ? { ...result, notice } : result
  }
  return { database, results, total: statements.length, notice }
}

function query(sql, database) {
  return runStatements([{ sql, line: 1, column: 1 }], database)
}

function send(res, status, data) {
  res.writeHead(status, {
    'Content-Type': 'application/json; charset=utf-8',
    'Cache-Control': 'no-store',
    'X-Content-Type-Options': 'nosniff',
  })
  res.end(JSON.stringify(data))
}

function validateDatabase(database) {
  if (typeof database !== 'string' || !databaseName.test(database)) {
    throw Object.assign(new Error('请输入有效的数据库名称。'), { status: 400 })
  }
  return database
}

async function readJson(req, invalidMessage, limit = requestLimit) {
  const chunks = []
  let size = 0
  for await (const chunk of req.iterator({ destroyOnReturn: false })) {
    size += chunk.length
    if (size > limit) {
      req.resume()
      throw Object.assign(new Error('请求内容过长。'), { status: 413 })
    }
    chunks.push(chunk)
  }
  try {
    const payload = JSON.parse(Buffer.concat(chunks).toString('utf8'))
    if (!payload || typeof payload !== 'object' || Array.isArray(payload)) throw new Error()
    return payload
  } catch {
    throw Object.assign(new Error(invalidMessage), { status: 400 })
  }
}

async function readQuery(req) {
  const invalidMessage = '请输入有效的 SQL。'
  const { sql, database = 'sys' } = await readJson(req, invalidMessage, 512 * 1024)
  if (typeof sql !== 'string' || !sql.trim() || sql.includes('\0')) {
    throw Object.assign(new Error(invalidMessage), { status: 400 })
  }
  return { statements: splitSqlScript(sql), database: validateDatabase(database) }
}

export function normalizeSchemaRows(rows) {
  return rows.map(row => {
    const [name, type, length, nullable, key, references, object] = row
    return {
      name: String(name),
      type: String(type),
      length: length == null ? null : String(length),
      nullable: nullable == null ? null : nullable === 'YES',
      key: key ? String(key) : '',
      references: references ? String(references).split(', ').filter(Boolean) : [],
      object: object === 'VIEW' ? 'VIEW' : 'TABLE',
    }
  })
}

async function describeTables(names, database, full) {
  const descriptions = await runStatements(names.map(name => ({
    sql: `DESC ${name}${full ? ' FULL' : ''};`, line: 1, column: 1,
  })), database)
  return descriptions.results || [descriptions]
}

async function readSchema(database) {
  const tables = await query('SHOW TABLES;', database)
  if (tables.truncated || tables.rows.length > 200) {
    throw Object.assign(new Error('当前数据库超过 200 个对象，无法读取完整表结构。'), { status: 422 })
  }
  const names = tables.rows.map(([name]) => name).filter(name => databaseName.test(name))
  if (!names.length) return []
  let results = await describeTables(names, database, true)
  if (results.some(result => result.error?.startsWith('SQL_SYNTAX'))) {
    // Older MiniOB builds may not support DESC ... FULL. Keep their existing
    // DataChat usable while the current kernel returns complete metadata.
    results = await describeTables(names, database, false)
  }
  const failed = results.find(result => result.error)
  if (failed) throw Object.assign(new Error(`无法读取表结构。 ${failed.error}`), { status: 422 })
  const schema = results.map((result, index) => ({
    table: names[index],
    object: result.rows[0]?.[6] === 'VIEW' ? 'VIEW' : 'TABLE',
    columns: normalizeSchemaRows(result.rows),
  }))
  if (results.some(result => result.truncated) || Buffer.byteLength(JSON.stringify(schema)) > 64 * 1024) {
    throw Object.assign(new Error('当前数据库表结构过大，超过 DataChat 的上下文限制。'), { status: 422 })
  }
  return schema
}

function validHistoryQuery(query) {
  if (!query || typeof query !== 'object' || Array.isArray(query) ||
      typeof query.sql !== 'string' || !query.sql.trim() || query.sql.length > 8000 ||
      (query.error !== undefined && typeof query.error !== 'boolean') ||
      (query.resultTruncated !== undefined && typeof query.resultTruncated !== 'boolean') ||
      (query.rowCount !== undefined && (!Number.isInteger(query.rowCount) || query.rowCount < 0 || query.rowCount > 1000))) {
    return false
  }
  if (query.chart == null) return true
  return typeof query.chart === 'object' && !Array.isArray(query.chart) &&
    typeof query.chart.type === 'string' && query.chart.type.length <= 32 &&
    (query.chart.x == null || Number.isInteger(query.chart.x)) &&
    (query.chart.y == null || Number.isInteger(query.chart.y))
}

function historyQueries(turn) {
  if (Array.isArray(turn.queries)) return turn.queries
  return turn.sql ? [{ sql: turn.sql }] : []
}

function cleanHistoryQuery({ sql, chart, rowCount, resultTruncated, error }) {
  return {
    sql,
    chart: chart ? { type: chart.type, x: chart.x ?? null, y: chart.y ?? null, ...(Number.isInteger(chart.y2) ? { y2: chart.y2 } : {}) } : null,
    rowCount: rowCount ?? null,
    resultTruncated: Boolean(resultTruncated),
    error: Boolean(error),
  }
}

async function askDatabase(req) {
  const { question, database, history = [] } = await readJson(req, '请输入有效的 DataChat 请求。')
  validateDatabase(database)
  if (typeof question !== 'string' || !question.trim() || question.length > 2000) {
    throw Object.assign(new Error('请输入 1 到 2000 个字符的问题。'), { status: 400 })
  }
  if (!Array.isArray(history) || history.length > 4 || history.some(turn =>
    typeof turn?.question !== 'string' || turn.question.length > 2000 ||
    typeof turn.message !== 'string' || turn.message.length > 4000 ||
    (turn.sql !== null && (typeof turn.sql !== 'string' || turn.sql.length > 8000)) ||
    !Array.isArray(historyQueries(turn)) || historyQueries(turn).length > DATACHAT_LIMITS.history_queries_per_turn ||
    !historyQueries(turn).every(validHistoryQuery)
  )) {
    throw Object.assign(new Error('DataChat 对话记录格式无效。'), { status: 400 })
  }
  const config = await deepseekConfig()
  const schema = await readSchema(database)
  if (!schema.length) {
    return { queries: [], message: '当前数据库暂无可查询的表或视图。', limits: DATACHAT_LIMITS }
  }
  const context = {
    date: new Intl.DateTimeFormat('sv-SE').format(new Date()),
    database, schema, question: question.trim(),
    history: history.map(turn => ({
      question: turn.question,
      message: turn.message,
      sql: turn.sql,
      queries: historyQueries(turn).map(cleanHistoryQuery),
    })),
  }
  return analyzeDatabase(config, context, statement => {
    return datachatCache.run(database, statement.sql, async () => {
      try {
        return await runStatements([statement], database)
      } catch (error) {
        return { error: sqlError(error), diagnostic: diagnostic(error, statement) }
      }
    })
  }, sql => runJoinAudit(sql, schema, database))
}

async function runJoinAudit(sql, schema, database) {
  return auditOrderJoin(sql, schema, async queries => {
    const batch = await runStatements(queries.map(sql => ({sql, line:1, column:1})), database)
    return batch.results
  })
}

export async function miniobApi(req, res, next) {
  const path = req.url.split('?')[0]
  if (!path.startsWith('/api/')) return next()

  try {
    if (req.method === 'GET' && path === '/api/catalog') {
      const params = new URL(req.url, 'http://localhost').searchParams
      const database = validateDatabase(params.get('database') ?? 'sys')
      let databases
      try {
        databases = (await query('SHOW DATABASES;')).rows.map(([name]) => name)
      } catch (error) {
        // Older MiniOB builds only expose the default database.
        if (database !== 'sys' || !error.sqlMessage?.startsWith('SQL_SYNTAX')) throw error
        databases = ['sys']
      }
      const result = await query('SHOW TABLES;', database)
      return send(res, 200, {
        endpoint, database, databases, tables: result.rows.map(([table]) => table),
        truncated: result.truncated,
      })
    }

    if (req.method === 'GET' && path === '/api/compare-schema') {
      const database = validateDatabase(new URL(req.url, 'http://localhost').searchParams.get('database') ?? 'sys')
      return send(res, 200, comparisonColumns(await readSchema(database)))
    }
    if (req.method === 'GET' && path === '/api/datachat/cache') {
      return send(res, 200, datachatCache.snapshot())
    }
    if (req.method === 'GET' && path === '/api/datachat/history') {
      const params = new URL(req.url, 'http://localhost').searchParams
      const database = validateDatabase(params.get('database') ?? 'sys')
      return send(res, 200, await chatHistoryStore.get(database, params.get('session') ?? ''))
    }

    const fieldRoute = /^\/api\/semantic\/fields\/(load|save|run)$/.exec(path)
    const semanticRoute = fieldRoute || ['/api/semantic/sample', '/api/semantic/plan', '/api/semantic/run', '/api/semantic/compare',
      '/api/semantic/definitions', '/api/semantic/definitions/create', '/api/semantic/definitions/publish'].includes(path)
    if (req.method === 'POST' && (semanticRoute ||
        ['/api/query', '/api/ask', '/api/compare', '/api/join-audit', '/api/datachat/cache/clear',
          '/api/datachat/history/save', '/api/datachat/history/clear'].includes(path))) {
      const origin = req.headers.origin
      const acceptsOrigin = !origin || ['http', 'https'].some(protocol => origin === `${protocol}://${req.headers.host}`)
      if (!acceptsOrigin || req.headers['sec-fetch-site'] === 'cross-site') {
        return send(res, 403, { error: '查询请求必须来自当前工作台。' })
      }
      if (req.headers['content-type']?.split(';')[0] !== 'application/json') {
        return send(res, 415, { error: '请使用 JSON 提交查询。' })
      }
      if (path === '/api/datachat/cache/clear') {
        await readJson(req, '请输入有效的清空请求。')
        const removed = datachatCache.clear()
        return send(res, 200, { removed, ...datachatCache.snapshot() })
      }
      if (path === '/api/datachat/history/save') {
        const args = await readJson(req, '请输入有效的 DataChat 历史记录。')
        const database = validateDatabase(args.database)
        return send(res, 200, await chatHistoryStore.save(database, args.session, args.turns))
      }
      if (path === '/api/datachat/history/clear') {
        const args = await readJson(req, '请输入有效的清空请求。')
        const database = validateDatabase(args.database)
        return send(res, 200, await chatHistoryStore.clear(database, args.session))
      }
      if (semanticRoute) {
        const args = await readJson(req, '请输入有效的履约查询参数。')
        const database = validateDatabase(args.database)
        const runBatch = async (sql, options) => {
          const statements = sql.map(text => ({ sql: text, line: 1, column: 1 }))
          try {
            const data = await runStatements(statements, database, options)
            return data.results || [data]
          } catch (error) {
            if (sql.length === 1 && error.sqlMessage) return [{ error: error.sqlMessage }]
            throw error
          }
        }
        if (fieldRoute) return send(res, 200, await fieldRules(fieldRoute[1], args, endpoint, runBatch))
        if (path.endsWith('/sample')) {
          const load = args.sample === 'reviews' ? loadFulfillmentSample : loadShopSample
          return send(res, 200, await load(database, runBatch))
        }
        const result = path.startsWith('/api/semantic/definitions')
          ? await semanticDefinitions(path.endsWith('/create') ? 'create' : path.endsWith('/publish') ? 'publish' : 'list', args, runBatch)
          : path.endsWith('/compare') ? await compareSemanticExecution(args, runBatch)
          : await fulfillmentQuery(args, runBatch, path.endsWith('/run'))
        return send(res, 200, result)
      }
      if (path === '/api/ask') return send(res, 200, await askDatabase(req))
      if (path === '/api/join-audit') {
        const args = await readJson(req, '请提交待核查的 SQL。')
        const database = validateDatabase(args.database)
        return send(res, 200, await runJoinAudit(args.sql, await readSchema(database), database))
      }
      if (path === '/api/compare') {
        const args = await readJson(req, '请输入对比条件。')
        const database = validateDatabase(args.database)
        const answer = await compareGroups(await readSchema(database), args, stmt => runStatements([stmt], database))
        return send(res, 200, answer)
      }
      const { statements, database } = await readQuery(req)
      return send(res, 200, await runStatements(statements, database))
    }

    return send(res, 404, { error: '接口不存在。' })
  } catch (error) {
    if (res.destroyed) return
    const unavailable = !error.status && !error.sqlMessage
    const message = unavailable
      ? `无法连接 MiniOB（${endpoint}）。${error.message}`
      : error.sqlMessage || error.message
    return send(res, error.status || (unavailable ? 502 : 422), {
      error: message, diagnostic: diagnostic(error), ...(unavailable ? { endpoint } : {}),
      ...(error.semanticStats ? { stats: error.semanticStats } : {}),
    })
  }
}
