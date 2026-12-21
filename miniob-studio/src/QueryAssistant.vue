<script setup>
import { nextTick, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { ArrowUp, ChevronDown, Database, MessageSquare, RefreshCw, RotateCcw, Square, Terminal, Trash2 } from 'lucide-vue-next'
import AssistantResult from './AssistantResult.vue'
import AssistantMarkdown from './AssistantMarkdown.vue'
import { DATACHAT_LIMITS } from '../shared/datachat-limits.js'

const props = defineProps({
  database: { type: String, required: true },
  databases: { type: Array, required: true },
  active: Boolean,
})
const emit = defineEmits(['select-database', 'open-sql', 'export'])
const question = ref('')
const turns = ref([])
const pending = ref(false)
const input = ref(null)
const latest = ref(null)
const historyNotice = ref('')
let request
let nextTurnId = 0
let sessionId = ''
let historyQueue = Promise.resolve()

watch([() => props.active, input], ([active, textarea]) => {
  if (active) textarea?.focus()
}, { flush: 'post' })
onBeforeUnmount(() => request?.abort())

function sessionStorageKey(database) {
  return 'miniob-datachat-session:' + database
}

function getSessionId() {
  try {
    let value = localStorage.getItem(sessionStorageKey(props.database))
    if (!value || !/^[A-Za-z0-9_-]{8,80}$/.test(value)) {
      value = globalThis.crypto?.randomUUID?.() ||
        `session-${Date.now().toString(36)}-${Math.random().toString(36).slice(2)}`
      localStorage.setItem(sessionStorageKey(props.database), value)
    }
    return value
  } catch {
    return `session-${Date.now().toString(36)}-${Math.random().toString(36).slice(2)}`
  }
}

function visibleQueries(answer) {
  return (answer.queries ?? []).filter(query => !query.result?.error)
}

function persistableQuery(query) {
  const result = query.result
  return {
    sql: query.sql ?? '',
    purpose: query.purpose || query.chart?.title,
    chart: query.chart ?? null,
    result: result ? {
      columns: Array.isArray(result.columns) ? result.columns : [],
      rows: [],
      rowCount: Number.isInteger(result.rowCount) ? result.rowCount : (result.rows?.length ?? 0),
      truncated: Boolean(result.truncated),
      error: result.error,
      duration: result.duration,
      restored: true,
    } : null,
  }
}

function persistableTurns() {
  return turns.value.slice(-20).map(turn => ({
    question: turn.question,
    answer: turn.answer ? {
      message: turn.answer.message ?? '',
      analysisError: turn.answer.analysisError,
      queries: (turn.answer.queries ?? []).map(persistableQuery),
    } : undefined,
    error: turn.error,
    cancelled: turn.cancelled,
  }))
}

function queueHistory(operation) {
  const run = historyQueue.then(operation, operation)
  historyQueue = run.catch(() => {})
  return run
}

function persistHistory() {
  if (!sessionId) return Promise.resolve()
  const database = props.database
  const session = sessionId
  const turns = persistableTurns()
  return queueHistory(async () => {
    try {
      const response = await fetch('/api/datachat/history/save', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ database, session, turns }),
      })
      if (!response.ok) throw new Error((await response.json()).error || '保存失败')
      historyNotice.value = ''
    } catch {
      historyNotice.value = '对话已显示，但未能写入本地持久化存储'
    }
  })
}

async function restoreHistory() {
  const response = await fetch(
    `/api/datachat/history?database=${encodeURIComponent(props.database)}&session=${encodeURIComponent(sessionId)}`,
  )
  if (!response.ok) throw new Error('加载历史失败')
  const data = await response.json()
  if (turns.value.length || pending.value) return
  turns.value = (Array.isArray(data.turns) ? data.turns : []).map((turn, index) => ({
    ...turn,
    id: index + 1,
  }))
  nextTurnId = turns.value.length
  if (turns.value.length) historyNotice.value = `已恢复 ${turns.value.length} 条对话`
}

async function clearHistory() {
  if (pending.value || !turns.value.length || !window.confirm('清空当前数据库已保存的 DataChat 对话？')) return
  const database = props.database
  const session = sessionId
  try {
    await queueHistory(async () => {
      const response = await fetch('/api/datachat/history/clear', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ database, session }),
      })
      if (!response.ok) throw new Error('清空失败')
    })
    turns.value = []
    nextTurnId = 0
    historyNotice.value = '已清空当前数据库的持久化对话'
  } catch {
    historyNotice.value = '无法清空持久化对话，请稍后重试'
  }
}

onMounted(async () => {
  sessionId = getSessionId()
  try {
    await restoreHistory()
  } catch {
    historyNotice.value = '无法加载已保存的对话'
  }
})

async function ask() {
  const text = question.value.trim()
  if (!text || pending.value) return
  pending.value = true
  question.value = ''
  const history = turns.value.filter(turn => turn.answer).slice(-DATACHAT_LIMITS.history_turns).map(({ question, answer }) => {
    const queries = answer.queries?.slice(-DATACHAT_LIMITS.history_queries_per_turn).map(query => ({
      sql: query.sql,
      chart: query.chart ?? null,
      rowCount: query.result?.rowCount ?? query.result?.rows?.length ?? 0,
      resultTruncated: Boolean(query.result?.truncated),
      error: Boolean(query.result?.error),
    })) ?? []
    return { question, sql: queries.at(-1)?.sql ?? null, message: answer.message ?? '', queries }
  })
  turns.value.push({ id: ++nextTurnId, question: text })
  const turn = turns.value.at(-1)
  if (turns.value.length > 20) turns.value.shift()
  request = new AbortController()
  await nextTick()
  latest.value?.scrollIntoView({ block: 'nearest' })
  try {
    const response = await fetch('/api/ask', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ database: props.database, question: text, history }),
      signal: request.signal,
    })
    const data = await response.json()
    if (!response.ok) throw new Error(data.error || 'DataChat 请求失败。')
    turn.answer = data
  } catch (error) {
    if (error.name === 'AbortError') {
      turn.cancelled = true
      if (!question.value) question.value = text
    } else {
      turn.error = error.message
      if (!question.value) question.value = text
    }
  } finally {
    pending.value = false
    request = undefined
    void persistHistory()
  }
}

function stop() {
  request?.abort()
}

function retry(turn) {
  question.value = turn.question
  nextTick(() => input.value?.focus())
}
</script>

<template>
  <section class="assistant" aria-label="DataChat">
    <div class="assistant-context">
      <label class="assistant-database">
        <Database :size="15" aria-hidden="true" />
        <span>数据库</span>
        <select :value="database" @change="emit('select-database', $event.target.value)">
          <option v-if="!databases.includes(database)" :value="database">{{ database }}</option>
          <option v-for="name in databases" :key="name" :value="name">{{ name }}</option>
        </select>
        <ChevronDown :size="14" class="assistant-database-chevron" aria-hidden="true" />
      </label>
      <div class="assistant-context-actions">
        <span v-if="historyNotice" class="assistant-history-note" role="status">{{ historyNotice }}</span>
        <span class="assistant-provider"><MessageSquare :size="15" aria-hidden="true" /> DeepSeek</span>
        <button v-if="turns.length" class="quiet-button assistant-clear" type="button" :disabled="pending" @click="clearHistory">
          <Trash2 :size="14" aria-hidden="true" /> 清空对话
        </button>
      </div>
    </div>

    <div class="assistant-transcript" tabindex="0" aria-label="DataChat 对话记录">
      <div v-if="!turns.length" class="assistant-intro">
        <div class="assistant-intro-icon"><Terminal :size="24" aria-hidden="true" /></div>
        <h2>你想查询什么？</h2>
        <p>直接提问，DataChat 会根据问题和数据选择合适的图表与统计字段。</p>
      </div>
      <article v-for="turn in turns" :key="turn.id" class="assistant-turn">
        <p class="assistant-question">{{ turn.question }}</p>
        <div v-if="turn.answer" class="assistant-response" aria-live="polite">
          <AssistantMarkdown v-if="turn.answer.message" :text="turn.answer.message" />
          <AssistantResult v-for="(query, index) in visibleQueries(turn.answer)" :key="index" :answer="query"
            @open-sql="sql => emit('open-sql', sql || query.sql, database)"
            @export="emit('export', query.result)" />
          <p v-if="!turn.answer.message && !turn.answer.analysisError && !visibleQueries(turn.answer).length" class="assistant-error" role="alert">本轮未得到查询结果，请重试。</p>
          <p v-if="turn.answer.analysisError" class="assistant-error" role="alert">分析未完成。{{ turn.answer.analysisError }}</p>
        </div>
        <div v-else-if="turn.error" class="assistant-error" role="alert">
          <span>{{ turn.error }}</span>
          <button class="quiet-button" type="button" @click="retry(turn)"><RotateCcw :size="14" /> 重试</button>
        </div>
        <p v-else-if="turn.cancelled" class="assistant-cancelled" role="status">已停止本次分析，问题已放回输入框。</p>
        <p v-else class="assistant-pending" role="status"><RefreshCw :size="15" class="spin" /> 正在查询并分析数据…</p>
      </article>
      <div ref="latest"></div>
    </div>

    <form class="assistant-composer" @submit.prevent="ask">
      <div class="assistant-input">
        <textarea ref="input" v-model="question" name="question" rows="2" maxlength="2000"
          :aria-label="'向 ' + database + ' 提问'" placeholder="输入问题或继续追问"
          @keydown.ctrl.enter.prevent="ask" @keydown.meta.enter.prevent="ask"></textarea>
        <div class="assistant-input-actions">
          <kbd>Ctrl / ⌘ + Enter</kbd>
          <button v-if="pending" class="button assistant-stop" type="button" @click="stop"><Square :size="13" fill="currentColor" /> 停止</button>
          <button v-else class="button run-button" type="submit" :disabled="!question.trim()"><ArrowUp :size="15" aria-hidden="true" /> 发送</button>
        </div>
      </div>
    </form>
  </section>
</template>

<style scoped>
.assistant {
  --chat-gutter: clamp(12px, 3vw, 32px);
  flex: 1;
  min-width: 0;
  display: flex;
  flex-direction: column;
  background: var(--surface-raised);
}
.assistant-context {
  min-height: 54px;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 8px var(--chat-gutter);
  background: var(--surface);
  border-bottom: 1px solid var(--line);
  font-size: 13px;
}
.assistant-database, .assistant-provider { display: inline-flex; align-items: center; gap: 7px; min-width: 0; }
.assistant-context-actions { display: flex; align-items: center; justify-content: flex-end; flex-wrap: wrap; gap: 9px; min-width: 0; }
.assistant-history-note { color: var(--muted); font-size: 11px; }
.assistant-clear { min-height: 28px; padding: 3px 7px; color: var(--muted); font-size: 12px; }
.assistant-database { position: relative; color: var(--link); font-weight: 650; }
.assistant-database > span, .assistant-database > svg { flex: 0 0 auto; }
.assistant-database select {
  appearance: none;
  min-width: 0;
  max-width: min(38vw, 220px);
  padding: 6px 27px 6px 9px;
  border: 1px solid var(--line);
  border-radius: 6px;
  background: var(--surface-muted);
  color: inherit;
  font: 13px var(--mono);
  text-overflow: ellipsis;
}
.assistant-database-chevron { position: absolute; right: 8px; pointer-events: none; }
.assistant-database select:focus-visible { outline: 2px solid var(--focus); outline-offset: 2px; }
.assistant-provider { color: var(--muted); }
.assistant-transcript {
  flex: 1;
  min-height: 200px;
  max-height: max(200px, calc(100dvh - 395px));
  overflow: auto;
  padding: 20px var(--chat-gutter) 8px;
}
.assistant-intro { padding: clamp(25px, 6vh, 64px) 0; }
.assistant-intro-icon {
  display: grid;
  place-items: center;
  width: 48px;
  height: 48px;
  margin: 0 0 12px;
  border: 1px solid var(--line);
  border-radius: 12px;
  background: var(--brand-soft);
  color: var(--brand);
}
.assistant-intro h2 { font-size: clamp(20px, 2.4vw, 29px); font-weight: 700; }
.assistant-intro p { color: var(--muted); font-size: 13px; margin-top: 8px; line-height: 1.5; }
.assistant-turn { margin-bottom: 22px; min-width: 0; }
.assistant-question {
  margin: 0 0 10px auto;
  width: fit-content;
  max-width: min(88%, 64ch);
  padding: 8px 13px;
  background: var(--link-soft);
  color: var(--navy);
  border-radius: 12px 12px 3px 12px;
  line-height: 1.55;
  white-space: pre-wrap;
  overflow-wrap: anywhere;
}
.assistant-error, .assistant-pending, .assistant-cancelled { font-size: 14px; overflow-wrap: anywhere; }
.assistant-response { display: grid; grid-template-columns: minmax(0, 1fr); gap: 14px; }
.assistant-error { display: flex; align-items: center; flex-wrap: wrap; gap: 9px; color: var(--danger); }
.assistant-error .quiet-button { color: var(--danger); }
.assistant-cancelled { color: var(--muted); }
.assistant-pending { display: flex; align-items: center; gap: 8px; color: var(--muted); }
.assistant-composer { padding: 8px var(--chat-gutter) 15px; }
.assistant-input {
  display: grid;
  grid-template-columns: minmax(0, 1fr);
  padding: 5px 8px 8px;
  border: 1px solid var(--line);
  border-radius: 12px;
  background: var(--surface);
}
.assistant-input:focus-within { border-color: var(--focus); }
.assistant-input textarea {
  width: 100%;
  min-width: 0;
  min-height: 62px;
  max-height: 180px;
  resize: vertical;
  padding: 8px 8px 4px;
  border: 0;
  border-radius: 6px;
  background: var(--surface);
  color: var(--navy);
  font-family: inherit;
  font-size: 15px;
  line-height: 1.5;
}
.assistant-input textarea:focus-visible { outline: 2px solid var(--focus); outline-offset: -2px; }
.assistant-input-actions { display: flex; justify-content: flex-end; align-items: center; gap: 12px; margin-top: 4px; }
.assistant-input-actions button { min-height: 36px; }
.assistant-input-actions .assistant-stop { color: var(--danger); border-color: color-mix(in srgb, var(--danger) 35%, var(--line)); }
.assistant-input-actions kbd { padding-left: 8px; }
@media (max-width: 680px) {
  .assistant-transcript { min-height: 150px; max-height: none; overflow: visible; }
  .assistant-input-actions kbd { display: none; }
}
</style>
