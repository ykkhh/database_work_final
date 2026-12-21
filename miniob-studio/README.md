# SenseDB 工作台

基于 Vue 3 和 Vite 的 MiniOB 图形化工作台。项目独立放在 `miniob-studio/`，通过 Node.js 网关连接 MiniOB 实例。

- 支持新建数据库和在对象浏览器中切换数据库。新建查询使用当前浏览的数据库，已有查询可以用编辑器工具栏中的下拉框或 `USE` 切换。
- 对象浏览器支持查看前 100 行数据和表结构。右键“清空表”保留表结构和索引。“清空数据库”删除当前库中的表、视图及其数据，保留库本身与已有的语义口径目录。`sys` 禁止整库清空和删除。存在未结束事务或其他连接占用目标库时，内核拒绝清库。
- 建表表单支持字段类型、长度、可空性、主键和单列外键。右键“设计表”可重命名字段、添加或删除外键。索引列和被其他表引用的列不能直接重命名。新增或修改记录请在 SQL 编辑器执行 `INSERT` 或 `UPDATE`。
- “表关联图”从当前数据库的实际约束绘制字段连线。表结构通过 `DESC 表名 FULL` 显示可空性、PK、FK 及被引用字段。heap/row 表在 MVCC 和 vacuous 模式下均支持本库外键，引用目标为单列主键，删除或修改被引用的父键受 RESTRICT 约束。
- 查询标签支持语法高亮、执行选区或整个 SQL 脚本、`Ctrl / ⌘ + Enter`、CSV 导出和本次页面会话的查询历史。
- DataChat 支持自然语言查询、结果分析、连续追问、表格、JSON、CSV 导出和交互图表。生成的 SQL 可在编辑器中打开。

DataChat 接收模型提出的工具调用，由服务端校验参数，Vue 按结果显示现有组件。文字用 Markdown 渲染，图表由 ECharts 绘制。项目没有接入 A2UI 协议。语义谓词走单独的模型请求，按临时编号返回评价是否符合口径，不生成前端代码。

## 运行

需要 Node.js 18+ 和已构建的 `observer`。建议使用 MySQL 模式的 Unix socket，以便 Web 网关连接同一台机器上的 MiniOB。在 **实际数据库的工作目录**启动服务，MiniOB 会从该目录读写数据。已运行的 MySQL 模式实例可以直接复用。

```sh
# 以下路径请替换为当前仓库、配置和 socket 的实际路径
/path/to/miniob/build/bin/observer -P mysql -s /tmp/miniob-studio.sock -f /path/to/miniob/etc/observer.ini
```

另开终端，进入与 `miniob/` 并列的 `miniob-studio/` 目录运行：

```sh
npm ci
MINIOB_SOCKET=/tmp/miniob-studio.sock npm run dev
```

打开 [http://127.0.0.1:5173](http://127.0.0.1:5173)。使用 TCP 模式时，用 `MINIOB_HOST` 和 `MINIOB_PORT` 配置 MySQL 模式的实例地址，默认为 `127.0.0.1:6789`。设置 `MINIOB_SOCKET` 时，网关优先使用 socket。MiniOB 的默认文本协议和 CLI 模式无法用于此网关。

```sh
npm run build
MINIOB_SOCKET=/tmp/miniob-studio.sock npm start
```

`npm start` 在本机提供构建后的界面和 API，可通过 `WEB_PORT` 修改默认端口 5173。每次执行使用独立的 MiniOB 连接，网关会先选中查询标签所属的数据库。脚本按顺序执行，遇到第一条错误即停止。结果区按执行顺序展示各条语句的结果，每张查询结果表都可单独导出。此前已经提交的改动仍然生效。SQL 请求上限 512 KiB，每次最多运行 2500 条语句，其中非 INSERT 语句最多 200 条，每条最多保留 1000 行，一次执行最多保留约 4 MiB 的行数据。CSV 导出当前显示的结果。

### 在 Windows 上运行 WSL1

此仓库附带 Linux 依赖源码。启用 Windows 的“适用于 Linux 的 Windows 子系统”功能并完成系统提示的重启后，可从本目录的 PowerShell 使用以下命令。首次运行将 Ubuntu 根文件系统导入独立的 WSL1 发行版 `MiniOB-Course`。已注册的同名发行版必须为 WSL1。自定义镜像可通过 `-Rootfs` 指定。

```powershell
.\start-wsl1.ps1 -Action Test
.\start-wsl1.ps1 -Action Start
```

脚本优先使用已从源码构建的 observer，否则复制附带的 Linux x86_64 可执行文件，检查动态库后启动。可用 -ObserverPath 指定其他本仓库构建的 observer。执行 -Action Build 可从源码编译内核及原有 CTest 测试，再次执行 -Action Test 会运行这些测试。

启动后 observer 在 6789 端口提供 MySQL 协议。在本目录另开 PowerShell，执行 `npm ci`、`npm run build` 和 `npm start`，访问上面的工作台地址。数据库持久化在 WSL1 发行版的 `/root/miniob-course-data`。

在空数据库打开「语义分析」，点击「载入样例并预览」即可导入 [电商示例](examples/shop-miniob.sql) 中的 96 位用户、20 个分类、60 件商品、480 笔订单、798 条明细和 480 条订单服务记录。按 orders.id = order_service.id 关联，可分析 2024 年 1 月至 2026 年 12 月的渠道、活动、配送时效、评分及售后。订单表的 `review_text`、`customer_message`、`service_reply` 分别记录评价、留言和客服回复。新版 MVCC 实例也可以直接运行整份 SQL。

外键检查读取最新有效版本和本事务的写入。其他事务正在改动匹配的键时，可能返回 LOCKED_CONCURRENCY_CONFLICT，待对方结束后重试事务。普通 SELECT 仍按快照读取。带版本字段的表与旧版无版本字段的表不能互建外键。

## 履约投诉研判

### 谓词 SQL 示例

- [可复制的 SQL 脚本](examples/semantic-predicate-guide/README.md)：先在新练习库执行 `00-prepare.sql`，再按各例前置条件运行。

### 谓词三层与执行对照

当前版本包含语法绑定、独立批量执行算子和单表筛选区域的 Cascades 决策。打开「为什么这样执行」查看顺序、批宽、缓存策略、候选成本与反馈来源；估计与实际模型用量分开呈现。语义先执行可能读取金额条件排除的评价，运行确认会按计划显示最大读取范围。

「谓词口径目录」允许创建草稿、发布固定版本、选用 `@name:version`。已创建版本不可覆盖，修改口径需新版本；发布是状态控制，不是管理员审批系统。目录持久化在当前数据库，缓存和成本反馈驻留 observer 进程内。

「执行方式对照」运行逐行基线、优化器冷执行、条件反写刷新与缓存重跑四组，核对完整订单和金额。入口限 16 行静态样本，每轮硬限 16 个模型提交行、16 次调用。逐轮核对源表前后内容，检测变化就停止；默认事务不保证并发快照。输出额度按每轮分别计算，不包含模型输入 token 费用。

可在 SQL 中设置 `semantic_plan_order='auto'|'sql_first'|'semantic_first'`、`semantic_batch_size=0|1|4|16`、`semantic_cache='auto'|'on'|'off'|'refresh'`、`semantic_risk_weight=0..100`。`semantic_budget_rows` 与 `semantic_budget_calls` 接受 0 至 1000000，实际取会话值与环境限制较小者；设为 `'default'` 恢复继承。`refresh` 不读旧缓存但写入新判定，`off` 不读也不写。

真实四组证据可用 `SEMANTIC_LIVE=1` 运行 `node tests/predicate-proof.mjs` 生成；该命令会产生真实模型调用并保留 `predicate_demo_1211` 教学库。

### 内核与工作台验证

`start-wsl1.ps1 -Action Test` 包含主外键重启、语义谓词、31 项错误与缓存合约、20 套原 SQL、600 行存储差分，以及 plain/MySQL 两协议的电商导入和未对齐字段/字符索引回归。CMake 和源码入口默认启用 `CONCURRENCY`；内核对象和测试必须使用一致的编译参数。已有交叉工具链时可用 `miniob/tools/build_cross.py`，它校验构建参数签名；常规源码构建使用 `build-local.sh`。

需要记录真实模型的冷查询与缓存追问时，先启动一个新 observer 进程，再在本目录运行下列命令。此脚本会发出真实模型请求，保留教学库，并拒绝覆盖内容不同的同名教学表。

```powershell
$env:SEMANTIC_LIVE='1'
node tests/fulfillment-proof.mjs
```

预热后可设置 `SEMANTIC_DEMO_DATABASE=fulfillment_demo_1211` 运行 `node tests/observer-browser.mjs`。浏览器脚本需要本机 Edge 与 Playwright；`PLAYWRIGHT_MODULE` 可指向已有的 `playwright-core` 模块。它创建独占测试库，直接连接真实接口，所有语义运行都限定零输出预算，结束时清理自己的库。

模型服务的网络错误会明确返回失败；服务端现在只记录受控错误代码，不记录密钥、规则或评价。验收时曾遇到连接不稳定，最后的成功记录和失败恢复说明均保留在验证目录。

连接 observer 后，可在「运行研判」中载入 12 笔合成教学订单，再选择「确认运行」。首页在执行后显示实例返回的订单和城市分布。展开「SQL 与执行计划」可查看按当前条件生成的 SQL。预览计划只向数据库发出普通计数、预算设置和 EXPLAIN。运行才可能把候选订单的评价送到 DeepSeek。现有业务表可在「配置条件 → 数据源与字段」映射单列订单主键、城市、整型金额分值和评价文本。

语义模型沿用服务端的 `DEEPSEEK_API_KEY`，可单独设置 `DEEPSEEK_SEMANTIC_MODEL` 和部署版本 `DEEPSEEK_SEMANTIC_MODEL_REVISION`。开发及生产启动命令会在 `127.0.0.1:37891` 启动模型桥。若要独立运行，可用 `npm run semantic`，在 Studio 进程设 `MINIOB_SEMANTIC_PROVIDER=0`。自定义端口时，observer 和模型桥使用相同的 `MINIOB_SEMANTIC_PORT`。

SQL 编辑器也支持 `SEMANTIC_MATCH(文本列, '口径')`。把 `SET semantic_budget_tokens = 8192;`、查询和 `SHOW SEMANTIC STATS;` 放在同一个脚本运行，三条语句就会共用连接。这里的预算限制模型输出 token；诊断另列实际输入、实际输出、已扣输出预算、调用批数和缓存命中。

普通单元测试以 Node.js 24 运行 `node --test tests/*.test.js`。真实服务启动后，`node tests/observer-studio.mjs` 会建立并清理独立测试库，验证索引计划及零模型调用的查询。需要连同付费模型验证冷查询和缓存重跑时，在运行该测试前设置 `SEMANTIC_LIVE=1`。单独验证本机模型桥可用 `node tests/semantic-live.mjs`，仅发送两条合成评价。

## DataChat

在 `miniob-studio/.env.local` 中填写 DeepSeek API 密钥。

```dotenv
DEEPSEEK_API_KEY=你的密钥
DEEPSEEK_MODEL=deepseek-flash
```

`npm run dev` 和 `npm start` 使用同一个配置文件。保存后，DataChat 在下一次提问时读取新值。进程中已有的非空同名环境变量优先。模型默认使用 `deepseek-flash`，`DEEPSEEK_MODEL` 可省略。密钥由 Node.js 网关读取，`.env.local` 已加入 Git 忽略列表。普通 SQL 工作台可在未配置密钥时使用。

从查询或表标签打开 DataChat 时，默认使用该标签的数据库。通过对话区顶部的「数据库」下拉框可切换，每个库保留自己的对话。导入电商示例后，可以问「按商品统计销量，从高到低排序，返回商品名和总销量」，再追问「只保留前 3 名」。

网关将当前库的表名、字段名和类型、当前问题及最近四轮问答发给 DeepSeek。DeepSeek 可以调用 `run_sql` 分析数据，每轮最多尝试 8 次，每次执行一条经过网关校验的只读 `SELECT`。查询工具返回最多 10 行、12 列、4 KiB 的预览给 DeepSeek，用来修正 SQL 或生成分析。预览省略常见密码和令牌字段，浏览器仍可查看网关返回的完整结果。

DataChat 以 Markdown 显示分析解释。在结果中展开「生成的 SQL」可复核查询。DeepSeek 根据问题选择统计字段和聚合方式，适合绘图时调用 `visualize_result` 指定查询、图表类型与坐标轴。支持柱状图、折线图、散点图、直方图和相关性热力图。图表可收起，无需手动选字段。对话记录保存在当前页面的标签中。
