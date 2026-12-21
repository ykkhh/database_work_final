import { DATACHAT_LIMITS } from '../shared/datachat-limits.js'
import fs from 'node:fs/promises'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const serverDir = path.dirname(fileURLToPath(import.meta.url))
const studioDir = path.dirname(serverDir)
const DEFAULT_FILE = path.join(studioDir, '.data', 'chat-history.json')
const databasePattern = /^[A-Za-z_][A-Za-z0-9_]*$/
const sessionPattern = /^[A-Za-z0-9_-]{8,80}$/
const MAX_TURNS = 20
const MAX_SESSIONS_PER_DATABASE = 20
const MAX_FILE_BYTES = 2 * 1024 * 1024

function invalid(message) {
  return Object.assign(new Error(message), { status: 400 })
}

function stringValue(value, max, fallback = '') {
  return typeof value === 'string' ? value.slice(0, max) : fallback
}

function normalizeChart(chart) {
  if (!chart || typeof chart !== 'object' || Array.isArray(chart) || typeof chart.type !== 'string') return null
  return {
    type: chart.type.slice(0, 32),
    x: Number.isInteger(chart.x) ? chart.x : null,
    ...(Number.isInteger(chart.y2) ? { y2: chart.y2 } : {}),
    y: Number.isInteger(chart.y) ? chart.y : null,
  }
}

function normalizeResult(result) {
  if (!result || typeof result !== 'object' || Array.isArray(result)) return null
  return {
    columns: Array.isArray(result.columns) ? result.columns.slice(0, 64).map(name => stringValue(name, 128)) : [],
    rows: [],
    rowCount: Number.isInteger(result.rowCount) ? Math.max(0, result.rowCount)
      : Array.isArray(result.rows) ? Math.min(result.rows.length, 1000) : 0,
    truncated: Boolean(result.truncated),
    error: result.error ? stringValue(result.error, 1000) : undefined,
    duration: Number.isFinite(result.duration) ? Math.max(0, Math.round(result.duration)) : null,
    restored: true,
  }
}

function normalizeQuery(query) {
  if (!query || typeof query !== 'object' || Array.isArray(query) || typeof query.sql !== 'string') return null
  return {
    sql: query.sql.slice(0, 8000),
    purpose: stringValue(query.purpose, 80),
    chart: normalizeChart(query.chart),
    result: normalizeResult(query.result),
  }
}

function normalizeAnswer(answer) {
  if (!answer || typeof answer !== 'object' || Array.isArray(answer)) return undefined
  return {
    message: stringValue(answer.message, 4000),
    analysisError: answer.analysisError ? stringValue(answer.analysisError, 1000) : undefined,
    queries: Array.isArray(answer.queries)
      ? answer.queries.slice(0, DATACHAT_LIMITS.queries).map(normalizeQuery).filter(Boolean)
      : [],
  }
}

function normalizeTurn(turn) {
  if (!turn || typeof turn !== 'object' || Array.isArray(turn)) return null
  const question = stringValue(turn.question, 2000).trim()
  if (!question) return null
  const answer = normalizeAnswer(turn.answer)
  return {
    question,
    ...(answer ? { answer } : {}),
    ...(turn.error ? { error: stringValue(turn.error, 1000) } : {}),
    ...(turn.cancelled ? { cancelled: true } : {}),
  }
}

function emptyStore() {
  return { version: 1, databases: {} }
}

export class ChatHistoryStore {
  constructor(filePath = DEFAULT_FILE) {
    this.filePath = filePath
    this.queue = Promise.resolve()
  }

  key(database, session) {
    if (!databasePattern.test(database || '')) throw invalid('数据库名称无效。')
    if (!sessionPattern.test(session || '')) throw invalid('DataChat 会话标识无效。')
    return { database, session }
  }

  async read() {
    try {
      const text = await fs.readFile(this.filePath, 'utf8')
      if (Buffer.byteLength(text) > MAX_FILE_BYTES) return emptyStore()
      const parsed = JSON.parse(text)
      if (parsed?.version !== 1 || !parsed.databases || typeof parsed.databases !== 'object') return emptyStore()
      return parsed
    } catch (error) {
      if (error.code === 'ENOENT') return emptyStore()
      if (error instanceof SyntaxError) return emptyStore()
      throw error
    }
  }

  async write(store) {
    const text = JSON.stringify(store, null, 2)
    if (Buffer.byteLength(text) > MAX_FILE_BYTES) throw invalid('DataChat 历史记录超过本地存储上限。')
    await fs.mkdir(path.dirname(this.filePath), { recursive: true })
    const temporary = `${this.filePath}.${process.pid}.${Date.now()}.tmp`
    await fs.writeFile(temporary, text, { encoding: 'utf8', mode: 0o600 })
    await fs.rename(temporary, this.filePath)
  }

  mutate(operation) {
    const run = this.queue.then(operation, operation)
    this.queue = run.catch(() => {})
    return run
  }

  async get(database, session) {
    const key = this.key(database, session)
    return this.mutate(async () => {
      const store = await this.read()
      return store.databases[key.database]?.sessions?.[key.session] ?? { turns: [], updatedAt: null }
    })
  }

  async save(database, session, turns) {
    const key = this.key(database, session)
    if (!Array.isArray(turns)) throw invalid('DataChat 对话内容无效。')
    const normalized = turns.slice(-MAX_TURNS).map(normalizeTurn).filter(Boolean)
    return this.mutate(async () => {
      const store = await this.read()
      const databaseEntry = store.databases[key.database] ??= { sessions: {} }
      databaseEntry.sessions[key.session] = {
        updatedAt: new Date().toISOString(),
        turns: normalized,
      }
      const sessions = Object.entries(databaseEntry.sessions)
        .sort((left, right) => String(right[1].updatedAt).localeCompare(String(left[1].updatedAt)))
      for (const [oldSession] of sessions.slice(MAX_SESSIONS_PER_DATABASE)) delete databaseEntry.sessions[oldSession]
      await this.write(store)
      return { turns: normalized, updatedAt: databaseEntry.sessions[key.session].updatedAt }
    })
  }

  async clear(database, session) {
    const key = this.key(database, session)
    return this.mutate(async () => {
      const store = await this.read()
      if (store.databases[key.database]?.sessions) {
        delete store.databases[key.database].sessions[key.session]
        if (!Object.keys(store.databases[key.database].sessions).length) delete store.databases[key.database]
        await this.write(store)
      }
      return { cleared: true }
    })
  }
}

export const chatHistoryStore = new ChatHistoryStore(
  process.env.DATACHAT_HISTORY_FILE || DEFAULT_FILE,
)

export { MAX_TURNS }
