<script setup>
import { computed, defineAsyncComponent, ref } from 'vue'
import { ChevronDown, Download, FileCode2 } from 'lucide-vue-next'
import ContributionResult from './ContributionResult.vue'
import JoinAudit from './JoinAudit.vue'
import { describeResult } from '../shared/result-charts.js'

const ResultChart = defineAsyncComponent(() => import('./ResultChart.vue'))

const props = defineProps({ answer: { type: Object, required: true } })
const emit = defineEmits(['open-sql', 'export'])
const mode = ref(props.answer.chart ? 'chart' : null)
const result = computed(() => props.answer.result)
const purpose = computed(() => {
  const { purpose, chart, sql = '' } = props.answer
  if (purpose || chart?.title) return purpose || chart.title
  // Older turns only retained SQL and column names.
  const statement = sql.replace(/'[^']*'/g, ' ')
  const table = statement.match(/\bFROM\s+(\w+)/i)?.[1]
  const source = table ? table + ' 表' : '查询结果'
  if (/\bGROUP\s+BY\b/i.test(statement)) return '分组统计 ' + source + ' 数据'
  if (/\bCOUNT\s*\(/i.test(statement)) return '统计 ' + source + ' 中的数量'
  if (/\b(SUM|AVG|MIN|MAX)\s*\(/i.test(statement)) return '汇总 ' + source + ' 的指标'
  return table ? '查询 ' + source + ' 明细' : '查询数据'
})
const json = computed(() => JSON.stringify({ columns: result.value.columns, rows: result.value.rows }, null, 2))
const chart = computed(() => {
  if (!props.answer.chart || !result.value?.rows?.length) return null
  const schema = describeResult(result.value)
  return schema.types.includes(props.answer.chart.type) ? schema : null
})
function cacheAge(age) {
  return age < 1000 ? `${age} ms` : `${(age / 1000).toFixed(1)} 秒`
}
</script>

<template>
  <div class="assistant-answer">
    <JoinAudit v-if="answer.audit" :audit="answer.audit" :sql="answer.sql" @open-sql="sql => emit('open-sql', sql)" />
    <ContributionResult v-if="answer.comparison" :item="answer.comparison" />
    <p v-if="result?.restored && !result?.error" class="restored-note">
      历史记录已恢复回答摘要与 SQL；原始结果行未落盘。
    </p>
    <div v-if="result?.columns?.length && !result.error && !answer.audit && !result?.restored" class="answer-data">
      <div class="answer-result-tools">
        <div class="segmented" role="group" aria-label="结果格式">
          <button type="button" :class="{ pressed: mode === 'json' }" :aria-pressed="mode === 'json'" @click="mode = mode === 'json' ? null : 'json'">JSON</button>
          <button v-if="chart" type="button" :class="{ pressed: mode === 'chart' }" :aria-pressed="mode === 'chart'" @click="mode = mode === 'chart' ? null : 'chart'">图表</button>
        </div>
        <div class="answer-data-actions">
          <span>
            {{ result.rows.length }} 行{{ result.truncated ? '（已截断，仅展示部分结果）' : '' }}
            <template v-if="Number.isFinite(result.duration)"> · {{ result.cache?.hit ? '原执行 ' : '' }}{{ result.duration }} ms</template>
          </span>
          <span v-if="result.cache?.hit" class="cache-badge" :title="'结果来自内存 LRU，缓存年龄 ' + result.cache.ageMs + ' ms'">
            LRU 命中 · {{ cacheAge(result.cache.ageMs) }} 前
          </span>
          <span v-else-if="result.cache?.coalesced" class="cache-badge">并发查询已合并</span>
          <span v-else-if="result.cache && !result.cache.enabled" class="cache-badge muted">结果缓存关闭</span>
          <button class="button" type="button" @click="emit('export')"><Download :size="15" /> CSV</button>
        </div>
      </div>
      <pre v-if="mode === 'json'" class="answer-code" aria-label="JSON 结果" tabindex="0">{{ json }}</pre>
      <ResultChart v-else-if="mode === 'chart' && chart" :schema="chart" :row-count="result.rows.length"
        :truncated="result.truncated" :requested="answer.chart" />
    </div>
    <details v-if="answer.sql && !answer.audit" class="answer-sql">
      <summary>
        <FileCode2 :size="16" /><span>生成的 SQL</span>
        <span class="sql-purpose" :title="purpose">{{ purpose }}</span>
        <ChevronDown :size="15" />
      </summary>
      <div class="answer-sql-heading">
        <button class="button" type="button" @click="emit('open-sql')"><FileCode2 :size="15" /> 在编辑器打开</button>
      </div>
      <pre class="answer-code" aria-label="生成的 SQL" tabindex="0">{{ answer.sql }}</pre>
    </details>
  </div>
</template>

<style scoped>
.assistant-answer { display: grid; gap: 10px; min-width: 0; font-size: 14px; }
.restored-note { margin: 0; padding: 8px 11px; border: 1px solid var(--line); border-radius: 8px; color: var(--muted); background: var(--surface-muted); font-size: 12px; }
.answer-sql, .answer-data { min-width: 0; border: 1px solid var(--line); border-radius: 9px; background: var(--surface); }
.answer-sql-heading, .answer-result-tools, .answer-data-actions { display: flex; align-items: center; flex-wrap: wrap; gap: 8px; }
.answer-sql-heading, .answer-result-tools {
  justify-content: space-between;
  min-height: 41px;
  padding: 5px 9px;

  color: var(--muted);
  font-size: 13px;
}
.answer-sql > summary { display: flex; list-style: none; cursor: pointer; align-items: center; gap: 7px; padding: 9px 11px; color: var(--link); font-size: 13px; font-weight: 650; }
.answer-sql > summary::-webkit-details-marker { display: none; }
.answer-sql > summary svg, .answer-sql > summary span:first-of-type { flex: none; }
.sql-purpose { margin-left: auto; min-width: 0; text-align: right; color: var(--muted); font-size: 12px; font-weight: 400; overflow: hidden; white-space: nowrap; text-overflow: ellipsis; }
.answer-sql[open] .sql-purpose { white-space: normal; overflow-wrap: anywhere; }
.answer-sql[open] > summary { border-bottom: 1px solid var(--line); }
.answer-sql[open] > summary svg:last-child { transform: rotate(180deg); }
.answer-sql-heading { justify-content: flex-end; }
.answer-sql-heading button, .answer-data-actions button { min-height: 28px; padding: 3px 7px; font-size: 12px; }
.answer-code {
  max-height: 240px;
  overflow: auto;
  margin: 0;
  border-radius: 0 0 8px 8px;
  padding: 10px 12px;
  background: var(--surface-muted);
  color: var(--navy);
  font: 13px/1.55 var(--mono);
}
.answer-data > .answer-result-tools:not(:last-child), .answer-sql-heading { border-bottom: 1px solid var(--line); }
.answer-data-actions { justify-content: flex-end; }
.cache-badge { padding: 2px 7px; border-radius: 999px; background: var(--brand-soft); color: var(--brand); font-size: 11px; font-weight: 650; }
.cache-badge.muted { background: var(--surface-muted); color: var(--muted); font-weight: 500; }
</style>
