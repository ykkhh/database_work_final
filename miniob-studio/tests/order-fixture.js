import { DatabaseSync } from 'node:sqlite'
import { readFileSync } from 'node:fs'
import { splitSqlScript } from '../server/sql-script.js'
import { auditOrderJoin } from '../server/join-audit.js'

const source = readFileSync(new URL('../examples/shop-miniob.sql',import.meta.url),'utf8')
export function orderFixture() {
  const db = new DatabaseSync(':memory:')

  for (const {sql} of splitSqlScript(source)) {
    if (/^(CREATE|INSERT)/i.test(sql)) db.exec(sql.replace(/\bINT\b/g,'INTEGER'))
  }
  const schema = db.prepare("SELECT name FROM sqlite_master WHERE type='table'").all().map(({name})=>({
    table:name, columns:db.prepare('PRAGMA table_info('+name+')').all().map(c=>({name:c.name,type:c.type}))}))
  const batch = async queries => queries.map(sql=>{
    const stmt=db.prepare(sql)
    stmt.setReturnArrays(true)
    return {columns:stmt.columns().map(c=>c.name), rows:stmt.all()}
  })
  return {db,schema,batch,audit:sql=>auditOrderJoin(sql,schema,batch)}
}
