import { readFile } from 'node:fs/promises'
import { splitSqlScript } from './sql-script.js'
import { shopSource } from '../shared/semantic-query.js'

const imports = new Map()

// Only replay DDL and single-row INSERTs from the bundled file. Its final
// verification queries are for users importing the script in the SQL editor.
function shopTables(script) {
  const tables = new Map()
  for (const { sql } of splitSqlScript(script)) {
    const create = /^CREATE TABLE (\w+)\s*\(([\s\S]+)\);$/i.exec(sql)
    if (create) {
      const columns = [...create[2].matchAll(/^\s*(\w+)\s+(?:INT|CHAR|TEXT|DATE)\b/gim)].map(match => match[1])
      tables.set(create[1], { name: create[1], create: sql, columns, indexes: [], rows: new Map() })
      continue
    }
    const index = /^CREATE (?:UNIQUE )?INDEX \w+ ON (\w+)/i.exec(sql)
    if (index) {
      tables.get(index[1]).indexes.push(sql)
      continue
    }
    if (/^(SHOW|SELECT|BEGIN|COMMIT)\b/i.test(sql)) continue
    const insert = /^INSERT INTO (\w+) \(([^)]+)\) VALUES \((.*)\);$/i.exec(sql)
    if (!insert) throw new Error('电商样例包含无法识别的语句。')
    const table = tables.get(insert[1])
    const names = insert[2].split(/,\s*/)
    const values = insert[3].match(/'[^']*'|NULL|-?\d+/g)
    if (names.length !== values.length || values.join(', ') !== insert[3]) throw new Error('电商样例列值不匹配。')
    const row = table.columns.map(name => {
      const value = values[names.indexOf(name)] ?? 'NULL'
      return value === 'NULL' ? null : value.replace(/^'|'$/g, '')
    })
    if (!row[0] || table.rows.has(row[0])) throw new Error('电商样例主键缺失或重复。')
    table.rows.set(row[0], { sql, row })
  }
  return tables
}

function conflict(table) {
  return Object.assign(new Error('同名表 ' + table + ' 与电商样例不一致，已保留原表。请切换到空数据库载入。'), { status: 409 })
}

async function seedShop(runBatch) {
  const script = await readFile(new URL('../examples/shop-miniob.sql', import.meta.url), 'utf8')
  const tables = shopTables(script)
  const totalRows = tables.get(shopSource.table).rows.size
  async function execute(statements) {
    const results = await runBatch(statements)
    const failure = results.find(item => item.error)
    if (failure || results.length !== statements.length) {
      throw Object.assign(new Error(failure?.error || '样例载入中断，请重新载入。'), { status: 422 })
    }
    return results[0]
  }
  const catalog = await execute(['SHOW TABLES;'])
  if (catalog.truncated) throw Object.assign(new Error('无法读取完整的数据库目录。'), { status: 422 })
  let foreignKeys = true
  const existing = new Set(catalog.rows.map(([name]) => name))
  // Check all existing tables before creating anything. Never replace a row.
  for (const table of tables.values()) {
    if (!existing.has(table.name)) continue
    const schema = await execute(['DESC ' + table.name + ' FULL;'])
    if (schema.truncated || schema.rows.length !== table.columns.length ||
        schema.rows.some((row, i) => row[0] !== table.columns[i] || row[6] !== 'TABLE') ||
        !schema.rows[0][4]?.includes('PK')) throw conflict(table.name)
    if (table.create.includes('FOREIGN KEY') && !schema.rows.some(row => row[5])) foreignKeys = false
    const data = await execute(['SELECT * FROM ' + table.name + ';'])
    if (data.truncated) throw conflict(table.name)
    for (const row of data.rows) {
      const expected = table.rows.get(String(row[0]))
      if (!expected || row.some((v, i) => (v == null ? null : String(v)) !== expected.row[i])) throw conflict(table.name)
      table.rows.delete(String(row[0]))
    }
  }
  const inserts = []
  for (const table of tables.values()) {
    if (!existing.has(table.name)) {
      const [created] = await runBatch([table.create])
      if (created.error?.startsWith('UNSUPPORTED') && table.create.includes('FOREIGN KEY')) {
        // Older observers may reject foreign keys at CREATE TABLE. Retain the PK and indexes.
        await execute([table.create.replace(/,\s*FOREIGN KEY \(\w+\) REFERENCES \w+ \(\w+\)/g, '')])
        foreignKeys = false
      } else if (created.error) {
        throw Object.assign(new Error(created.error), { status: 422 })
      }
    }
    for (const sql of table.indexes) {
      const [result] = await runBatch([sql])
      if (result.error && !/^SCHEMA_INDEX_(NAME_REPEAT|EXIST)/.test(result.error)) {
        throw Object.assign(new Error(result.error), { status: 422 })
      }
    }
    for (const row of table.rows.values()) inserts.push(row.sql)
  }
  if (inserts.length) await execute(['BEGIN;', ...inserts, 'COMMIT;'])
  return { source: shopSource, table: shopSource.table, totalRows, foreignKeys,
    inserted: tables.get(shopSource.table).rows.size, insertedRows: inserts.length }
}

export function loadShopSample(database, runBatch) {
  if (!imports.has(database)) {
    imports.set(database, seedShop(runBatch).finally(() => imports.delete(database)))
  }
  return imports.get(database)
}
