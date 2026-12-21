<script setup>
import { computed, ref, watch } from 'vue'
import {
  ArrowUpRight, BarChart3, Check, ChevronDown,
  ChevronRight, CircleAlert, Code2, Database, FileSearch,
  Filter, GitBranch, ListFilter, LoaderCircle, MapPin, MessageSquareText,
  Play, ScanLine, SlidersHorizontal, Table2, X, Zap,
} from 'lucide-vue-next'
import sample from '../shared/fulfillment-case.json'
import { shopSource as standardSource, shopTextFields, fulfillmentSource, fieldRuleText, prepareSemanticQuery } from '../shared/semantic-query.js'
import SemanticPlanInsight from './SemanticPlanInsight.vue'
import SemanticComparison from './SemanticComparison.vue'

import QueryResult from './QueryResult.vue'

const props = defineProps({ database: String, connected: Boolean, tables: Array, refreshEpoch: Number })
const emit = defineEmits(['refresh', 'open-sql'])
const fieldLabels = { id: '订单号字段', city: '城市字段', amountCents: '金额字段（分）' }
const blankRule = (field, rule = '') => ({ field, rule, positiveExample: '', negativeExample: '' })
const defaultSettings = () => ({
  minAmount: 500, budgetTokens: 8192, source: { ...standardSource }, order: true, revision: null,
  fields: shopTextFields,
  rules: [blankRule(standardSource.comment, sample.rule)],
})
const fieldResults = ref(new Map())
const selectedField = ref('')
const shopNote = ref('')
const loadingConfig = ref(false)
const configError = ref('')
const tableKey = computed(() => 'studio.fieldTable.' + props.database)
const tableNames = computed(() => [...new Set([standardSource.table, ...(props.tables || [])])])
const freeFields = computed(() => draft.value.fields.filter(name => !draft.value.rules.some(r => r.field === name)))
let configId = 0
const settings = ref(defaultSettings())
const draft = ref(), configDialog = ref(), runDialog = ref(), orderDialog = ref()
const result = ref(null), plan = ref(null), pending = ref(''), notice = ref(''), error = ref('')
const failure = ref(null)
const runMode = ref('run'), comparison = ref(null)
const definitions = ref([]), definitionsPending = ref(false), definitionsError = ref(''), showDefinitionForm = ref(false)
const emptyDefinition = () => ({ name: '', version: 1, rule: '', positiveExample: '', negativeExample: '' })
const definitionDraft = ref(emptyDefinition())
const sqlTab = ref('sql'), evidenceTab = ref('orders'), cityFilter = ref(), selectedOrder = ref(null)
const showMapping = ref(false)
const settingsError = ref('')
const publishedDefinitions = computed(() => definitions.value.filter(d => String(d.status).toUpperCase() === 'PUBLISHED'))
const draftDefinitions = computed(() => definitions.value.filter(d => String(d.status).toUpperCase() === 'DRAFT'))
const selectedDefinition = computed(() => publishedDefinitions.value.find(d => d.reference === settings.value.rules[0]?.rule))
const draftDefinition = computed(() => publishedDefinitions.value.find(d => d.reference === draft.value?.rules[0]?.rule.trim()))
const displayedRule = computed(() => selectedDefinition.value?.rule || settings.value.rules[0]?.rule)
const compareEstimate = computed(() => plan.value?.compareEstimate)
const compareCalls = computed(() => compareEstimate.value?.maxProviderCalls ?? (plan.value ? 64 : null))
const compareRows = computed(() => compareEstimate.value?.maxProviderRows ?? (plan.value ? 64 : null))
const comparisonBusy = computed(() => pending.value === 'compare')
const modelBusy = computed(() => pending.value === 'run' || comparisonBusy.value)
let revision = 0, catalogRevision = 0
const sameSource = computed(() => settings.value.source.table === standardSource.table)
const needsSample = computed(() => props.connected && sameSource.value && !props.tables?.includes(standardSource.table))
const orders = computed(() => result.value?.orders ?? [])
const visibleOrders = computed(() => orders.value.filter(o => cityFilter.value === undefined || o.city === cityFilter.value))
const cityName = city => city == null ? '未填写' : city === '' ? '空字符串' : city
const cities = computed(() => result.value?.cities ?? [])
const graphMax = computed(() => Math.max(1,...cities.value.map(c => c.count)))
const topCities = computed(() => cities.value.filter(c => c.count > 0 && c.count === graphMax.value))
const number = n => n == null ? '—' : Number(n).toLocaleString('zh-CN')
const currency = n => n == null ? '—' : (n/100).toLocaleString('zh-CN', {maximumFractionDigits:2})
const sourceLabel = computed(() => result.value || fieldResults.value.size ? '当前实例结果' : '等待实例运行')
const metrics = computed(() => [
  { label: '源订单', value: number(result.value?.totalRows), unit: '笔' },
  { label: '候选订单', value: number(result.value?.candidateRows), unit: '笔' },
  { label: '命中投诉', value: number(orders.value.length), unit: '笔' },
  { label: '涉及订单金额', value: currency(orders.value.reduce((sum, order) => sum + Number(order.amountCents), 0)), unit: '元' },
])
const orderRule = computed(() => settings.value.order && settings.value.rules[0])
const otherRules = computed(() => settings.value.rules.slice(orderRule.value ? 1 : 0))
const runRules = computed(() => settings.value.rules.filter(item => !selectedField.value || item.field === selectedField.value))
const includeOrder = computed(() => !!orderRule.value && runRules.value.includes(orderRule.value))
function fieldSql(item) {
  return 'SET semantic_budget_tokens = ' + settings.value.budgetTokens + ';\n' + item.sql
}
function orderArgs(config) {
  const first = config.rules[0]
  const rule = first.rule.startsWith('@') ? first.rule : fieldRuleText(first)
  return { source: config.source, minAmount: config.minAmount, budgetTokens: config.budgetTokens, rule }
}
const prepared = computed(() => orderRule.value ? prepareSemanticQuery(orderArgs(settings.value)) : null)
// A confirmation preview may be cancelled or choose a new plan. Keep the last
// completed run's SQL, EXPLAIN and telemetry together until a new run starts.
const displayedPlan = computed(() => result.value || plan.value)
const sql = computed(() => prepared.value.budgetSql + '\n' + (displayedPlan.value?.sql || prepared.value.sql))
const sqlLines = computed(() => sql.value.split('\n').map(line => line.split(/('[^']*'|"[^"]*"|\b(?:SET|SELECT|FROM|WHERE|AND|SEMANTIC_MATCH|ORDER BY)\b|\b\d+\b)/gi).filter(Boolean).map(token => ({
  token, type: /^['"]/.test(token) ? 'str' : /^\d/.test(token) ? 'num' : /^(set|select|from|where|and|semantic_match|order by)$/i.test(token) ? 'kw' : '',
}))))
const planText = data => Array.isArray(data?.plan) ? data.plan.join('\n') : String(data?.plan || '')
const currentPlan = computed(() => planText(displayedPlan.value))
// An unselected alternative in candidate_costs is not the winning order.
const executionOrder = computed(() => planText(plan.value).match(/(?:^|[, (])order=(sql_first|semantic_first)(?=[, )\n]|$)/)?.[1])
const modelReadUpper = computed(() => !plan.value ? null : executionOrder.value === 'sql_first' ? plan.value.candidateRows : plan.value.totalRows)
function clearEvidence() {
  fieldResults.value.clear()
  result.value = null; comparison.value = null
  cityFilter.value = undefined; selectedOrder.value = null; evidenceTab.value = 'orders'
  orderDialog.value?.close()
}
function invalidate() {
  revision++
  clearEvidence()
  plan.value = null; error.value = ''; notice.value = ''; pending.value = ''; failure.value = null
}
watch([() => props.database, () => props.refreshEpoch, () => props.connected], ([database, epoch, connected], [oldDatabase, oldEpoch]) => {
  ++catalogRevision
  definitions.value = []; definitionsPending.value = false; definitionsError.value = ''
  if (database !== oldDatabase || epoch !== oldEpoch || !connected) {
    invalidate()
    runDialog.value?.close(); configDialog.value?.close()
    draft.value = undefined; showDefinitionForm.value = false; definitionDraft.value = emptyDefinition()
    settings.value = defaultSettings()
    shopNote.value = ''
    configError.value = ''
    configId++
    loadingConfig.value = false
  }
  if (connected) {
    loadDefinitions()
    const last = localStorage.getItem(tableKey.value)
    if (last && tableNames.value.includes(last)) loadTable(last, false)
    else if (props.tables?.includes(standardSource.table)) loadTable(standardSource.table, false)
  }
}, { immediate: true })

async function loadTable(table, editing) {
  const id = ++configId
  loadingConfig.value = true
  settingsError.value = ''
  configError.value = ''
  try {
    const data = await post('fields/load', { database: props.database, table })
    if (id !== configId) return
    const config = defaultSettings()
    config.source = { ...config.source, ...data.options?.source, table }
    config.revision = data.revision
    config.fields = data.fields
    config.budgetTokens = data.options?.budgetTokens ?? 8192
    config.minAmount = data.options?.minAmount ?? 500
    if (!data.revision && table === fulfillmentSource.table) {
      config.source = { ...fulfillmentSource }
    } else if (data.revision || table !== standardSource.table) {
      config.rules = data.rules
      config.order = !!data.options?.order
    }
    if (editing) {
      draft.value = config
      showMapping.value = false
    } else {
      invalidate()
      settings.value = config
    }
  } catch (e) {
    settingsError.value = e.message
    if (!editing) configError.value = e.message
  } finally {
    if (id === configId) loadingConfig.value = false
  }
}

function openSettings() {
  settingsError.value = ''
  configDialog.value.scrollTop = 0
  draft.value = JSON.parse(JSON.stringify(settings.value))
  showMapping.value = false
  configDialog.value.showModal()
  if (props.connected) loadDefinitions()
}
async function saveSettings() {
  const config = draft.value
  if (loadingConfig.value) return
  const id = ++configId
  loadingConfig.value = true
  settingsError.value = ''
  try {
    if (config.rules.length) {
      const first = config.rules[0]
      config.source.comment = first.field
      if (first.rule.trim().startsWith('@') && (definitionsPending.value || !draftDefinition.value)) {
        throw Error('请在当前数据库中选择已发布的谓词版本。')
      }
      if (config.order) prepareSemanticQuery(orderArgs(config))
    }
    const { table } = config.source
    const data = await post('fields/save', {
      database: props.database, table, revision: config.revision,
      rules: config.rules.map(({ field, rule, positiveExample, negativeExample }) => ({
        field, rule, positiveExample: rule.startsWith('@') ? '' : positiveExample,
        negativeExample: rule.startsWith('@') ? '' : negativeExample,
      })),
      options: { order: config.order, source: config.source, minAmount: config.minAmount, budgetTokens: config.budgetTokens },
    })
    if (id !== configId) return
    localStorage.setItem(tableKey.value, table)
    settings.value = { ...config, rules: data.rules, revision: data.revision, fields: data.fields }
    configError.value = ''
    draft.value = undefined
    sqlTab.value = 'sql'
    invalidate()
    configDialog.value.close()
  } catch (e) {
    if (id === configId) settingsError.value = e.message
  } finally {
    if (id === configId) loadingConfig.value = false
  }
}
async function post(route, data) {
  const response = await fetch('/api/semantic/' + route,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data)})
  let json
  try { json = await response.json() } catch { throw Error('未收到 Studio API 的 JSON 响应，请检查网关连接。') }
  if (!response.ok || json.error) throw Object.assign(Error(json.error || '请求失败'), {
    diagnostic: json.diagnostic, status: response.status, stats: json.stats,
  })
  return json
}
async function updateDefinitions(action = '', payload = {}) {
  const database = props.database
  const id = ++catalogRevision
  definitionsPending.value = true; definitionsError.value = ''
  try {
    let data = await post('definitions' + action, { database, ...payload })
    if (id !== catalogRevision) return false
    if (action && !Array.isArray(data) && !Array.isArray(data.definitions)) data = await post('definitions', { database })
    if (id !== catalogRevision) return false
    const entries = Array.isArray(data) ? data : data.definitions
    if (!Array.isArray(entries)) throw Error('口径目录返回不完整，请重新读取。')
    definitions.value = entries.map(d => ({ ...d, reference: d.reference || '@' + d.name + ':' + d.version }))
    return true
  } catch (e) {
    if (id === catalogRevision) {
      if (!action) definitions.value = []
      definitionsError.value = e.message
    }
    return false
  } finally { if (id === catalogRevision) definitionsPending.value = false }
}
function loadDefinitions() { return updateDefinitions() }
function chooseDefinition(reference) {
  const selected = publishedDefinitions.value.find(d => d.reference === reference)
  const previous = draftDefinition.value
  if (selected) draft.value.rules[0].rule = selected.reference
  else if (draft.value.rules[0].rule.startsWith('@')) draft.value.rules[0].rule = previous?.rule || sample.rule
}
async function createDefinition() {
  if (definitionsPending.value) return
  if (await updateDefinitions('/create', { ...definitionDraft.value, status: 'DRAFT' })) {
    showDefinitionForm.value = false
    definitionDraft.value = emptyDefinition()
  }
}
async function publishDefinition(definition) {
  if (definitionsPending.value) return
  const editing = draft.value
  const ok = await updateDefinitions('/publish', { name: definition.name, version: definition.version })
  if (!ok || editing !== draft.value || !configDialog.value?.open) return
  if (!editing.rules.length) return
  if (publishedDefinitions.value.some(d => d.reference === definition.reference)) editing.rules[0].rule = definition.reference
  else definitionsError.value = '目录尚未确认该版本已发布，请刷新核对。'
}
async function request(kind) {
  if (pending.value) return
  const id = ++revision
  pending.value = kind; error.value = ''; failure.value = null; notice.value = ''
  if (kind === 'compare' || kind === 'sample') clearEvidence()
  if (kind === 'sample') plan.value = null
  try {
    const payload = { database: props.database, ...(orderRule.value ? orderArgs(settings.value) : {}) }
    const data = await post(kind, kind === 'sample' ? {database:props.database} : payload)
    if (id !== revision) return
    if (kind === 'sample') {
      shopNote.value = data.foreignKeys === false ? '当前实例采用兼容建表方式，保留主键和索引，未启用外键约束。' : ''
      emit('refresh')
      notice.value = '教学样表已就绪。'
      plan.value = null
    } else if (kind === 'plan') {
      plan.value = data
    } else if (kind === 'compare') {
      comparison.value = data
      runDialog.value.close()
    } else {
      result.value = data; plan.value = data; cityFilter.value = undefined; evidenceTab.value = 'orders'
    }
    return true
  } catch (e) { if (id === revision) { error.value = e.message; failure.value = e } }
  finally { if (id === revision) pending.value = '' }
}
async function confirmRun() {
  if (runMode.value === 'compare') return request('compare')
  if (!selectedField.value) clearEvidence()
  if (includeOrder.value) {
    result.value = null
    if (!await request('run')) return
  }
  const id = ++revision
  pending.value = 'run'
  for (const item of runRules.value) {
    if (item === orderRule.value) continue
    notice.value = '正在分析 ' + item.field + '…'
    try {
      const data = await post('fields/run', { database: props.database, table: settings.value.source.table,
        field: item.field, revision: settings.value.revision })
      if (id !== revision) return
      fieldResults.value.set(item.field, data)
    } catch (e) {
      if (id !== revision) return
      fieldResults.value.set(item.field, { error: e.message })
    }
  }
  notice.value = pending.value = ''
  runDialog.value.close()
}
async function openRun(mode = 'run', field = '') {
  selectedField.value = mode === 'compare' ? settings.value.source.comment : field
  runMode.value = mode
  notice.value = ''; error.value = ''; failure.value = null
  plan.value = null
  runDialog.value.showModal()
  if (props.connected && !needsSample.value && includeOrder.value) await request('plan')
}
async function startSample() {
  await openRun()
  await importSample()
}
async function importSample() {
  if (await request('sample') && (!includeOrder.value || await request('plan'))) notice.value = '教学样表已就绪，可确认运行。'
}
async function selectSqlTab(tab) {
  sqlTab.value = tab
  if (tab === 'plan' && props.connected && !displayedPlan.value) await request('plan')
}
function inspectOrder(o) { selectedOrder.value = o; orderDialog.value.showModal() }
function selectCity(city) {
  cityFilter.value = cityFilter.value === city ? undefined : city
  evidenceTab.value = 'orders'
}
const statRows = computed(() => {
  const stats = result.value?.stats
  if (!stats) return []
  return [
    ['模型部署标识', stats.model?.length > 24 ? stats.model.slice(0,12) + '…' + stats.model.slice(-8) : stats.model, stats.model], ['语义算子输入记录', stats.candidates], ['语义判定命中', stats.semanticMatches ?? stats.matched], ['最终返回订单', result.value.orders.length],
    ['供应商调用批数', stats.providerCalls], ['批大小', stats.batchSize], ['提交模型行数', stats.providerRows],
    ['缓存命中', stats.cacheHits], ['批内去重命中', stats.dedupHits], ['空文本行', stats.nullRows],
    ['输入 tokens', stats.usageKnown ? stats.inputTokens : '未返回'], ['输出 tokens', stats.usageKnown ? stats.outputTokens : '未返回'],
    ['实测总 tokens', stats.usageKnown ? stats.tokens : '未返回'], ['已扣输出预算',stats.chargedOutputTokens],
    ['执行耗时', result.value.durationMs == null ? '—' : result.value.durationMs + ' ms'],
    ['计划执行顺序', stats.planOrder === 'semantic_first' ? '语义条件优先' : stats.planOrder === 'sql_first' ? '普通条件优先' : '—'],
    ['计划缓存策略', stats.cachePolicy || '—'], ['已完成反馈轮次', stats.feedbackSamples ?? '—'],
  ]
})
</script>

<template>
  <div class="semantic" data-testid="semantic-workbench">
    <header class="case-title">
      <div>
        <h1>语义分析</h1>
        <p>选择一张表，给每个文本字段写一条规则。运行后按字段查看匹配记录。</p>
      </div>
      <div class="case-actions">
        <button class="button" :disabled="!!pending || loadingConfig" @click="openSettings"><SlidersHorizontal :size="15"/> 配置条件</button>
        <button class="button case-primary" data-testid="semantic-run" :disabled="!!pending || loadingConfig || !settings.rules.length || settings.rules.some(item => item.sql === null)" @click="openRun('run')"><Play :size="14" fill="currentColor"/> 运行研判</button>
      </div>
    </header>

    <p v-if="configError" class="inline-status">{{ configError }}</p>
    <section class="rule-banner" aria-label="当前研判规则">
      <div class="rule-copy">
        <div class="rule-cap"><ScanLine :size="17"/> 当前研判规则</div>
        <p v-if="!settings.rules.length">点击「配置条件」添加字段规则。</p>
        <div v-for="(item,index) in settings.rules" :key="item.field" class="rule-summary">
          <div><code>{{ item.field }}</code><h2>{{ index === 0 ? displayedRule : item.rule }}</h2></div>
          <button v-if="settings.rules.length > 1" class="single-run" :disabled="!!pending || !item.sql" @click="openRun('run',item.field)">运行此字段</button>
        </div>
        <span v-if="selectedDefinition" class="rule-version">{{selectedDefinition.name}} · v{{selectedDefinition.version}} · 已发布</span>
      </div>
      <dl class="rule-filters">
        <div><dt><Database :size="15"/>数据源</dt><dd :title="database + '.' + settings.source.table">{{ sameSource ? 'orders · 电商样例' : settings.source.table }}</dd></div>
        <div v-if="orderRule"><dt><Filter :size="15"/>订单金额</dt><dd>&gt; ¥{{ number(settings.minAmount) }}</dd></div>
        <div><dt><Zap :size="15"/>每条预算</dt><dd>{{ number(settings.budgetTokens) }} <small>tokens</small></dd></div>
      </dl>
    </section>

    <div class="section-line"><h2>研判结果</h2><span class="source-badge" :class="{live:!!result || !!fieldResults.size}"><i/>{{ sourceLabel }}</span></div>
    <section v-if="!result && !fieldResults.size" class="surface result-awaiting" aria-label="研判结果">
      <span class="awaiting-icon"><FileSearch :size="27" /></span>
      <div>
        <template v-if="needsSample">
          <h3>载入电商样例，试试 480 笔订单</h3>
          <p>从 shop-miniob.sql 载入用户、分类、商品、订单、明细和渠道服务数据。可分别分析客户评价、留言和客服回复。点击「确认运行」后才会调用模型。</p>
          <button class="button case-primary" :disabled="!!pending" @click="startSample"><Database :size="14"/>载入样例并预览</button>
          <button class="text-button" :disabled="!!pending" @click="openSettings()">使用自己的表</button>
        </template>
        <template v-else>
          <h3>还没有研判结果</h3>
          <p v-if="connected">点击「配置条件」修改规则，或点击「运行研判」一次查询所有已配置的字段。</p>
          <p v-else>连接数据库后即可载入示例订单。你也可以先查看下方的 SQL。</p>
        </template>
      </div>
    </section>

    <template v-else>
    <dl class="metric-grid">
      <div v-for="metric in metrics" :key="metric.label" class="metric-card">
        <dt>{{ metric.label }}</dt>
        <dd class="metric-value">{{ metric.value }} <small>{{ metric.unit }}</small></dd>
      </div>
    </dl>

    <section class="surface city-panel" aria-label="投诉城市分布">
      <div class="surface-heading"><h2><BarChart3/>投诉城市分布</h2><span v-if="cities.length" class="surface-note">选择城市以筛选订单</span></div>
      <div v-if="cities.length" class="city-chart">
        <button v-for="c in cities" :key="c.city" class="bar-row" :class="{chosen:cityFilter === c.city}" :aria-pressed="cityFilter===c.city" :aria-label="'筛选城市 '+cityName(c.city)+'，'+c.count+' 笔'" @click="selectCity(c.city)">
          <span class="bar-name">{{ cityName(c.city) }}</span><span class="bar-track"><i :style="{width:c.count/graphMax*100+'%'}"/></span><strong>{{ c.count }}<small> 笔</small></strong>
        </button>
      </div>
      <div v-else class="case-empty"><MapPin/>没有符合条件的订单</div>
    </section>

    <section class="surface evidence" aria-label="研判明细">
      <div class="surface-heading"><div class="evidence-tabs"><button :aria-pressed="evidenceTab==='orders'" @click="evidenceTab='orders'"><Table2/>订单证据</button><button :aria-pressed="evidenceTab==='summary'" @click="evidenceTab='summary'"><FileSearch/>研判结论</button><button :aria-pressed="evidenceTab==='stats'" @click="evidenceTab='stats'"><Zap/>执行诊断</button></div>
        <label v-if="evidenceTab==='orders'" class="city-filter"><ListFilter :size="14"/><select v-model="cityFilter" aria-label="筛选证据城市"><option :value="undefined">全部城市</option><option v-for="c in cities" :key="c.city" :value="c.city">{{cityName(c.city)}}</option></select></label>
      </div>
      <template v-if="evidenceTab==='orders'">
        <div v-if="visibleOrders.length" class="evidence-scroll"><table><thead><tr><th>订单号</th><th>城市</th><th class="amount">订单金额</th><th>评价原文</th><th aria-label="查看详情"></th></tr></thead>
          <tbody><tr v-for="o in visibleOrders" :key="o.id"><td><button class="order-link" @click="inspectOrder(o)">{{o.id}}</button></td><td>{{cityName(o.city)}}</td><td class="amount">¥{{currency(o.amountCents)}}</td><td class="comment">{{o.comment}}</td><td><button class="row-open" :aria-label="'查看订单 '+o.id" @click="inspectOrder(o)"><ChevronRight :size="15"/></button></td></tr></tbody>
        </table></div><div v-else class="case-empty"><FileSearch/>{{ cityFilter === undefined ? '当前条件没有命中记录' : '该城市没有命中记录' }}</div>
        <div class="evidence-foot">共 {{visibleOrders.length}} 笔 <span>{{result ? (sameSource ? '教学样表 / ' : '')+database+'.'+settings.source.table : sourceLabel}}</span></div>
      </template>
      <div v-else-if="evidenceTab==='summary' " class="case-conclusion">
        <span class="source-badge"><i/>{{sourceLabel}}</span><h3>{{orders.length ? '共有 '+number(orders.length)+' 笔订单符合当前规则' : '当前规则未命中订单'}}</h3>
        <p v-if="orders.length">涉及订单金额 ¥{{metrics[3].value}}。{{topCities.map(c=>cityName(c.city)).join('、')}}的命中订单最多，{{topCities.length === 1 ? '共' : '各'}} {{graphMax}} 笔。</p>
        <button class="text-button" @click="cityFilter=undefined; evidenceTab='orders'">查看订单证据 <ChevronRight :size="13"/></button>
      </div>
      <div v-else class="stats-grid"><div v-for="[label,value,full] in statRows" :key="label"><span>{{label}}</span><strong :title="full">{{value ?? '—'}}</strong></div></div>
    </section>

    </template>

    <article v-for="item in otherRules" :key="item.field" class="surface field-output">
      <div class="surface-heading">
        <h2>{{ item.field }}</h2>
        <button v-if="item.sql" class="text-button" @click="emit('open-sql',fieldSql(item),database)">在编辑器打开 <ArrowUpRight :size="13"/></button>
      </div>
      <pre v-if="item.sql">{{ fieldSql(item) }}</pre>
      <p v-else>字段已失效，请在配置条件中修改或删除。</p>
      <template v-if="fieldResults.has(item.field)">
        <p v-if="fieldResults.get(item.field).rows">
          {{ fieldResults.get(item.field).truncated ? '仅显示前' : '命中' }} {{ fieldResults.get(item.field).rows.length }} 行
          <template v-if="fieldResults.get(item.field).stats"> · 提交模型 {{ fieldResults.get(item.field).stats.providerRows }} 行 · 缓存命中 {{ fieldResults.get(item.field).stats.cacheHits }} 行</template>
        </p>
        <QueryResult :item="fieldResults.get(item.field)" compact/>
      </template>
    </article>
    <details v-if="orderRule" class="surface query-details" :open="!result">
      <summary><Code2 :size="17"/> SQL 与执行计划 <ChevronDown :size="16"/></summary>
      <section class="sql-panel" aria-label="SQL 与执行计划">
        <div class="surface-heading">
          <div class="switch-control"><button :aria-pressed="sqlTab==='sql'" @click="selectSqlTab('sql')">SQL</button><button :aria-pressed="sqlTab==='plan'" @click="selectSqlTab('plan')">EXPLAIN</button></div>
          <button class="text-button" @click="emit('open-sql',sql,database)">在编辑器打开 <ArrowUpRight :size="13"/></button>
        </div>
        <div v-if="sqlTab==='sql'" class="sql-help">
          <p><code>{{ settings.source.amountCents }} &gt; {{ prepared.minCents }}</code> 筛选金额超过 {{ number(settings.minAmount) }} 元的订单，表里用分保存金额。</p>
          <p><code>SEMANTIC_MATCH</code> 让模型判断 <code>{{ settings.source.comment }}</code> 中的评价是否符合{{ selectedDefinition ? '已发布的规则 ' + settings.rule : '引号里的中文规则' }}。<code>AND</code> 要求两个条件同时成立。</p>
          <p v-if="orderRule.rule === sample.rule">例如，“同城配送用了四天，比普通快递还慢”符合配送延误规则，“送货很快，但客服隔天才回答我的问题”应排除。</p>
        </div>
        <div v-if="sqlTab==='sql'" class="sql-preview" tabindex="0" aria-label="当前条件生成的 SQL"><div v-for="(line,i) in sqlLines" :key="i" class="syntax-line"><span aria-hidden="true">{{i+1}}</span><code><b v-for="(t,j) in line" :key="j" :class="t.type">{{t.token}}</b></code></div></div>
        <pre v-else-if="currentPlan" class="explain-output" tabindex="0">{{currentPlan}}</pre>
        <div v-else class="case-empty small"><GitBranch/><span>{{ pending === 'plan' ? '正在读取执行计划…' : error || (connected ? '读取实例执行计划' : '连接 SenseDB 后可读取 EXPLAIN') }}</span><button v-if="connected && !pending" class="text-button" @click="request('plan')">重新读取</button></div>
      </section>
      <SemanticPlanInsight v-if="sqlTab==='plan'" :plan="displayedPlan" :stats="result?.stats"><button class="text-button" :disabled="!connected || !!pending" @click="selectSqlTab('plan')">{{pending === 'plan' ? '正在读取计划…' : connected ? '读取执行计划' : '连接 SenseDB 后读取计划'}}</button></SemanticPlanInsight>
    </details>

    <p v-if="orderRule && otherRules.length" class="field-help">执行计划与四组对照仅针对订单字段 {{ settings.source.comment }}。</p>
    <SemanticComparison v-if="orderRule" :comparison="comparison" :pending="!!pending" :connected="connected" @compare="openRun('compare')"/>

    <dialog ref="configDialog" class="case-dialog config-dialog" aria-labelledby="config-title" @cancel="loadingConfig && $event.preventDefault()"><form v-if="draft" @submit.prevent="saveSettings">
      <div class="modal-title"><span class="modal-symbol"><SlidersHorizontal/></span><h2 id="config-title">配置研判条件</h2><button type="button" class="icon-button" :disabled="loadingConfig" aria-label="关闭配置" @click="configDialog.close()"><X :size="18"/></button></div>
      <div class="modal-body">
        <label>数据表<select aria-label="选择分析表" :value="draft.source.table" :disabled="loadingConfig" @change="loadTable($event.target.value,true)">
          <option v-for="name in tableNames" :key="name" :value="name">{{ name }}{{ name === standardSource.table ? ' · 电商样例' : '' }}</option>
        </select></label>
        <p class="field-help">应用条件后，规则会按数据库和表保存。每个字段可单独运行。</p>
        <p v-if="loadingConfig" class="field-help">正在同步配置…</p>
        <fieldset v-else class="rule-editor">
          <div v-for="(item,index) in draft.rules" :key="index" class="rule-item">
            <div class="field-line">
              <label :for="'analysis-field-'+index">分析字段</label>
              <select :id="'analysis-field-'+index" v-model="item.field" required>
                <option v-if="!draft.fields.includes(item.field)" :value="item.field" disabled>{{item.field}}（字段已失效）</option>
                <option v-for="name in draft.fields" :key="name" :disabled="name !== item.field && !freeFields.includes(name)">{{name}}</option>
              </select>
              <button type="button" class="text-button" :aria-label="'删除规则 '+item.field" @click="draft.rules.splice(index,1)">删除</button>
            </div>
            <label v-if="index || !item.rule.startsWith('@')">语义判断规则<textarea v-model="item.rule" required maxlength="1024" rows="2" placeholder="例如，客户明确要求退款"/></label>
            <details v-if="!item.rule.startsWith('@')">
              <summary>正例与反例（选填）</summary>
              <div class="field-pair">
                <label>正例 · 应命中<input v-model="item.positiveExample" placeholder="请把钱退回原账户"></label>
                <label>反例 · 应排除<input v-model="item.negativeExample" placeholder="请问多久能发货？"></label>
              </div>
            </details>
            <div v-if="index === 0" class="predicate-catalog">
          <label>选用谓词版本<select :value="item.rule.startsWith('@') ? item.rule : ''" :disabled="definitionsPending" @change="chooseDefinition($event.target.value)">
            <option value="">自定义文字口径</option>
            <option v-if="item.rule.startsWith('@') && !draftDefinition" :value="item.rule" disabled>{{draft.rules[0].rule}} · {{ definitionsPending ? '正在核对' : '当前库不可用' }}</option>
            <option v-for="definition in publishedDefinitions" :key="definition.reference" :value="definition.reference">{{definition.name}} · v{{definition.version}} · 已发布</option>
          </select></label>
          <template v-if="item.rule.startsWith('@')">
            <p v-if="!draftDefinition" class="catalog-rule">{{ definitionsPending ? '正在读取当前数据库的口径目录。' : '当前库未找到已发布的版本，请刷新或改用文字口径。' }}</p>
            <template v-else>
              <p class="catalog-rule">{{draftDefinition.rule}}</p>
              <div class="catalog-examples"><p><strong>应命中：</strong>{{draftDefinition.positive_example || draftDefinition.positiveExample || '未提供'}}</p><p><strong>应排除：</strong>{{draftDefinition.negative_example || draftDefinition.negativeExample || '未提供'}}</p></div>
              <p class="field-help">SQL 固定引用 {{draft.rules[0].rule}}。口径变化应新建版本，方便复核历史查询。</p>
            </template>
          </template>
          <div class="catalog-actions"><button type="button" class="text-button" :disabled="!connected || definitionsPending" @click="loadDefinitions">刷新目录</button><button type="button" class="text-button" :disabled="!connected || definitionsPending" @click="showDefinitionForm=!showDefinitionForm">{{showDefinitionForm ? '收起新建' : '新建谓词版本'}}</button></div>
          <p v-if="definitionsError" class="field-help catalog-error" role="alert">{{definitionsError}}</p>
          <div v-if="showDefinitionForm" class="definition-editor"><div class="field-pair"><label>谓词名称<input v-model="definitionDraft.name" placeholder="delivery_delay" pattern="[A-Za-z_][A-Za-z0-9_]*" maxlength="48"></label><label>版本号<input v-model.number="definitionDraft.version" type="number" min="1" step="1"></label></div><label>规则<textarea v-model="definitionDraft.rule" maxlength="400" rows="3"/></label><label>应命中的正例<input v-model="definitionDraft.positiveExample" maxlength="400"></label><label>应排除的反例<input v-model="definitionDraft.negativeExample" maxlength="400"></label><p class="field-help">先保存草稿，核对规则与例子后发布；已发布版本不能原地改写。</p><button type="button" class="button" :disabled="definitionsPending || !definitionDraft.name.trim() || !definitionDraft.rule.trim()" @click="createDefinition">{{definitionsPending ? '保存中…' : '保存为草稿'}}</button></div>
          <details v-if="draftDefinitions.length" class="catalog-drafts"><summary>待发布草稿 · {{draftDefinitions.length}}</summary><article v-for="definition in draftDefinitions" :key="definition.reference"><strong>{{definition.name}} · v{{definition.version}}</strong><p>{{definition.rule}}</p><p>正例：{{definition.positive_example || definition.positiveExample || '未提供'}}</p><p>反例：{{definition.negative_example || definition.negativeExample || '未提供'}}</p><button type="button" class="button" :disabled="definitionsPending" @click="publishDefinition(definition)">发布并选用此版本</button></article></details>
        </div>
          </div>
          <p v-if="!draft.fields.length" class="field-help">这张表没有 CHAR 或 TEXT 字段。</p>
          <button type="button" aria-label="添加字段规则" class="button add-field" :disabled="!freeFields.length" @click="draft.rules.push(blankRule(freeFields[0]))">＋ 添加字段规则</button>
          <label class="order-option"><input type="checkbox" v-model="draft.order">按订单金额筛选，汇总首个字段的订单明细</label>
          <div v-if="draft.order">
            <button type="button" class="mapping-toggle" :aria-expanded="showMapping" @click="showMapping=!showMapping"><Database :size="15"/>订单字段映射<ChevronDown :size="14"/></button>
            <div v-if="showMapping" class="mapping-fields">
              <label v-for="(label,k) in fieldLabels" :key="k">{{label}}<input v-model.trim="draft.source[k]" pattern="[A-Za-z_][A-Za-z0-9_]*" required></label>
              <p class="field-help">订单号须为单列主键，城市为文本，金额以分为单位。首个分析字段作为评价原文。</p>
            </div>
          </div>
          <div class="field-pair">
            <label v-if="draft.order">订单金额大于（元）<input v-model.number="draft.minAmount" type="number" min="0" step="0.01" required></label>
            <label>每条查询的输出 token 预算<input v-model.number="draft.budgetTokens" type="number" min="0" step="1" required></label>
          </div>
        </fieldset>
      </div>
      <p v-if="settingsError" class="inline-status" role="alert"><CircleAlert/>{{settingsError}}</p>
      <div class="modal-footer">
        <button type="button" class="button" :disabled="loadingConfig" @click="configDialog.close()">取消</button>
        <button class="button case-primary" :disabled="loadingConfig || !connected || draft.rules.some(item => !item.rule.trim() || !draft.fields.includes(item.field))">应用条件</button>
      </div>
    </form></dialog>

    <dialog ref="runDialog" class="case-dialog" aria-labelledby="run-title" @cancel="modelBusy && $event.preventDefault()">
      <div class="modal-title"><span class="modal-symbol"><Play/></span><h2 id="run-title">{{runMode === 'compare' ? '确认执行方式对照' : includeOrder ? '运行履约投诉研判' : '确认语义分析'}}</h2><button type="button" class="icon-button" aria-label="关闭运行确认" :disabled="modelBusy" @click="runDialog.close()"><X :size="18"/></button></div>
      <div class="modal-body">
        <p v-if="runMode === 'compare'">将对静态小样本执行三次冷跑与一次缓存复查：逐行基线、优化执行、条件反写、缓存复查。模型会读取订单评价，实际发生的调用可能产生费用。</p>
        <template v-else>
          <p>将对 {{ database }}.{{ settings.source.table }} 执行 {{runRules.length}} 条独立查询。字段文本、规则和例子可能提交给模型并产生费用。</p>
          <p v-for="item in runRules" :key="item.field"><strong>{{ item.field }}</strong> · {{item.rule}}</p>
          <p>每条查询的输出预算为 {{number(settings.budgetTokens)}} tokens。{{orderRule ? '各字段都筛选金额超过 '+number(settings.minAmount)+' 元的订单。' : '' }}</p>
          <p v-if="runRules.some(item => item !== orderRule)" class="field-help">各字段独立执行，模型可能读取相应列的全部文本。</p>
        </template>
        <template v-if="includeOrder">
        <p v-if="runRules.length > 1">以下预览仅针对 {{settings.source.comment}}。</p>
        <p class="field-help">{{sameSource ? '数据来源：电商样例 orders，包含合成订单。' : '数据来源：你选择的数据表，评价文本会提交给已配置的模型服务。'}}</p>
        <dl class="run-summary"><div><dt>数据源</dt><dd>{{database}}.{{settings.source.table}}</dd></div><div><dt>源订单</dt><dd>{{plan ? number(plan.totalRows)+' 笔' : '—'}}</dd></div><div><dt>金额条件通过</dt><dd>{{plan ? number(plan.candidateRows)+' 笔' : '—'}}</dd></div><div><dt>输出 token 预算</dt><dd>{{number(settings.budgetTokens)}}</dd></div></dl>
        <dl v-if="runMode !== 'compare'" class="run-summary"><div><dt>计划顺序</dt><dd>{{executionOrder === 'sql_first' ? '普通条件先' : executionOrder === 'semantic_first' ? '语义条件先' : '尚未确定，按全表保守估算'}}</dd></div><div><dt>模型最多读取</dt><dd>{{modelReadUpper == null ? '—' : number(modelReadUpper)+' 笔评价'}}</dd></div></dl>
        <p v-if="runMode !== 'compare'" class="field-help">语义先最多读取源表订单；普通条件先最多读取金额条件通过的订单。缓存与空值可能减少实际提交量。执行时数据与计划可能变化，此范围是当前预览。</p>
        </template>
        <dl v-if="runMode === 'compare'" class="run-summary comparison-budget"><div><dt>运行次数</dt><dd>3 次冷跑 + 1 次缓存复查</dd></div><div><dt>请求硬上限</dt><dd>{{number(compareCalls)}} 批</dd></div><div><dt>提交行数硬上限</dt><dd>{{number(compareRows)}} 行</dd></div><div><dt>四轮输出预算合计</dt><dd>{{number(compareEstimate?.maxOutputTokens ?? 4 * settings.budgetTokens)}} tokens</dd></div></dl>
        <p v-if="runMode === 'compare'" class="field-help">{{compareEstimate?.description || '每轮最多提交 16 行、请求 16 批，四轮合计最多 64 行、64 批。输出预算不包含输入 tokens，不能换算为总费用上限。'}}</p>
        <p v-if="runMode === 'compare'" class="field-help">静态小样本对照会逐轮核对前后数据，检测变化立即停止；这不是快照保证，并发写入时请勿作等价性能结论。</p>
        <p v-if="runMode === 'compare' && compareEstimate?.available === false" class="inline-status"><CircleAlert/>当前对照仅支持最多 {{compareEstimate.maxSourceRows}} 条源记录。请在配置条件中选择小样本表。</p>
        <p v-if="!connected" class="inline-status"><CircleAlert/>请先连接 SenseDB，再运行实例研判。<button class="text-button" @click="emit('refresh')">重试连接</button></p>
        <p v-if="error" class="inline-status" role="alert"><CircleAlert/>{{error}}</p>
        <div v-if="failure" class="failure-detail"><code>{{failure.diagnostic?.code || ('HTTP '+(failure.status ?? '—'))}}</code>
          <span v-if="failure.stats">已提交 {{failure.stats.providerCalls}} 批，已扣输出预算 {{failure.stats.chargedOutputTokens}} tokens。</span>
          <button class="text-button" @click="runDialog.close(); openSettings()">调整研判条件</button></div>
        <p v-if="notice" class="inline-status ok" role="status"><Check/>{{notice}}</p>
        <p v-if="sameSource && shopNote" class="field-help">{{shopNote}}</p>
        <div v-if="connected && sameSource" class="import-box"><span>从 shop-miniob.sql 补齐 6 张表的数据，共 480 笔订单。</span><button class="button" :disabled="!!pending" @click="importSample"><Database :size="14"/>载入教学样例</button></div>
      </div>
      <div class="modal-footer"><button class="button" :disabled="modelBusy" @click="runDialog.close()">取消</button>
        <button v-if="connected && includeOrder && !plan && (!needsSample || error)" class="button case-primary" :disabled="!!pending" @click="request('plan')"><LoaderCircle v-if="pending" :size="14" class="spin"/> {{ pending==='sample' ? '载入中' : pending==='plan' ? '读取计划中' : '读取执行计划' }}</button>
        <button v-else class="button case-primary" :disabled="!connected || !!pending || (includeOrder && !plan) || (needsSample && !notice) || (runMode === 'compare' && compareEstimate?.available === false)" @click="confirmRun"><Play :size="14"/> {{modelBusy ? (comparisonBusy ? '正在执行四组对照…' : '正在执行…') : runMode === 'compare' ? '确认四组对照并调用模型' : '确认运行' }}</button></div>
    </dialog>
    <dialog ref="orderDialog" class="case-dialog" aria-labelledby="order-title"><template v-if="selectedOrder">
      <div class="modal-title"><span class="modal-symbol"><MessageSquareText/></span><h2 id="order-title">订单证据</h2><button class="icon-button" aria-label="关闭订单证据" @click="orderDialog.close()"><X :size="18"/></button></div>
      <div class="modal-body"><span class="source-badge"><i/>{{sourceLabel}}</span><dl class="run-summary"><div><dt>订单号</dt><dd>{{selectedOrder.id}}</dd></div><div><dt>城市</dt><dd>{{cityName(selectedOrder.city)}}</dd></div><div><dt>订单金额</dt><dd>¥{{currency(selectedOrder.amountCents)}}</dd></div></dl><h3>评价原文</h3><blockquote>{{selectedOrder.comment}}</blockquote></div>
    </template></dialog>
  </div>
</template>

<style scoped>
.config-dialog { width: min(600px, calc(100vw - 24px)); }
.config-dialog form { display:flex; flex-direction:column; max-height:89dvh; }
.config-dialog .modal-body { overflow:auto; }
.config-dialog .modal-title, .config-dialog .modal-footer { flex-shrink:0; }
.rule-editor, .rule-item { display:grid; gap:14px; min-width:0; margin:0; border:0; padding:0; }
.rule-item { border-top:1px solid var(--line); padding-top:14px; }
.rule-item summary, .field-output p { font-size:13px; color:var(--muted); }
.rule-item summary { cursor:pointer; margin-bottom:8px; }
.rule-summary { display:flex; align-items:center; justify-content:space-between; gap:12px; }
.field-line { display:grid; grid-template-columns:minmax(0,1fr) auto; align-items:center; gap:5px 12px; }
.field-line label { grid-column:1 / -1; }
.field-line .text-button { align-self:stretch; }
.rule-summary { margin-top:12px; }
.rule-summary code { font-size:12px; color:var(--dark-muted); overflow-wrap:anywhere; }
.single-run { flex:none; color:var(--brand-bright); border:1px solid var(--dark-line); border-radius:6px; background:var(--dark-control); padding:6px; font-size:12px; }
.config-dialog .order-option { display:flex; flex-direction:row; align-items:center; gap:8px; }
.config-dialog .order-option input { width:16px; height:16px; margin:0; }
.field-output { margin:14px 0; font-size:13px; }
.field-output pre, .field-output p { padding:12px 16px; margin:0; overflow-wrap:anywhere; white-space:pre-wrap; }
.field-output pre { color:var(--link); background:var(--surface-muted); line-height:1.65; }
.field-output :deep(.grid-scroll) { max-height:330px; overflow:auto; }
.field-name { font-size:14px; margin:16px 0; }
.rule-copy { padding: 22px 26px; }
.rule-banner h2 { max-width: 48ch; font-size: clamp(16px, 1.4vw, 21px); margin-top: 9px; }
.result-awaiting { padding: 18px 22px; min-height: 100px; }
.result-awaiting .button { margin: 12px 14px 0 0; }
.sql-help { padding: 12px 18px; font-size: 13px; line-height: 1.8; color: var(--muted); }
.sql-help p { margin: 0; }
.sql-help code { color: var(--link); overflow-wrap: anywhere; }
.sql-preview { font-size: 13px; line-height: 1.75; max-height: 360px; }
.syntax-line code { min-width: 0; white-space: pre-wrap; overflow-wrap: anywhere; }
@media (max-width: 570px) {
  .rule-copy, .result-awaiting, .sql-help { padding: 14px; }
  .result-awaiting { grid-template-columns: 1fr; }
  .awaiting-icon { display: none; }
  .sql-panel .surface-heading { flex-wrap: wrap; }
}

.predicate-catalog{display:grid;gap:10px;padding-bottom:14px;border-bottom:1px solid var(--line)}.catalog-rule{margin:0;font-size:12px;line-height:1.8;color:var(--muted);background:var(--surface-muted);border-radius:6px;padding:10px}.catalog-examples{border-left:2px solid var(--line);padding-left:9px}.catalog-examples p{margin:4px 0;font-size:11px;line-height:1.7;color:var(--muted)}.catalog-examples strong{font-weight:550;color:var(--muted)}.catalog-actions{display:flex;gap:18px;flex-wrap:wrap}.catalog-error{color:var(--danger)}.definition-editor{display:grid;gap:10px;border:1px solid var(--line);padding:12px;border-radius:8px;background:var(--surface-muted)}.catalog-drafts summary{font-size:11px;color:var(--link);cursor:pointer}.catalog-drafts article{margin:10px 0;padding:11px;background:var(--surface-muted);border-radius:7px}.catalog-drafts strong{font-size:12px}.catalog-drafts p{font-size:11px;line-height:1.7;overflow-wrap:anywhere}.comparison-budget{border:1px solid var(--line);background:var(--surface-muted)}.rule-meta span{overflow-wrap:anywhere}
</style>
