import { readFile, mkdir, writeFile } from 'node:fs/promises'
import { fileURLToPath } from 'node:url'

const guide = JSON.parse(await readFile(new URL('../shared/predicate-guide-data.json', import.meta.url), 'utf8'))
const target = new URL('../examples/semantic-predicate-guide/', import.meta.url)
await mkdir(target, {recursive:true})
const header = lines => lines.flatMap(line => String(line).split('\n')).map(line=>'-- '+line).join('\n')+'\n\n'
await writeFile(new URL('00-prepare.sql',target),header([
  '在新建的空数据库中执行一次：建立 12 笔合成教学订单、金额索引与统计。',
  '不删除或覆盖已有表；若同名表已经存在，请切换到另一个空数据库。',
  '来自 shared/predicate-guide-data.json。不会调用模型。',
])+guide.setupSql.trim()+'\n')
const rows=[]
for (const [index,example] of guide.examples.entries()) {
  const file=String(index+1).padStart(2,'0')+'-'+example.id+'.sql'
  if (!/^[a-z0-9-]+\.sql$/.test(file)) throw Error('Invalid example filename')
  const expected=example.expected.errorCode ? `本例预期拒绝：${example.expected.errorCode}。它用于演示边界。` : '预期结果和适用条件详见教程网页。'
  await writeFile(new URL(file,target),header([example.title,example.purpose,
    ...example.prerequisites,example.modelUse.costNote,expected,
    '同一文件的语句请作为一个脚本运行，以保留会话设置和 SHOW SEMANTIC STATS 对应关系。',
  ])+example.sql.trim()+'\n')
  rows.push(`| ${index+1} | [${example.title}](${file}) | ${example.modelUse.mode} | ${example.expected.errorCode || '正常查询/说明'} |`)
}
await writeFile(new URL('README.md',target),`# SEMANTIC_MATCH 可运行示例

先在空数据库运行 [准备脚本](00-prepare.sql)，再选择一个示例，把整个文件粘贴到 SQL 编辑器运行。普通 MySQL 不提供这个函数，需要本项目 MiniOB 内核；涉及模型推理的例子还需要本机模型桥及服务端配置。

这是 12 笔合成教学订单。例子的模式「none」表示不进行模型推理，「conditional」表示是否调用取决于缓存与条件，「paid」表示该脚本会尝试调用已配置模型。真实云模型可能产生费用。完整 SQL、运行前置条件和支持边界都写在各文件开头。

| 序号 | 示例 | 模型模式 | 预期 |
| --- | --- | --- | --- |
${rows.join('\n')}

命名定义创建是一次性操作，同名版本不能覆盖。需要重复执行创建例子时，请选新的空数据库。标为错误的例子预期失败，不能与其他例子合并成一个长脚本；工作台遇到错误会停止后续语句。

生成命令：在 miniob-studio 运行 node tools/export-predicate-examples.mjs。内容来源是 shared/predicate-guide-data.json。
`)
console.log(`Exported ${guide.examples.length} complete example scripts and setup to ${fileURLToPath(target)}`)
