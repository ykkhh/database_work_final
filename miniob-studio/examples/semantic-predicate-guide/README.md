# SEMANTIC_MATCH 可运行示例

先在空数据库运行 [准备脚本](00-prepare.sql)，再选择一个示例，把整个文件粘贴到 SQL 编辑器运行。普通 MySQL 不提供这个函数，需要本项目 MiniOB 内核；涉及模型推理的例子还需要本机模型桥及服务端配置。

这是 12 笔合成教学订单。例子的模式「none」表示不进行模型推理，「conditional」表示是否调用取决于缓存与条件，「paid」表示该脚本会尝试调用已配置模型。真实云模型可能产生费用。完整 SQL、运行前置条件和支持边界都写在各文件开头。

| 序号 | 示例 | 模型模式 | 预期 |
| --- | --- | --- | --- |
| 1 | [01 内联语义：高金额配送延误投诉](01-inline-match.sql) | conditional | 正常查询/说明 |
| 2 | [02 命名口径：草稿、发布、版本](02-named-definition.sql) | conditional | 正常查询/说明 |
| 3 | [03 EXPLAIN：只看计划不调用模型](03-explain-only.sql) | none | 正常查询/说明 |
| 4 | [04 同连接统计：实际发生了什么](04-same-session-stats.sql) | conditional | 正常查询/说明 |
| 5 | [05 普通条件先：批量冷执行](05-sql-first-batch.sql) | paid | 正常查询/说明 |
| 6 | [06 真正基线：全表语义先、逐行](06-semantic-first-scalar.sql) | paid | 正常查询/说明 |
| 7 | [07 AND 反写：文字顺序不是计划顺序](07-reversed-and.sql) | paid | 正常查询/说明 |
| 8 | [08 缓存：刷新后零预算重跑](08-warm-zero-budget.sql) | paid | 正常查询/说明 |
| 9 | [09 预算拒绝：冷查询零输出额度](09-budget-stop.sql) | none | SEMANTIC_BUDGET_EXCEEDED |
| 10 | [10 LIMIT 0：跳过语义输入](10-limit-zero.sql) | none | 正常查询/说明 |
| 11 | [11 语义筛选之后由SQL聚合](11-aggregate.sql) | conditional | 正常查询/说明 |
| 12 | [12 反例：OR中的语义谓词](12-error-or.sql) | none | UNSUPPORTED |
| 13 | [13 反例：带错误风险的算术强制交换](13-error-unsafe-order.sql) | none | UNSUPPORTED |
| 14 | [14 反例：版本必须显式](14-error-version-required.sql) | none | SEMANTIC_VERSION_REQUIRED |
| 15 | [15 反例：草稿不可用于查询](15-error-draft.sql) | none | SEMANTIC_DEFINITION_UNPUBLISHED |

命名定义创建是一次性操作，同名版本不能覆盖。需要重复执行创建例子时，请选新的空数据库。标为错误的例子预期失败，不能与其他例子合并成一个长脚本；工作台遇到错误会停止后续语句。

生成命令：在 miniob-studio 运行 node tools/export-predicate-examples.mjs。内容来源是 shared/predicate-guide-data.json。
