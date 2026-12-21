<script setup>
import { computed, ref, watch } from 'vue'
const props = defineProps({ database: String })
const emit = defineEmits(['answer'])
const tables = ref([])
const table = ref('')
const dimension = ref('')
const period = ref('')
const metric = ref('*')
const ranges = ref(['', '', '', ''])
const error = ref('')
const busy = ref(false)
const loaded = ref(false)
const opened = ref(false)
let generation = 0
const columns = computed(() => tables.value.find(item => item.table === table.value)?.columns || [])
const periods = computed(() => columns.value.filter(c => /int|date/i.test(c.type)))
const dimensions = computed(() => columns.value.filter(c => c.name !== period.value))
const metrics = computed(() => columns.value.filter(c => /int|float|double|decimal/i.test(c.type)))
const date = computed(() => /date/i.test(columns.value.find(c => c.name === period.value)?.type || ''))
const ready = computed(() => table.value && period.value && dimension.value && ranges.value.every(Boolean))
watch(table, () => { period.value = periods.value.find(c => /date/i.test(c.type))?.name || periods.value[0]?.name || ''; metric.value = '*' })
watch([period, table], () => { dimension.value = dimensions.value[0]?.name || ''; ranges.value = ['', '', '', ''] })
watch(() => props.database, () => {
  generation++; tables.value = []; table.value = ''; loaded.value = false; busy.value = false; error.value = ''
  if (opened.value) load()
})
async function load() {
  if (loaded.value || busy.value) return
  const active = generation
  busy.value = true
  error.value = ''
  try {
    const response = await fetch('/api/compare-schema?database=' + encodeURIComponent(props.database))
    const data = await response.json()
    if (!response.ok) throw new Error(data.error)
    if (active !== generation) return
    tables.value = data; table.value = data[0]?.table || ''; loaded.value = true
  } catch (e) { if (active === generation) error.value = e.message }
  finally { if (active === generation) busy.value = false }
}
function toggle(event) {
  opened.value = event.target.open
  if (opened.value) load()
}
async function compare() {
  if (!ready.value || busy.value) return
  const active = generation
  error.value = ''; busy.value = true
  try {
    const [baseStart, baseEnd, currentStart, currentEnd] = ranges.value
    const response = await fetch('/api/compare', { method: 'POST', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ database: props.database, table: table.value, dimension: dimension.value,
        period: period.value, metric: metric.value, baseStart, baseEnd, currentStart, currentEnd }) })
    const answer = await response.json()
    if (!response.ok) throw new Error(answer.error)
    if (active === generation) emit('answer', answer)
  } catch (e) { if (active === generation) error.value = e.message }
  finally { if (active === generation) busy.value = false }
}
</script>
<template>
  <details class="compare-form" @toggle="toggle">
    <summary>对比两期，找出变化最大的分组</summary>
    <form v-if="loaded && tables.length" @submit.prevent="compare">
      <label>数据表<select v-model="table"><option v-for="t in tables" :key="t.table">{{ t.table }}</option></select></label>
      <label>区间字段<select v-model="period"><option v-for="c in periods" :key="c.name">{{ c.name }}</option></select></label>
      <label>分组字段<select v-model="dimension"><option v-for="c in dimensions" :key="c.name">{{ c.name }}</option></select></label>
      <label>指标<select v-model="metric"><option value="*">行数</option><option v-for="c in metrics" :key="c.name" :value="c.name">合计 {{ c.name }}</option></select></label>
      <label v-for="(label, i) in ['基期从','基期至','本期从','本期至']" :key="label">{{ label }}
        <input v-model="ranges[i]" :type="date ? 'date' : 'text'" required :placeholder="date ? 'YYYY-MM-DD' : '整数'">
      </label>
      <button class="button" type="submit" :disabled="!ready || busy">计算分组贡献</button>
    </form>
    <p v-if="busy" role="status">正在读取数据…</p>
    <p v-else-if="loaded && !tables.length">当前库没有可比较的表。</p>
    <p v-if="error" role="alert">{{ error }} <button v-if="!loaded" class="button" @click="load">重试</button></p>
  </details>
</template>
<style scoped>
.compare-form { margin: 0 0 8px; color: var(--link); font-size: 13px }
summary { cursor: pointer; padding: 6px 0; font-weight: 650 }
form { display: grid; grid-template-columns: repeat(auto-fit,minmax(120px,1fr)); gap: 8px; padding: 8px 0 }
label { display: grid; gap: 4px }
select,input { min-width: 0; width: 100%; padding: 5px; border: 1px solid var(--line); color: var(--navy); background: var(--surface); border-radius: 4px }
p { margin: 4px 0 }
</style>
