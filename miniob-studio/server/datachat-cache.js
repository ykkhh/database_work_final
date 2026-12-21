const MIB = 1024 * 1024
const NON_MUTATING = new Set(['SELECT', 'SHOW', 'DESC', 'DESCRIBE', 'EXPLAIN', 'USE', 'SET', 'BEGIN', 'COMMIT', 'ROLLBACK'])

function positiveInteger(value, fallback, { allowZero = false } = {}) {
  if (value === undefined || value === '') return fallback
  const number = Number(value)
  if (!Number.isSafeInteger(number) || number < (allowZero ? 0 : 1)) return fallback
  return number
}

function clone(value) {
  return value == null ? value : structuredClone(value)
}

export function normalizeDataChatSql(sql) {
  if (typeof sql !== 'string' || sql.includes('\0')) return null
  const normalized = sql.trim().replace(/;+\s*$/, '').trim()
  if (!/^SELECT\b/i.test(normalized) || normalized.includes(';') || /\bSEMANTIC_MATCH\s*\(/i.test(normalized)) return null
  return normalized
}

export function invalidationTargets(sql, database) {
  if (typeof sql !== 'string') return [database]
  const command = sql.trim().match(/^([A-Za-z]+)/)?.[1]?.toUpperCase()
  if (!command || NON_MUTATING.has(command)) return []
  const named = /^(?:CREATE|DROP)\s+DATABASE\s+`?([A-Za-z_][A-Za-z0-9_]*)`?\s*;?$/i.exec(sql.trim())
  return [...new Set([database, named?.[1]].filter(Boolean))]
}

export class DataChatLruCache {
  constructor({
    enabled = true,
    maxEntries = 200,
    maxBytes = 16 * MIB,
    ttlMs = 15000,
    now = Date.now,
  } = {}) {
    this.enabled = Boolean(enabled)
    this.maxEntries = positiveInteger(maxEntries, 200)
    this.maxBytes = positiveInteger(maxBytes, 16 * MIB)
    this.ttlMs = positiveInteger(ttlMs, 15000, { allowZero: true })
    this.now = now
    this.entries = new Map()
    this.inflight = new Map()
    this.generations = new Map()
    this.globalGeneration = 0
    this.bytes = 0
    this.counters = {
      hits: 0, misses: 0, coalesced: 0, loads: 0, stores: 0,
      evictions: 0, expired: 0, invalidations: 0, oversize: 0, errors: 0, clears: 0,
    }
  }

  key(database, sql) {
    const normalized = normalizeDataChatSql(sql)
    return normalized == null ? null : `v1\0${database}\0${normalized}`
  }

  generation(database) {
    return `${this.globalGeneration}:${this.generations.get(database) ?? 0}`
  }

  remove(key) {
    const entry = this.entries.get(key)
    if (!entry) return false
    this.bytes -= entry.bytes
    return this.entries.delete(key)
  }

  lookup(key) {
    const entry = this.entries.get(key)
    if (!entry) return null
    const now = this.now()
    if (entry.expiresAt <= now) {
      this.remove(key)
      this.counters.expired++
      return null
    }
    // Map preserves insertion order. Reinserting makes this entry newest.
    this.entries.delete(key)
    this.entries.set(key, entry)
    return { value: clone(entry.value), ageMs: Math.max(0, now - entry.storedAt) }
  }

  store(key, database, value) {
    if (!value || value.error || !Array.isArray(value.columns) || !Array.isArray(value.rows)) return false
    const copy = clone(value)
    const bytes = Buffer.byteLength(JSON.stringify(copy))
    if (bytes > this.maxBytes) {
      this.counters.oversize++
      return false
    }
    this.remove(key)
    const storedAt = this.now()
    this.entries.set(key, {
      database, value: copy, bytes, storedAt,
      expiresAt: storedAt + this.ttlMs,
    })
    this.bytes += bytes
    this.counters.stores++
    this.evict()
    return true
  }

  evict() {
    while (this.entries.size > this.maxEntries || this.bytes > this.maxBytes) {
      const oldest = this.entries.keys().next().value
      if (oldest === undefined) break
      this.remove(oldest)
      this.counters.evictions++
    }
  }

  decorate(value, cache) {
    if (!value || typeof value !== 'object') return value
    return { ...clone(value), cache }
  }

  async run(database, sql, load) {
    const key = this.key(database, sql)
    if (!this.enabled || !key || this.ttlMs === 0) {
      const value = await load()
      return this.decorate(value, { enabled: this.enabled, eligible: Boolean(key), hit: false, coalesced: false, ageMs: 0 })
    }

    const cached = this.lookup(key)
    if (cached) {
      this.counters.hits++
      return this.decorate(cached.value, { enabled: true, eligible: true, hit: true, coalesced: false, ageMs: cached.ageMs })
    }

    this.counters.misses++
    const running = this.inflight.get(key)
    if (running) {
      this.counters.coalesced++
      const value = await running.promise
      return this.decorate(value, { enabled: true, eligible: true, hit: false, coalesced: true, ageMs: 0 })
    }

    const generation = this.generation(database)
    this.counters.loads++
    const record = { database }
    record.promise = (async () => {
      try {
        const value = await load()
        if (this.generation(database) === generation) this.store(key, database, value)
        return value
      } catch (error) {
        this.counters.errors++
        throw error
      } finally {
        if (this.inflight.get(key) === record) this.inflight.delete(key)
      }
    })()
    this.inflight.set(key, record)
    const value = await record.promise
    return this.decorate(value, { enabled: true, eligible: true, hit: false, coalesced: false, ageMs: 0 })
  }

  invalidateDatabase(database) {
    this.generations.set(database, (this.generations.get(database) ?? 0) + 1)
    let removed = 0
    for (const [key, entry] of this.entries) {
      if (entry.database !== database) continue
      this.remove(key)
      removed++
    }
    for (const [key, record] of this.inflight) {
      if (record.database !== database) continue
      this.inflight.delete(key)
      removed++
    }
    this.counters.invalidations += removed
    return removed
  }

  clear() {
    const removed = this.entries.size + this.inflight.size
    this.entries.clear()
    this.inflight.clear()
    this.bytes = 0
    this.globalGeneration++
    this.counters.clears++
    this.counters.invalidations += removed
    return removed
  }

  snapshot() {
    const requests = this.counters.hits + this.counters.misses
    return {
      enabled: this.enabled,
      config: { maxEntries: this.maxEntries, maxBytes: this.maxBytes, ttlMs: this.ttlMs },
      entries: this.entries.size,
      inflight: this.inflight.size,
      bytes: this.bytes,
      counters: { ...this.counters },
      hitRate: requests ? this.counters.hits / requests : 0,
    }
  }
}

export const datachatCache = new DataChatLruCache({
  enabled: process.env.DATACHAT_CACHE_ENABLED !== '0',
  maxEntries: positiveInteger(process.env.DATACHAT_CACHE_MAX_ENTRIES, 200),
  maxBytes: positiveInteger(process.env.DATACHAT_CACHE_MAX_BYTES, 16 * MIB),
  ttlMs: positiveInteger(process.env.DATACHAT_CACHE_TTL_MS, 15000, { allowZero: true }),
})

export const DATACHAT_CACHE_DEFAULTS = Object.freeze({
  enabled: true,
  maxEntries: 200,
  maxBytes: 16 * MIB,
  ttlMs: 15000,
})
