import test from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { resolve, sep } from 'node:path'
import { fileURLToPath } from 'node:url'
import { splitSqlScript } from '../server/sql-script.js'

const root = fileURLToPath(new URL('../../', import.meta.url))
const data = JSON.parse(readFileSync(new URL('../shared/predicate-guide-data.json', import.meta.url),'utf8'))

test('tutorial source excerpts and source navigation point to the current implementation', () => {
  const ids = new Set()
  const paths = new Set(data.files.map(file=>file.path))
  for (const path of [
    'miniob/src/observer/sql/parser/lex_sql.l', 'miniob/src/observer/sql/parser/yacc_sql.y',
    'miniob/src/observer/sql/expr/semantic_match_expr.h', 'miniob/src/observer/sql/stmt/select_stmt.cpp',
    'miniob/src/observer/sql/optimizer/logical_plan_generator.cpp', 'miniob/src/observer/sql/optimizer/physical_plan_generator.cpp',
    'miniob/src/observer/sql/optimizer/cascade/semantic_rule.cpp', 'miniob/src/observer/sql/optimizer/semantic_decision.h',
    'miniob/src/observer/sql/optimizer/semantic_feedback.cpp', 'miniob/src/observer/sql/operator/semantic_filter_physical_operator.cpp',
    'miniob/src/observer/sql/semantic/semantic_client.cpp', 'miniob/src/observer/catalog/semantic_catalog.cpp',
    'miniob/src/observer/sql/executor/command_executor.cpp', 'miniob/src/observer/session/session.h',
    'miniob/src/observer/net/mysql_communicator.cpp', 'miniob/src/observer/net/plain_communicator.cpp',
    'miniob-studio/server/api.js', 'miniob-studio/server/semantic-provider.js',
    'miniob-studio/src/App.vue', 'miniob-studio/src/SqlEditor.vue', 'miniob-studio/server/sql-script.js',
  ]) assert.ok(paths.has(path),'Missing execution-chain file: '+path)
  for (const file of data.files) {
    assert.ok(!ids.has(file.id), 'Duplicate file id: '+file.id)
    ids.add(file.id)
    const path = resolve(root,file.path)
    assert.ok(path.startsWith(root.endsWith(sep)?root:root+sep),file.path)
    const source = readFileSync(path,'utf8').replaceAll('\r\n','\n')
    const lines = source.split('\n')
    const snippet = file.excerpt.code.replaceAll('\r\n','\n').replace(/\n$/,'')
    assert.ok(Number.isInteger(file.excerpt.startLine) && file.excerpt.startLine>0,file.path)
    assert.equal(lines.slice(file.excerpt.startLine-1,file.excerpt.startLine-1+snippet.split('\n').length).join('\n'),snippet,file.path)
    assert.match(file.sourceUrl,/^https:\/\/github\.com\/ykkhh\/database_work\/blob\//)
    for (const fn of file.functions) assert.ok(fn.line>0 && fn.line<=lines.length,file.path+':'+fn.name)
    assert.ok(file.input && file.output && file.role && file.whyChanged,file.path)
  }
  assert.ok(data.flow.length >= 10, 'The complete execution walkthrough must not be empty or truncated')
  const flowIds = new Set(data.flow.map(step => step.id))
  assert.equal(flowIds.size, data.flow.length, 'Flow identifiers must be unique')
  for (const step of data.flow) {
    assert.ok(step.input && step.output && step.explanation,step.id)
    assert.ok(step.fileIds.length>0,step.id)
    for(const id of step.fileIds) assert.ok(ids.has(id),'Missing source file: '+id)
  }
  for (const example of data.examples) {
    assert.ok(example.flowIds?.length > 0, 'Missing scenario-specific flow: '+example.id)
    for (const id of example.flowIds) assert.ok(flowIds.has(id), 'Unknown flow: '+id)
  }
})

test('tutorial scripts use the same splitter as the actual SQL editor and disclose model use', () => {
  assert.ok(data.examples.length>=6)
  assert.ok(splitSqlScript(data.setupSql).length>12)
  const ids = new Set()
  for (const example of data.examples) {
    assert.ok(!ids.has(example.id),example.id)
    ids.add(example.id)
    const statements=splitSqlScript(example.sql)
    assert.ok(statements.length>0,example.id)
    assert.ok(example.prerequisites.length>0 && example.modelUse.costNote,example.id)
    assert.ok(['none','conditional','paid'].includes(example.modelUse.mode),example.id)
    for (const statement of statements) assert.ok(!/^DROP\s/i.test(statement.sql),'Tutorial must not remove user tables')
  }
})
