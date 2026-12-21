export function splitSqlScript(source) {
  const statements = []
  const tokens = /'[^']*'|"[^"]*"|`[^`]*`|--(?=\s|$)[^\r\n]*|#[^\r\n]*|\/\*[\s\S]*?\*\/|[;'"\x60]|\/\*/g
  let line = 1, lineOffset = 0
  let offset = 0
  let statementOffset = 0
  let buffer = ''

  function pushStatement(terminated) {
    const sql = buffer.trim()
    if (sql) {
      const start = statementOffset + buffer.search(/\S/)
      line += source.slice(lineOffset, start).split('\n').length - 1
      lineOffset = start
      const previousNewline = start === 0 ? -1 : source.lastIndexOf('\n', start - 1)
      const column = Array.from(source.slice(previousNewline + 1, start)).length + 1
      statements.push({ sql: sql + (terminated ? ';' : ''), line, column })
    }
    buffer = ''
  }

  for (const match of source.matchAll(tokens)) {
    const token = match[0]
    buffer += source.slice(offset, match.index)
    offset = match.index + token.length
    if (token === ';') {
      pushStatement(true)
      statementOffset = offset
    } else if (["'", '"', '`', '/*'].includes(token)) {
      const line = source.slice(0, match.index).split('\n').length
      throw Object.assign(new Error(`第 ${line} 行有未闭合的引号或注释。`), { status: 400 })
    } else if (/^(--|#|\/\*)/.test(token)) {
      buffer += token.replace(/[^\r\n]/g, ' ')
    } else {
      buffer += token
    }
  }
  buffer += source.slice(offset)
  pushStatement(false)

  if (!statements.length) {
    throw Object.assign(new Error('请输入有效的 SQL。'), { status: 400 })
  }
  if (statements.length > 2500 || (statements.length > 200 &&
      statements.filter(({sql}) => !/^INSERT\s+INTO\b/i.test(sql)).length > 200)) {
    throw Object.assign(new Error('每次最多运行 2500 条 SQL，其中非 INSERT 语句最多 200 条。'), { status: 400 })
  }
  return statements
}

export function validateStatement(sql) {
  // MiniOB's INSERT grammar accepts one VALUES tuple. Some builds ignore trailing tuples.
  const outsideLiterals = sql.replace(/'[^']*'|"[^"]*"/g, 'value')
  if (/^INSERT\s+INTO\s+[A-Za-z_][A-Za-z0-9_]*\s*(?:\([^)]*\)\s*)?VALUES\s*\([^)]*\)\s*,/i.test(outsideLiterals)) {
    throw Object.assign(new Error('MiniOB 每条 INSERT 仅支持一组 VALUES，请拆成多条 INSERT。'), { status: 422 })
  }
}
