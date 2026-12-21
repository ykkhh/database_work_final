import { performance } from 'node:perf_hooks'
import { DataChatLruCache } from '../server/datachat-cache.js'

const origin = process.env.STUDIO_URL || 'http://127.0.0.1:5173'
const database = process.env.BENCH_DATABASE || 'sys'
const sql = process.env.BENCH_SQL || 'SELECT 1;'
const rounds = Math.max(2, Number(process.env.BENCH_ROUNDS || 20))

async function execute() {
  const response = await fetch(origin + '/api/query', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ sql, database }),
  })
  const result = await response.json()
  if (!response.ok || result.error) throw new Error(result.error || `HTTP ${response.status}`)
  return result
}

async function measure(run) {
  const times = []
  for (let index = 0; index < rounds; index++) {
    const started = performance.now()
    await run()
    times.push(performance.now() - started)
  }
  times.sort((left, right) => left - right)
  return {
    averageMs: times.reduce((sum, value) => sum + value, 0) / times.length,
    medianMs: times[Math.floor(times.length / 2)],
    minMs: times[0],
    maxMs: times.at(-1),
  }
}

await execute() // warm up the MiniOB connection and operating-system caches
const baseline = await measure(execute)
const cache = new DataChatLruCache({ maxEntries: 200, maxBytes: 16 * 1024 * 1024, ttlMs: 60000 })
const cached = await measure(async () => {
  const result = await cache.run(database, sql, execute)
  if (result.error) throw new Error(result.error)
})
const stats = cache.snapshot()

console.log(`SQL: ${sql}`)
console.log(`Database: ${database}, rounds: ${rounds}`)
console.log('模式                  MiniOB执行次数  LRU命中  平均ms   中位ms   最小ms   最大ms')
console.log(`不使用 DataChat 缓存  ${rounds.toString().padStart(14)}  ${'0'.padStart(7)}  ${baseline.averageMs.toFixed(2).padStart(7)}  ${baseline.medianMs.toFixed(2).padStart(7)}  ${baseline.minMs.toFixed(2).padStart(7)}  ${baseline.maxMs.toFixed(2).padStart(7)}`)
console.log(`使用 DataChat LRU     ${stats.counters.loads.toString().padStart(14)}  ${stats.counters.hits.toString().padStart(7)}  ${cached.averageMs.toFixed(2).padStart(7)}  ${cached.medianMs.toFixed(2).padStart(7)}  ${cached.minMs.toFixed(2).padStart(7)}  ${cached.maxMs.toFixed(2).padStart(7)}`)
console.log(JSON.stringify(stats, null, 2))
