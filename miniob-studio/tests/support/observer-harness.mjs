import { spawn } from 'node:child_process'
import fs from 'node:fs/promises'
import net from 'node:net'
import os from 'node:os'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import mysql from 'mysql2/promise'

const testsDir = path.dirname(path.dirname(fileURLToPath(import.meta.url)))
const studioDir = path.dirname(testsDir)
export const repositoryRoot = path.dirname(studioDir)

const DEFAULT_OBSERVER = path.join(repositoryRoot, 'miniob', 'build', 'bin', 'observer')
const DEFAULT_CONFIG = path.join(repositoryRoot, 'miniob', 'etc', 'observer.ini')
const DEFAULT_LIBRARY_DIR = path.join(repositoryRoot, 'miniob', 'deps', '3rd', 'usr', 'local', 'lib')

const sleep = milliseconds => new Promise(resolve => setTimeout(resolve, milliseconds))

async function freePort() {
  const server = net.createServer()
  await new Promise((resolve, reject) => {
    server.once('error', reject)
    server.listen(0, '127.0.0.1', resolve)
  })
  const { port } = server.address()
  await new Promise(resolve => server.close(resolve))
  return port
}

async function waitFor(predicate, { timeoutMs = 10000, intervalMs = 50, description = 'condition' } = {}) {
  const deadline = Date.now() + timeoutMs
  let lastError
  while (Date.now() < deadline) {
    try {
      const value = await predicate()
      if (value) return value
    } catch (error) {
      lastError = error
    }
    await sleep(intervalMs)
  }
  const suffix = lastError ? `: ${lastError.message}` : ''
  throw new Error(`Timed out waiting for ${description}${suffix}`)
}

function messageText(error) {
  return String(error?.sqlMessage || error?.message || error)
}

export class ObserverSession {
  constructor(connection, observer) {
    this.connection = connection
    this.observer = observer
    this.closed = false
  }

  async query(sql) {
    const [rows] = await this.connection.query(sql)
    return rows
  }

  async begin() {
    await this.query('BEGIN;')
  }

  async commit() {
    await this.query('COMMIT;')
  }

  async rollback() {
    try {
      await this.query('ROLLBACK;')
    } catch (error) {
      // A write conflict can leave the connection in an error state where
      // rollback itself is the best diagnostic, not a masked pass.
      throw new Error(`ROLLBACK failed: ${messageText(error)}`)
    }
  }

  async close() {
    if (this.closed) return
    this.closed = true
    await this.connection.end()
  }

  destroy() {
    if (this.closed) return
    this.closed = true
    this.connection.destroy()
  }
}

export class ObserverHarness {
  constructor({
    observerPath = process.env.MINIOB_OBSERVER || DEFAULT_OBSERVER,
    configPath = process.env.MINIOB_OBSERVER_CONFIG || DEFAULT_CONFIG,
    transactionModel = 'mvcc',
    durabilityMode = process.env.MINIOB_DURABILITY_MODE || 'disk',
    keepOnFailure = process.env.OBSERVER_HARNESS_KEEP === '1',
    env = {},
  } = {}) {
    this.observerPath = observerPath
    this.configPath = configPath
    this.transactionModel = transactionModel
    this.durabilityMode = durabilityMode
    this.keepOnFailure = keepOnFailure
    this.extraEnv = env
    this.port = null
    this.dataDir = null
    this.ownedDataDir = false
    this.child = null
    this.exitPromise = null
    this.logs = []
    this.generations = 0
  }

  async initialize() {
    if (this.dataDir) return
    if (process.env.OBSERVER_HARNESS_DATA_DIR) {
      this.dataDir = path.resolve(process.env.OBSERVER_HARNESS_DATA_DIR)
      await fs.mkdir(this.dataDir, { recursive: true })
    } else {
      this.dataDir = await fs.mkdtemp(path.join(os.tmpdir(), 'miniob-concurrency-recovery-'))
      this.ownedDataDir = true
    }
  }

  appendLog(stream, chunk) {
    for (const line of chunk.toString().split(/\r?\n/)) {
      if (line) this.logs.push(`[${stream}] ${line}`)
    }
    if (this.logs.length > 4000) this.logs.splice(0, this.logs.length - 4000)
  }

  async start({ extraArgs = [] } = {}) {
    await this.initialize()
    if (this.child && this.child.exitCode == null) throw new Error('Observer is already running')
    this.port = await freePort()
    this.generations++
    const args = [
      '-f', this.configPath,
      '-P', 'mysql',
      '-p', String(this.port),
      '-t', this.transactionModel,
      ...(this.durabilityMode === 'disk' ? ['-d'] : []),
      ...extraArgs,
    ]
    this.logs.push(`[start] generation=${this.generations} port=${this.port} model=${this.transactionModel} durability=${this.durabilityMode}`)
    const child = spawn(this.observerPath, args, {
      cwd: this.dataDir,
      env: {
        ...process.env,
        LD_LIBRARY_PATH: `${DEFAULT_LIBRARY_DIR}:${process.env.LD_LIBRARY_PATH || ''}`,
        ...this.extraEnv,
      },
      stdio: ['ignore', 'pipe', 'pipe'],
    })
    this.child = child
    child.stdout.on('data', chunk => this.appendLog('stdout', chunk))
    child.stderr.on('data', chunk => this.appendLog('stderr', chunk))
    this.exitPromise = new Promise(resolve => {
      child.once('exit', (code, signal) => {
        this.appendLog('exit', `code=${code} signal=${signal}`)
        resolve({ code, signal })
      })
    })
    await waitFor(async () => {
      if (child.exitCode != null) {
        throw new Error(`observer exited early with code ${child.exitCode}`)
      }
      const connection = await mysql.createConnection({
        host: '127.0.0.1', port: this.port, user: 'miniob', password: '',
        connectTimeout: 1500,
      })
      try {
        await connection.query('SELECT 1;')
        return true
      } finally {
        connection.destroy()
      }
    }, { description: `observer port ${this.port}` }).catch(error => {
      throw new Error(`${error.message}\n${this.logs.slice(-80).join('\n')}`)
    })
    return this
  }

  async stop({ signal = 'SIGTERM', timeoutMs = 5000 } = {}) {
    const child = this.child
    if (!child || child.exitCode != null) {
      this.child = null
      return null
    }
    child.kill(signal)
    const timedOut = await Promise.race([
      this.exitPromise.then(result => ({ result })),
      sleep(timeoutMs).then(() => null),
    ])
    if (!timedOut) {
      child.kill('SIGKILL')
      await this.exitPromise
    }
    this.child = null
    return timedOut?.result || { code: null, signal: 'SIGKILL' }
  }

  async restart() {
    await this.stop({ signal: 'SIGTERM' })
    return this.start()
  }

  async crash() {
    return this.stop({ signal: 'SIGKILL' })
  }

  async connect() {
    const connection = await mysql.createConnection({
      host: '127.0.0.1',
      port: this.port,
      user: 'miniob',
      password: '',
      charset: 'UTF8_GENERAL_CI',
      connectTimeout: 3000,
      rowsAsArray: true,
    })
    return new ObserverSession(connection, this)
  }

  tailLogs(lines = 60) {
    return this.logs.slice(-lines).join('\n')
  }

  async readObserverLog() {
    if (!this.dataDir) return ''
    const names = await fs.readdir(this.dataDir)
    const files = names.filter(name => /^observer\.log(?:\.\d+)?$/.test(name)).sort()
    const contents = []
    for (const file of files) {
      contents.push(await fs.readFile(path.join(this.dataDir, file), 'utf8'))
    }
    return contents.join('\n')
  }

  async cleanup({ failed = false } = {}) {
    await this.stop({ signal: 'SIGKILL', timeoutMs: 1500 })
    if (!this.dataDir || !this.ownedDataDir) return
    if (failed && this.keepOnFailure) {
      process.stderr.write(`\nObserver harness kept failed data directory: ${this.dataDir}\n`)
      process.stderr.write(`${this.tailLogs(100)}\n`)
      return
    }
    const target = path.resolve(this.dataDir)
    const tempRoot = path.resolve(os.tmpdir())
    const relative = path.relative(tempRoot, target)
    if (!relative || relative.startsWith('..') || path.isAbsolute(relative) ||
        !path.basename(target).startsWith('miniob-concurrency-recovery-')) {
      throw new Error(`Refusing to remove unexpected harness directory: ${target}`)
    }
    await fs.rm(target, { recursive: true, force: true })
    this.dataDir = null
  }
}

export async function createHarness(options = {}) {
  const harness = new ObserverHarness(options)
  await harness.start()
  return harness
}

export async function createFixture(harness, table = 'snapshot_items') {
  const session = await harness.connect()
  await session.query(`CREATE TABLE ${table} (id INT, value CHAR(32), PRIMARY KEY (id));`)
  return session
}

export async function insertRows(session, table, rows) {
  for (const [id, value] of rows) {
    await session.query(`INSERT INTO ${table} VALUES (${Number(id)}, '${String(value).replaceAll("'", "''")}');`)
  }
}

export async function selectIds(session, table) {
  const rows = await session.query(`SELECT id, value FROM ${table} ORDER BY id;`)
  return rows.map(row => String(row[0]))
}

export function isConflict(error) {
  return /LOCKED_CONCURRENCY_CONFLICT|CONCURRENCY_CONFLICT|concurrency conflict/i.test(messageText(error))
}

export { messageText, waitFor }
