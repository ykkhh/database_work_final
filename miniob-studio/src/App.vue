<script setup>
import { computed, defineAsyncComponent, nextTick, onMounted, ref } from 'vue'
import {
  Braces, ChevronDown, ChevronRight, CircleAlert, Database, Download, Eraser, FileCode2,
  History, Menu, MessageSquare, Pencil, Play, Plus, RefreshCw, Search, Table2, Terminal, Trash2, X,
  Layers3, Network, PanelLeft, ScanLine, DatabaseZap, Server,
} from 'lucide-vue-next'
import RelationshipDiagram from './RelationshipDiagram.vue'
import TableTools from './TableTools.vue'
import CreateDatabase from './CreateDatabase.vue'
import CreateTable from './CreateTable.vue'
import QueryResult from './QueryResult.vue'
import SemanticWorkbench from './SemanticWorkbench.vue'
import WorkspaceLoadState from './WorkspaceLoadState.vue'
import { splitSqlScript } from '../server/sql-script.js'

const workspaceView = loader => defineAsyncComponent({
  loader, loadingComponent: WorkspaceLoadState, errorComponent: WorkspaceLoadState,
})
const QueryAssistant = workspaceView(() => import('./QueryAssistant.vue'))
const SqlEditor = workspaceView(() => import('./SqlEditor.vue'))

const tabs = ref([{ id: 1, title: '查询 1', kind: 'sql', database: 'sys', sql: 'SHOW TABLES;' }])
const activeId = ref(1)
const view = ref('semantic')
const showExplorer = ref(true)
const editor = ref(null)
const createTable = ref(null)
const createDatabase = ref(null)
const tableTools = ref(null)
const relationships = ref(null)
const contextMenu = ref(null)
const contextPanel = ref(null)
const deleteDialog = ref(null)
const deleteTarget = ref(null)
const deletePending = ref(false)
const deleteError = ref('')
const actionNotice = ref('')
let contextTrigger
const selectedDatabase = ref('sys')
const catalog = ref({ endpoint: '', database: 'sys', databases: ['sys'], tables: [] })
const status = ref('loading')
const catalogError = ref('')
const semanticRefreshEpoch = ref(0)
const search = ref('')
const expanded = ref(true)
const explorerOpen = ref(false)
const resultMode = ref('result')
const history = ref([])
let nextId = 2
let queryNumber = 2

const active = computed(() => tabs.value.find(tab => tab.id === activeId.value))
const assistantTabs = computed(() => tabs.value.filter(tab => tab.kind === 'assistant'))
const switchingDatabase = computed(() => selectedDatabase.value !== catalog.value.database)
const filteredTables = computed(() => catalog.value.tables.filter(name =>
  name.toLowerCase().includes(search.value.trim().toLowerCase())))
const connectionLabel = computed(() => ({
  loading: '连接中', ready: '已连接', offline: '未连接',
})[status.value])
const report = computed(() => {
  if (active.value.kind === 'sql') return active.value.result
  if (active.value.kind === 'table') return active.value[active.value.mode]
})
const scriptSummary = computed(() => {
  const data = report.value
  if (!data?.results) return null
  const completed = data.results.filter(item => !item.error).length
  return `${completed} / ${data.total} 条成功${completed === data.total ? '' : '，脚本已停止'}`
})
const identifier = /^[A-Za-z_][A-Za-z0-9_]*$/

function currentCatalog(database) {
  return status.value === 'ready' && !switchingDatabase.value && database === catalog.value.database
}

function protectedDatabase(kind, name) {
  return kind === 'database' && name === 'sys'
}

async function openObjectMenu(event, kind, name, database = name) {
  if (!currentCatalog(database)) return
  contextTrigger = event.currentTarget
  const bounds = contextTrigger.getBoundingClientRect()
  const position = event.type === 'keydown' || (!event.clientX && !event.clientY)
    ? { x: bounds.left + 10, y: bounds.bottom }
    : { x: event.clientX, y: event.clientY }
  contextMenu.value = {
    kind, name, database, protected: protectedDatabase(kind, name),
    ...position,
  }
  const menu = contextMenu.value
  await nextTick()
  if (contextMenu.value !== menu || !contextPanel.value) return
  const panel = contextPanel.value
  menu.x = Math.max(4, Math.min(position.x, window.innerWidth - panel.offsetWidth - 4))
  menu.y = Math.max(4, Math.min(position.y, window.innerHeight - panel.offsetHeight - 4))
  const firstAction = panel.querySelector('button:not(:disabled)') || panel
  firstAction.focus({ preventScroll: true })
}

function closeObjectMenu() {
  contextMenu.value = null
  contextTrigger?.focus()
}

function openTableDesign() {
  const target = contextMenu.value
  if (target?.kind !== 'table' || !currentCatalog(target.database)) return
  closeObjectMenu()
  tableTools.value.open(target.name, target.database)
}

async function askDelete(action) {
  const target = contextMenu.value
  if (!target || target.protected || !currentCatalog(target.database)) return
  deleteTarget.value = { ...target, action }
  contextMenu.value = null
  deleteError.value = ''
  actionNotice.value = ''
  await nextTick()
  deleteDialog.value.showModal()
}

function invalidateResults(database, sourceTab) {
  if (catalog.value.database === database) semanticRefreshEpoch.value++
  for (const tab of tabs.value) {
    // Keep the editor text. A result may include statements from several databases.
    if (tab === sourceTab || tab.kind !== 'sql') continue
    if (tab.database === database || tab.result?.results?.some(item => item.database === database)) {
      tab.result = undefined
    }
  }
}

function invalidateDatabase(database, sourceTab) {
  invalidateResults(database, sourceTab)
  // Discard the old schema immediately, including when catalog refresh fails.
  if (catalog.value.database === database) catalog.value.tables = []
  for (const tab of tabs.value.filter(tab => tab.database === database && tab.kind !== 'sql')) closeTab(tab.id)
}

async function deleteObject() {
  const target = deleteTarget.value
  if (!target || deletePending.value) return
  deletePending.value = true
  deleteError.value = ''
  try {
    if (protectedDatabase(target.kind, target.name)) throw new Error('系统库 sys 不能清空或删除。')
    if (!currentCatalog(target.database)) throw new Error('当前数据库已切换，请关闭对话框并重新选择对象。')
    if (!identifier.test(target.name)) throw new Error('此对象名无法用于 SenseDB 删除语句。')
    const database = target.kind === 'database'
    const clearing = target.action === 'clear'
    if (clearing && !database) {
      const description = await api('query', `DESC ${target.name} FULL;`, target.database)
      if (description.rows[0]?.[6] !== 'TABLE') throw new Error('清空操作仅适用于数据表。')
      if (!currentCatalog(target.database)) throw new Error('当前数据库已切换，未执行清空。')
      await api('query', `DELETE FROM ${target.name};`, target.database)
      await refreshTable(target.name, target.database)
      actionNotice.value = `已清空表 ${target.database}.${target.name}`
      deleteDialog.value.close()
      return
    }
    const sql = clearing ? 'CLEAR DATABASE;' :
      database ? `DROP DATABASE \`${target.name}\`;` : `DROP TABLE ${target.name};`
    await api('query', sql, database && !clearing ? 'sys' : target.database)

    if (database) invalidateDatabase(target.database)
    else {
      invalidateResults(target.database)
      if (catalog.value.database === target.database) catalog.value.tables = catalog.value.tables.filter(name => name !== target.name)
      const removed = tabs.value.find(tab => tab.kind === 'table' && tab.database === target.database && tab.title === target.name)
      if (removed) closeTab(removed.id)
    }
    const nextDatabase = database && !clearing && selectedDatabase.value === target.name ? 'sys' : selectedDatabase.value
    await refreshCatalog(nextDatabase)
    actionNotice.value = clearing ? `已清空数据库 ${target.name}` : `已删除${database ? '数据库' : '表'} ${target.name}`
    deleteDialog.value.close()
  } catch (error) {
    deleteError.value = error.message
  } finally {
    deletePending.value = false
  }
}

async function api(path, sql, database) {
  const options = sql === undefined ? undefined : {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ sql, database }),
  }
  const response = await fetch('/api/' + path, options)
  const data = await response.json()
  if (!response.ok) {
    throw Object.assign(new Error(data.error), { endpoint: data.endpoint, diagnostic: data.diagnostic })
  }
  return data
}

let catalogRequest = 0
async function refreshCatalog(database = selectedDatabase.value) {
  const request = ++catalogRequest
  if (database !== catalog.value.database) contextMenu.value = null
  selectedDatabase.value = database
  if (status.value !== 'ready') status.value = 'loading'
  catalogError.value = ''
  try {
    const data = await api('catalog?database=' + encodeURIComponent(database))
    if (request !== catalogRequest) return
    catalog.value = data
    status.value = 'ready'
  } catch (error) {
    if (request !== catalogRequest) return
    if (error.endpoint) catalog.value.endpoint = error.endpoint
    if (error.endpoint || status.value !== 'ready') status.value = 'offline'
    selectedDatabase.value = catalog.value.database
    catalogError.value = error.message
  }
}

async function addDatabase(name) {
  await api('query', `CREATE DATABASE \`${name}\`;`, 'sys')
  await refreshCatalog(name)
}

function selectQueryDatabase(database) {
  active.value.database = database
  active.value.result = undefined
  void refreshCatalog(database)
}

function switchTab(id) {
  view.value = 'tools'
  activeId.value = id
  resultMode.value = 'result'
}

function showSemantic() {
  view.value = 'semantic'
  explorerOpen.value = false
}

function showEditor() {
  const query = tabs.value.find(tab => tab.kind === 'sql')
  if (query) switchTab(query.id)
  else newQuery()
  explorerOpen.value = false
}

function newQuery(sql = '', database = catalog.value.database) {
  const id = nextId++
  tabs.value.push({ id, title: `查询 ${queryNumber++}`, kind: 'sql', database, sql })
  switchTab(id)
  explorerOpen.value = false
}

function openAssistant(database = active.value.database) {
  let tab = assistantTabs.value.find(item => item.database === database)
  if (!tab) {
    tab = { id: nextId++, title: `DataChat · ${database}`, kind: 'assistant', database }
    tabs.value.push(tab)
  }
  switchTab(tab.id)
  explorerOpen.value = false
}

function selectAssistantDatabase(database) {
  openAssistant(database)
  if (database !== selectedDatabase.value) void refreshCatalog(database)
}

function closeTab(id) {
  const index = tabs.value.findIndex(tab => tab.id === id)
  tabs.value.splice(index, 1)
  if (!tabs.value.length) newQuery()
  else if (activeId.value === id) switchTab(tabs.value[Math.max(0, index - 1)].id)
}

async function requestInto(tab, key, sql) {
  if (tab[key]?.pending) return
  tab[key] = { pending: true }
  const request = tab[key]
  const start = performance.now()
  const database = tab.database
  try {
    const data = await api('query', sql, database)
    if (key === 'result') {
      // The gateway returns normalized statements in a script, even when a later one fails.
      const executed = data.results ?? [{ sql: splitSqlScript(sql)[0].sql, database }]
      for (const item of executed) {
        if (!item.error && /^CLEAR\s+DATABASE\s*;?$/i.test(item.sql)) invalidateDatabase(item.database, tab)
      }
    }
    if (tab[key] !== request || !tabs.value.includes(tab)) return
    tab[key] = data
    if (key === 'result' && data.database !== database) {
      tab.database = data.database
      if (activeId.value === tab.id && !switchingDatabase.value) void refreshCatalog(data.database)
    } else if (status.value !== 'ready' || (key === 'result' && (data.results || !data.columns.length))) {
      void refreshCatalog()
    }
  } catch (error) {
    if (tab[key] !== request || !tabs.value.includes(tab)) return
    tab[key] = { error: error.message, diagnostic: error.diagnostic, sql, duration: Math.round(performance.now() - start) }
    if (error.endpoint) void refreshCatalog()
  }
  if (key === 'result') {
    const error = tab[key].error || tab[key].results?.find(item => item.error)?.error
    history.value.unshift({ id: nextId++, sql, database, at: new Date(), error })
    if (history.value.length > 50) history.value.pop()
  }
}

function runQuery() {
  const tab = active.value
  if (tab.kind !== 'sql') return
  const selection = editor.value?.selection?.()
  const sql = selection?.trim() ? selection : tab.sql
  if (!sql.trim()) return
  resultMode.value = 'result'
  void requestInto(tab, 'result', sql)
}

function browseTable(name) {
  const database = catalog.value.database
  let tab = tabs.value.find(item => item.kind === 'table' && item.database === database && item.title === name)
  if (!tab) {
    tabs.value.push({ id: nextId++, title: name, kind: 'table', database, mode: 'data' })
    tab = tabs.value.at(-1)
  }
  switchTab(tab.id)
  explorerOpen.value = false
  if (!tab[tab.mode] || tab[tab.mode].error) void loadTable(tab)
}

function loadTable(tab = active.value) {
  if (!identifier.test(tab.title)) {
    tab[tab.mode] = { error: '此对象名无法用于 SenseDB 查询。' }
    return
  }
  const sql = tab.mode === 'data' ? `SELECT * FROM ${tab.title} LIMIT 100;` : `DESC ${tab.title} FULL;`
  return requestInto(tab, tab.mode, sql)
}

async function refreshTable(name, database) {
  invalidateResults(database)
  const updates = []
  for (const tab of tabs.value.filter(t => t.kind === 'table' && t.title === name && t.database === database)) {
    tab.data = undefined
    tab.schema = undefined
    updates.push(loadTable(tab))
  }
  if (selectedDatabase.value === database) updates.push(refreshCatalog(database))
  await Promise.all(updates)
}

function openCreateTableFromMenu() {
  const target = contextMenu.value
  if (target?.kind !== 'database' || !currentCatalog(target.database)) return
  closeObjectMenu()
  createTable.value.open(target.name)
}

function showTableMode(mode) {
  const tab = active.value
  tab.mode = mode
  resultMode.value = 'result'
  if (!tab[mode] || tab[mode].error) void loadTable(tab)
}

function exportCsv(data, statementNumber) {
  if (!data?.columns?.length) return
  const encode = row => row.map(value => '"' + String(value ?? '').replaceAll('"', '""') + '"').join(',')
  const csv = [data.columns, ...data.rows].map(encode).join('\r\n')
  const url = URL.createObjectURL(new Blob(['\uFEFF', csv], { type: 'text/csv;charset=utf-8' }))
  const link = document.createElement('a')
  link.href = url
  const suffix = statementNumber ? '-' + statementNumber : ''
  link.download = active.value.title + suffix + '.csv'
  link.click()
  setTimeout(() => URL.revokeObjectURL(url), 1000)
}

onMounted(() => refreshCatalog())
</script>

<template>
  <div class="studio">
    <header class="topbar">
      <button class="icon-button mobile-menu" aria-label="显示或隐藏对象浏览器" :aria-expanded="explorerOpen" @click="explorerOpen = !explorerOpen">
        <Menu :size="19" />
      </button>
      <div class="brand">
        <span class="brand-mark"><Layers3 :size="22" :stroke-width="2.1" /></span>
        <span>SenseDB</span>
      </div>
      <span class="top-crumb"><PanelLeft :size="16"/> 工作空间 <ChevronRight :size="13"/> <b>{{ view === 'semantic' ? '语义分析' : active.kind === 'assistant' ? 'DataChat' : active.kind === 'table' ? '数据表' : 'SQL 编辑器' }}</b></span>
      <div class="top-connection" :title="catalog.endpoint">
        <span class="indicator" :class="status"></span>
        <span>{{ connectionLabel }}</span>
        <span v-if="catalog.endpoint" class="top-address">{{ catalog.endpoint }}</span>
      </div>
    </header>

    <div class="workbench">
      <aside class="explorer" :class="{ 'explorer-open': explorerOpen }" aria-label="对象浏览器">
        <nav class="side-navigation" aria-label="工作台导航">
          <div class="side-label">工作空间</div>
          <button :class="{ selected: view === 'semantic' }" @click="showSemantic"><ScanLine/>语义分析</button>
          <button :class="{ selected: view === 'tools' && active.kind === 'sql' }" @click="showEditor"><Terminal/>SQL 编辑器</button>
          <button :class="{ selected: view === 'tools' && active.kind === 'assistant' }" :disabled="status !== 'ready' || switchingDatabase" @click="openAssistant(catalog.database)"><MessageSquare/>DataChat</button>
          <button :disabled="status !== 'ready' || switchingDatabase" @click="relationships.open(catalog.database, catalog.tables)"><Network/>表关联图</button>
        </nav>
        <p v-if="actionNotice" class="tree-notice" role="status">{{ actionNotice }}</p>
        <div class="explorer-heading">
          <button class="side-label fold-label" :aria-expanded="showExplorer" @click="showExplorer = !showExplorer">对象浏览器 <ChevronDown :size="12" :class="{folded:!showExplorer}"/></button>
          <button class="icon-button" aria-label="刷新数据库对象" title="刷新数据库对象" @click="refreshCatalog()"><RefreshCw :size="14" /></button>
        </div>
        <div v-if="showExplorer" class="object-list">
        <label v-if="status === 'ready'" class="database-picker"
          @contextmenu.prevent="openObjectMenu($event, 'database', catalog.database)">
          <Database :size="16" />
          <select :value="selectedDatabase" aria-label="浏览数据库" @change="refreshCatalog($event.target.value)">
            <option v-if="switchingDatabase && !catalog.databases.includes(selectedDatabase)" :value="selectedDatabase">{{ selectedDatabase }}</option>
            <option v-for="database in catalog.databases" :key="database">{{ database }}</option>
          </select>
          <ChevronDown :size="14" class="select-chevron" />
        </label>
        <label class="search">
          <Search :size="15" />
          <input v-model="search" type="search" aria-label="筛选对象" placeholder="筛选表和视图">
        </label>
        <p v-if="status === 'ready' && catalogError" class="tree-notice" role="alert">{{ catalogError }}</p>
        <p v-if="switchingDatabase" class="tree-notice" role="status">正在读取数据库对象…</p>
        <div v-else-if="status === 'ready'" class="tree">
          <button class="tree-root" :aria-expanded="expanded" @click="expanded = !expanded"
            @contextmenu.prevent="openObjectMenu($event, 'database', catalog.database)"
            @keydown.shift.f10.prevent="openObjectMenu($event, 'database', catalog.database)">
            <ChevronDown v-if="expanded" :size="14" />
            <ChevronRight v-else :size="14" />
            <Database :size="16" class="tree-database" />
            <span>{{ catalog.database }}</span>
            <small>{{ catalog.tables.length }}{{ catalog.truncated ? '+' : '' }}</small>
          </button>
          <div v-if="expanded" class="tree-items">
            <button v-for="name in filteredTables" :key="name" class="tree-item"
              :class="{ selected: active.kind === 'table' && active.database === catalog.database && active.title === name }"
              :title="name" @click="browseTable(name)"
              @contextmenu.prevent="openObjectMenu($event, 'table', name, catalog.database)"
              @keydown.shift.f10.prevent="openObjectMenu($event, 'table', name, catalog.database)">
              <Table2 :size="15" /> <span>{{ name }}</span>
            </button>
            <p v-if="!filteredTables.length" class="tree-empty">{{ search ? '没有匹配的对象' : '数据库暂无表或视图' }}</p>
          </div>
        </div>
        <div v-else class="tree-notice">
          <p>{{ status === 'loading' ? '正在连接 SenseDB…' : '对象列表暂不可用' }}</p>
          <button v-if="status === 'offline'" class="quiet-button" @click="refreshCatalog()"><RefreshCw :size="14" /> 重试连接</button>
        </div>
        <div class="object-actions">
          <button :disabled="status !== 'ready'" @click="createDatabase.open()"><DatabaseZap :size="14"/> 新建数据库</button>
          <button :disabled="switchingDatabase" @click="createTable.open()"><Plus :size="14"/> 新建表</button>
        </div>
        </div>
        <div class="explorer-footer"><span class="engine-mark"><Server :size="18"/></span><div><strong>SenseDB Engine</strong><small>MySQL 协议</small></div><span class="indicator" :class="status"></span></div>
      </aside>

      <main class="workspace" :class="{ 'case-workspace':view === 'semantic' }">
        <SemanticWorkbench v-show="view === 'semantic'" :database="catalog.database" :connected="status === 'ready' && !switchingDatabase" :refresh-epoch="semanticRefreshEpoch" :tables="catalog.tables" @refresh="refreshCatalog()" @open-sql="newQuery" />
        <div v-show="view === 'tools'" class="tools-workspace">
        <div class="workspace-header">
          <div class="workspace-title"><h1>{{ active.kind === 'assistant' ? 'DataChat' : active.kind === 'table' ? active.title : 'SQL 编辑器' }}</h1></div>
          <div class="workspace-actions">
            <button class="button new-query" @click="newQuery()"><Plus :size="17" /> 新建查询</button>
          </div>
        </div>

        <section class="work-panel" aria-label="数据库工作区">
          <div class="tabs" aria-label="工作区标签">
            <div v-for="tab in tabs" :key="tab.id" class="tab" :class="{ current: tab.id === activeId }">
              <button class="tab-label" :title="tab.database + ' / ' + tab.title" :aria-pressed="tab.id === activeId" @click="switchTab(tab.id)">
                <FileCode2 v-if="tab.kind === 'sql'" :size="16" />
                <MessageSquare v-else-if="tab.kind === 'assistant'" :size="16" />
                <Table2 v-else :size="16" />
                <span>{{ tab.title }}</span>
              </button>
              <button class="icon-button close-tab" :aria-label="'关闭 ' + tab.title" @click="closeTab(tab.id)"><X :size="14" /></button>
            </div>
            <button class="icon-button add-tab" aria-label="新建查询标签" @click="newQuery()"><Plus :size="18" /></button>
          </div>

          <QueryAssistant v-for="tab in assistantTabs" v-show="activeId === tab.id" :key="tab.id"
            :database="tab.database" :databases="catalog.databases" :active="activeId === tab.id"
            @select-database="selectAssistantDatabase" @open-sql="newQuery" @export="exportCsv" />

          <template v-if="active.kind !== 'assistant'">
          <template v-if="active.kind === 'sql'">
            <div class="editor-tools">
              <div class="editor-context">
                <Braces :size="17" /> <span class="editor-label">SQL 编辑器</span>
                <select class="query-database" aria-label="查询数据库" :value="active.database" :disabled="report?.pending" @change="selectQueryDatabase($event.target.value)">
                  <option v-if="!catalog.databases.includes(active.database)">{{ active.database }}</option>
                  <option v-for="database in catalog.databases" :key="database">{{ database }}</option>
                </select>
              </div>
              <div class="run-tools">
                <kbd>Ctrl / ⌘ + Enter</kbd>
                <button class="button run-button" :disabled="!active.sql.trim() || report?.pending" @click="runQuery">
                  <Play :size="15" fill="currentColor" /> {{ report?.pending ? '执行中' : '执行 SQL' }}
                </button>
              </div>
            </div>
            <div class="sql-editor">
              <SqlEditor :key="active.id" ref="editor" v-model="active.sql" @run="runQuery" />
            </div>
          </template>
          <div v-else class="editor-tools table-tools">
            <div class="segmented" aria-label="表视图">
              <button :class="{ pressed: active.mode === 'data' }" :aria-pressed="active.mode === 'data'" @click="showTableMode('data')">数据</button>
              <button :class="{ pressed: active.mode === 'schema' }" :aria-pressed="active.mode === 'schema'" @click="showTableMode('schema')">表结构</button>
            </div>
            <div class="run-tools">
              <span class="subtle table-database" :title="active.database">{{ active.database }}</span>
              <button class="button" :disabled="report?.pending" @click="loadTable()"><RefreshCw :size="15" /> 刷新</button>
            </div>
          </div>

          <section class="results" aria-label="执行结果">
            <div class="result-tools">
              <div class="result-modes">
                <button :class="{ 'active-mode': resultMode === 'result' }" :aria-pressed="resultMode === 'result'" @click="resultMode = 'result'">
                  <Table2 :size="16" /> {{ active.kind === 'sql' ? '结果' : active.mode === 'data' ? '数据预览' : '字段' }}
                </button>
                <button :class="{ 'active-mode': resultMode === 'history' }" :aria-pressed="resultMode === 'history'" @click="resultMode = 'history'">
                  <History :size="16" /> 执行历史
                </button>
              </div>
              <button v-if="resultMode === 'result' && !report?.results" class="button export-button" :disabled="!report?.columns?.length" @click="exportCsv(report)"><Download :size="15" /> CSV</button>
            </div>

            <p v-if="resultMode === 'result' && report?.notice" class="script-notice" role="status">{{ report.notice }}</p>

            <template v-if="resultMode === 'history'">
              <div v-if="history.length" class="history-list">
                <button v-for="entry in history" :key="entry.id" class="history-entry" title="在新标签打开 SQL" @click="newQuery(entry.sql, entry.database)">
                  <span class="history-status" :class="{ failed: entry.error }">{{ entry.error ? '失败' : '成功' }}</span>
                  <code>{{ entry.sql }}</code>
                  <span class="history-time">{{ entry.at.toLocaleTimeString('zh-CN', { hour12: false }) }}</span>
                </button>
              </div>
              <div v-else class="empty"><div class="empty-icon"><History :size="24" /></div><strong>还没有执行记录</strong><p>运行 SQL 后可在这里重新打开历史查询。</p></div>
            </template>
            <div v-else-if="report?.pending" class="empty" role="status">
              <div class="empty-icon"><RefreshCw :size="24" class="spin" /></div><strong>正在向 SenseDB 查询</strong>
            </div>
            <ol v-else-if="report?.results" class="statement-list" aria-label="按执行顺序排列的语句结果">
              <li v-for="(item, index) in report.results" :key="index" class="statement-result">
                <div class="statement-heading">
                  <code :title="item.sql">{{ item.sql.split(/\s+/, 1)[0].toUpperCase() }}</code>
                  <span>第 {{ item.line }} 行</span>
                  <strong v-if="item.error" class="failed">失败</strong>
                  <span v-else-if="item.columns?.length">{{ item.rows.length }} 行{{ item.truncated ? '（已截断）' : '' }}</span>
                  <span v-else>{{ item.affectedRows > 0 ? `影响 ${item.affectedRows} 行` : '成功' }}</span>
                  <span v-if="item.duration !== undefined" class="timing">{{ item.duration }} ms</span>
                  <button v-if="item.columns?.length" class="button export-button" :aria-label="'导出第 ' + (index + 1) + ' 条结果'" @click="exportCsv(item, index + 1)">
                    <Download :size="15" /> CSV
                  </button>
                </div>
                <QueryResult :item="item" compact />
              </li>
            </ol>
            <QueryResult v-else-if="report" :item="report" />
            <div v-else-if="status === 'offline'" class="empty" role="alert">
              <div class="empty-icon failure"><CircleAlert :size="24" /></div>
              <strong>无法连接 SenseDB</strong><p>{{ catalogError }}</p>
              <button class="button" @click="refreshCatalog()"><RefreshCw :size="15" /> 重试连接</button>
            </div>
            <div v-else class="empty">
              <div class="empty-icon"><Table2 :size="25" /></div>
              <strong>等待查询结果</strong>
              <p>执行 SQL 或在左侧选择表，结果会显示在这里。</p>
            </div>
            <div class="result-footer" aria-live="polite">
              <span v-if="resultMode === 'history'">{{ history.length }} 条记录</span>
              <span v-else-if="scriptSummary">{{ scriptSummary }}</span>
              <span v-else-if="report?.columns?.length">{{ report.rows.length }} 行 <template v-if="report.truncated">（结果已截断）</template></span>
              <span v-else-if="report?.pending">执行中</span>
              <span v-else-if="report?.error">执行失败</span>
              <span v-else-if="report?.affectedRows > 0">影响 {{ report.affectedRows }} 行</span>
              <span v-else-if="report">执行成功</span>
              <span v-else>等待执行</span>
              <span v-if="resultMode === 'result' && report?.duration !== undefined" class="timing">{{ report.duration }} ms</span>
            </div>
          </section>
          </template>
        </section>
        </div>
      </main>
    </div>
    <Teleport to="body">
      <div v-if="contextMenu" class="context-layer" @click.self="closeObjectMenu" @contextmenu.self.prevent="closeObjectMenu" @keydown.esc.prevent.stop="closeObjectMenu">
        <div ref="contextPanel" class="object-menu" tabindex="-1" :style="{ left: contextMenu.x + 'px', top: contextMenu.y + 'px' }">
          <button v-if="contextMenu.kind === 'database'" type="button" @click="openCreateTableFromMenu"><Plus :size="16" /> 新建表</button>
          <button v-if="contextMenu.kind === 'table'" type="button" @click="openTableDesign"><Pencil :size="16" /> 设计表</button>
          <button class="danger-action" type="button" :disabled="contextMenu.protected" :title="contextMenu.protected ? '系统库 sys 受保护' : undefined" @click="askDelete('clear')"><Eraser :size="16" /> {{ contextMenu.kind === 'database' ? '清空数据库' : '清空表' }}</button>
          <button class="danger-action" type="button" :disabled="contextMenu.protected" :title="contextMenu.protected ? '系统库 sys 受保护' : undefined" @click="askDelete('drop')"><Trash2 :size="16" /> {{ contextMenu.kind === 'database' ? '删除数据库' : '删除表' }}</button>
        </div>
      </div>
    </Teleport>
    <dialog ref="deleteDialog" class="create-dialog database-dialog" aria-labelledby="delete-object-title" aria-describedby="delete-object-description" @close="contextTrigger?.focus()" @cancel="deletePending && $event.preventDefault()">
      <form v-if="deleteTarget" @submit.prevent="deleteObject">
        <div class="dialog-heading">
          <h2 id="delete-object-title">{{ deleteTarget.action === 'clear' ? '清空' : '删除' }}{{ deleteTarget.kind === 'database' ? '数据库' : '表' }}</h2>
        </div>
        <p v-if="deleteTarget.action === 'clear' && deleteTarget.kind === 'database'" id="delete-object-description" class="delete-description">
          将永久删除 <strong>{{ deleteTarget.name }}</strong> 内的所有表、视图和数据，保留数据库本身。
        </p>
        <p v-else-if="deleteTarget.action === 'clear'" id="delete-object-description" class="delete-description">
          将永久删除 <strong>{{ deleteTarget.database }}.{{ deleteTarget.name }}</strong> 的全部记录。表结构和索引将保留。
        </p>
        <p v-else id="delete-object-description" class="delete-description">
          将永久删除 <strong>{{ deleteTarget.kind === 'table' ? deleteTarget.database + '.' : '' }}{{ deleteTarget.name }}</strong>
          {{ deleteTarget.kind === 'database' ? '及其中的所有表和数据。' : '及其中的所有数据。' }}
        </p>
        <p v-if="deleteError" class="form-error" role="alert">{{ deleteError }}</p>
        <div class="dialog-actions database-actions">
          <button class="button" type="button" :disabled="deletePending" autofocus @click="deleteDialog.close()">取消</button>
          <button class="button delete-button" type="submit" :disabled="deletePending">
            {{ deleteTarget.action === 'clear' ? (deletePending ? '清空中' : '确认清空') : (deletePending ? '删除中' : '确认删除') }}
          </button>
        </div>
      </form>
    </dialog>
    <CreateDatabase ref="createDatabase" :create="addDatabase" />
    <RelationshipDiagram ref="relationships" :query="api" />
    <TableTools ref="tableTools" :query="api" @changed="refreshTable" />
    <CreateTable ref="createTable" :database="catalog.database" :query="api" @changed="refreshTable" @draft="newQuery" />
  </div>
</template>
