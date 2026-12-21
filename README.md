# SenseDB

SenseDB 是基于 MiniOB 的数据库工作台。你可以在浏览器里建表、查看表之间的关系、执行 SQL，也可以让数据库按中文描述筛选文本。

例如，运营人员想找出**金额超过 500 元，且买家明确抱怨配送延误**的订单。金额可以直接比较，评价则需要区分“送晚了”“包装破损”和“担心迟到但按时送达”。SenseDB 用 `SEMANTIC_MATCH` 表达这条判断规则，让它和金额条件一起出现在 `WHERE` 中。

**第一次使用**建议先[启动数据库](#1-启动数据库)，再[启动工作台](#2-启动工作台)，最后[导入示例并验证查询](#3-导入示例并验证查询)。这三步无需模型密钥。

![SenseDB SQL 编辑器中的语义筛选与订单原文](docs/images/semantic-query.png)

上图来自《SenseDB 课程报告》图 3-3。报告在商城库的前 7 笔订单中找出两笔配送延误投诉。下文教程使用独立的 12 笔教学订单，便于在空库中复现。

## 系统架构

![SenseDB 工作台、SQL 引擎、语义谓词调用与存储引擎](docs/images/architecture.png)

工作台和数据库分别运行在两个进程中。网关接收网页请求，通过 MySQL 协议连接本项目的 `observer`。普通 SQL 由内核执行。启用 AI 后，有两种不同的使用方式。

| 需求 | 使用入口 | 示例 |
| --- | --- | --- |
| 不熟悉表结构，想用自然语言提问 | DataChat | “按城市统计订单数，从高到低排列”，再追问“只看前三名” |
| 已有 SQL，需要逐条判断文本 | SQL 编辑器或履约投诉研判 | 在金额条件之外，只保留明确抱怨配送延误的评价 |

## 1. 启动数据库

Windows 和 Linux 任选一种方式。下面的终端命令默认从仓库根目录 `database_work/` 开始执行。数据库启动后保留该终端，在另一个终端启动工作台。

### Windows + WSL1

在 Windows 安装 Node.js，启用“适用于 Linux 的 Windows 子系统”并按系统提示重启。仓库的 [PowerShell 脚本](miniob-studio/start-wsl1.ps1) 使用 WSL1 运行 Linux 版数据库，工作台直接在 Windows 运行。

先在 PowerShell 查看已有发行版。

```powershell
wsl.exe --list --verbose
cd miniob-studio
```

- 如果已有 `MiniOB-Course` 且版本为 1，直接执行下方的日常启动命令。
- 如果还没有该发行版，准备 [Ubuntu 24.04 amd64 WSL 根文件系统](https://cloud-images.ubuntu.com/wsl/releases/24.04/current/)，将下方路径换成实际下载位置。首次导入会创建独立的 `MiniOB-Course` 发行版并启动数据库。

```powershell
.\start-wsl1.ps1 -Action Start -Rootfs "D:\Downloads\ubuntu-rootfs.tar.gz"
```

日常启动只需在 `miniob-studio` 目录运行以下命令。

```powershell
.\start-wsl1.ps1 -Action Start
```

脚本优先使用本机编译的内核，否则使用仓库附带的 Linux x86-64 程序。数据库文件保存在该发行版的 `/root/miniob-course-data`。重新启动时使用同一发行版即可继续访问原数据。

### Linux / Ubuntu

先准备 `build-essential`、`cmake`、`ninja-build`、`flex` 和 `bison`。下面使用[本地构建脚本](miniob/build-local.sh)编译依赖及内核，并在固定目录中启动数据库。

```bash
bash miniob/build-local.sh
repo="$PWD"
build="${MINIOB_BUILD_DIR:-$HOME/.cache/miniob-course/build}"
mkdir -p "$HOME/sensedb-data"
cd "$HOME/sensedb-data"
"$build/miniob/bin/observer" -P mysql -p 6789 -f "$repo/miniob/etc/observer.ini"
```

`-P mysql` 启用网关需要的协议。下次启动可以跳过编译，从仓库根目录执行其余命令。请保持数据目录一致，避免启动后看不到之前创建的库。

## 2. 启动工作台

打开第二个终端。项目要求 Node.js 18 及以上，[.nvmrc](.nvmrc) 指定 Node.js 22。首次启动执行以下命令。

```sh
cd miniob-studio
node --version
npm ci
npm run build
npm start
```

浏览器打开 [http://127.0.0.1:5173](http://127.0.0.1:5173)。左侧对象浏览器能加载数据库列表，说明网页、网关和数据库已经连通。

- **再次启动**时，依赖和前端代码没有变化，只需启动数据库并在 `miniob-studio` 执行 `npm start`。
- **修改前端**时，安装依赖后可用 `npm run dev` 启动开发服务器。使用构建版前需重新运行 `npm run build`。
- **停止服务**时，先结束正在执行的查询，再在工作台和数据库终端分别按 `Ctrl+C`。

## 3. 导入示例并验证查询

1. 在对象浏览器中新建空数据库，例如 `sensedb_demo`，选中它后打开查询标签。
2. 复制 [00-prepare.sql](miniob-studio/examples/semantic-predicate-guide/00-prepare.sql) 的全部内容，在编辑器中执行一次。脚本创建订单评价表、插入 12 笔合成订单、建立金额索引并更新统计信息。
3. 在同一个库中执行下面两条 SQL，核对结果区的两张表。

```sql
SELECT COUNT(*) AS total_orders
FROM studio_fulfillment_reviews;

SELECT order_id, city, amount_cents, review_text
FROM studio_fulfillment_reviews
WHERE amount_cents > 50000
ORDER BY order_id;
```

第一条应返回 **12**，第二条应返回 **9 行**。金额以分存储，500 元等于 50000 分。订单 `FR-2409` 恰好为 500 元，因此不满足严格大于的条件。

如果想练习多表查询，可在另一个空库导入[电商示例](miniob-studio/examples/shop-miniob.sql)，通过 `orders.id = order_service.id` 关联订单和服务记录，再用表关联图查看外键关系。

![商城数据库中订单、明细、商品与服务记录之间的外键关系](docs/images/relations.jpeg)

图中的连线表示外键关系。例如，订单明细通过 `order_items.order_id` 关联 `orders.id`。一笔订单可能包含多条明细，按订单统计金额时要避免重复计入。

## 4. 用语义查询识别配送投诉

### 配置模型

在 `miniob-studio/.env.local` 写入自己的密钥，然后重新启动工作台。密钥只放在本地，不要写进 SQL 或提交到 Git。

```dotenv
DEEPSEEK_API_KEY=替换为自己的密钥
```

工作台默认同时启动本地模型桥。执行语义查询时，未命中缓存的候选评价可能发送给模型服务并产生费用。建议先使用合成订单，处理业务数据前确认允许向外部服务发送相应内容。

### 在 DataChat 中提问

如果已导入电商示例，切换到对应数据库，打开 DataChat，输入“哪五个城市的订单最多？”。可以在表格中核对数量，也可以展开「生成的 SQL」查看分组和排序方式。

![DataChat 返回订单量前五的城市及横向柱状图](docs/images/datachat.png)

### 在 SQL 编辑器中执行语义查询

切回第 3 节创建的 `sensedb_demo` 数据库。

下面固定先筛金额，便于和上一步的 9 行结果比较。请**选中整段一次执行**。工作台每次执行会新建连接，分开运行会丢失会话设置或读不到上一条查询的统计信息。

```sql
SET semantic_plan_order = 'sql_first';
SET semantic_cache = 'on';
SET semantic_budget_rows = 16;
SET semantic_budget_calls = 16;
SET semantic_budget_tokens = 8192;

SELECT order_id, city, amount_cents, review_text
FROM studio_fulfillment_reviews
WHERE amount_cents > 50000
  AND SEMANTIC_MATCH(review_text,
      '买家明确抱怨送货晚于预期。排除包装破损、客服回复慢和担心迟到但按时送达的情况。')
ORDER BY order_id;

SHOW SEMANTIC STATS;
```

### 复核结果

先读评价原文，再看模型判断。下表是按上述规则进行人工复核的例子，实际模型输出可能有差异。

| 订单 | 评价摘录 | 预期判断 |
| --- | --- | --- |
| FR-2401 | 说好周二到，周五才送来。 | 保留，明确超过约定日期 |
| FR-2403 | 晚上下单第二天就收到了，外盒却压坏了一个角。 | 排除，投诉的是包装 |
| FR-2405 | 快递按时到了，问客服怎么保存等了很久才回复。 | 排除，等待的是客服回复 |
| FR-2411 | 起初担心会迟到，还好赶上了聚餐，配送很准时。 | 排除，实际按时送达 |

最后查看 `SHOW SEMANTIC STATS` 中的模型调用次数、缓存命中和输入输出 token。重复执行相同脚本，可以比较两次用量。`semantic_budget_tokens` 只限制输出 token，不能用它推算全部费用。

下面是开头商城查询的缓存复查结果。7 行候选中有 1 行评价为空，其余 6 行命中缓存，最终返回 2 行。本次 `provider_calls` 为 0，说明没有再次调用模型。

![商城订单语义查询的候选行、匹配行、缓存命中和模型调用统计](docs/images/semantic-stats.png)

要观察优化器如何选择执行顺序，将 `sql_first` 改为 `auto`，在 `SELECT` 前加上 `EXPLAIN`，连同设置语句一起运行。更多示例见 [SQL 示例索引](miniob-studio/examples/semantic-predicate-guide/README.md)，其中标明了模型调用条件和预期报错。

## 5. 配置与排错

| 现象 | 检查方法 |
| --- | --- |
| 出现 `Ubuntu rootfs missing` | 首次导入时用 `-Rootfs` 指向本地根文件系统压缩包。已有发行版时核对名称和 WSL 版本。 |
| 网页能打开，数据库列表加载失败 | 检查数据库终端是否仍在运行，确认使用 `-P mysql`。网关默认连接 `127.0.0.1:6789`，设置了 `MINIOB_SOCKET` 时优先使用该路径。 |
| 6789 端口被占用 | Windows 启动脚本加 `-Port 6790`，同时在工作台 PowerShell 中执行 `$env:MINIOB_PORT='6790'`，再启动工作台。 |
| 5173 端口被占用 | 在工作台 PowerShell 中执行 `$env:WEB_PORT='5174'`，再运行 `npm start`，访问新端口。 |
| 准备脚本提示表已存在 | 已成功导入时跳过准备步骤。若上次只执行了一部分，换一个空库重试，避免重复写入。 |
| 普通 SQL 正常，语义查询失败 | 检查密钥、模型服务连接和模型桥端口。默认地址为 `127.0.0.1:37891`，自定义时数据库和模型桥的 `MINIOB_SEMANTIC_PORT` 必须一致。 |

脚本遇到第一条错误就会停止，之前已提交的修改仍会保留。每条查询最多展示 1000 行，CSV 导出当前展示的结果。核对总量时可单独运行 `COUNT(*)`。

## 6. 源码与测试

| 目录 | 内容 |
| --- | --- |
| [miniob/src/observer](miniob/src/observer/) | 数据库服务、SQL 解析与执行、存储管理 |
| [miniob/test](miniob/test/) | SQL 用例和内核集成测试 |
| [miniob-studio/src](miniob-studio/src/) | Vue 界面、对象浏览器、查询编辑器和语义分析页面 |
| [miniob-studio/server](miniob-studio/server/) | API、数据库连接、DataChat 和模型桥 |
| [miniob-studio/examples](miniob-studio/examples/) | 电商数据和可运行的语义 SQL 示例 |
| [scripts](scripts/) | Linux 开发环境、构建和服务管理脚本 |

在 `miniob-studio` 下运行以下命令，可检查教程引用的源码位置和 SQL 脚本拆分逻辑，无需连接数据库或模型。

```sh
node --test tests/predicate-guide-content.test.js
```

Windows 下可在同一目录运行 `.\start-wsl1.ps1 -Action Test` 检查内核与 SQL 行为。修改 C++ 源码后先执行 `.\start-wsl1.ps1 -Action Build` 重新编译，再运行测试。更多配置和测试方法见[工作台说明](miniob-studio/README.md)。

本文架构图和系统截图均取自《SenseDB 课程报告》图 1-1、图 2-1、图 3-1、图 3-3 和图 3-4。
