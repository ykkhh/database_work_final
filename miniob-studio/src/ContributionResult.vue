<script setup>
import { computed, ref } from 'vue'
const props = defineProps({ item: { type: Object, required: true } })
const expanded = ref(false)
const visible = computed(() => expanded.value ? props.item.drivers : props.item.drivers.slice(0, 8))
const peak = computed(() => Math.abs(Number(props.item.drivers[0]?.delta)) || 1)
function signed(value) { return value !== '0' && !value.startsWith('-') ? '+' + value : value }
</script>
<template>
  <section class="contribution" aria-label="两期分组贡献">
    <h3>按 {{ item.dimension }} 分解 {{ item.metric }} 的变化</h3>
    <div class="totals">
      <div><small>基期合计</small><strong>{{ item.base }}</strong><small>{{ item.baseRange.join(' 至 ') }}</small></div>
      <div><small>本期合计</small><strong>{{ item.current }}</strong><small>{{ item.currentRange.join(' 至 ') }}</small></div>
      <div><small>净变化</small><strong>{{ signed(item.delta) }}</strong><small>{{ item.drivers.length }} 个分组</small></div>
    </div>
    <p v-if="!item.drivers.length">两个区间都没有匹配记录。</p>
    <div v-else class="scroll"><table>
      <thead><tr><th>{{ item.dimension }}</th><th>基期</th><th>本期</th><th>变化贡献</th></tr></thead>
      <tbody><tr v-for="r in visible" :key="JSON.stringify(r.key)">
        <th scope="row">{{ r.key ?? 'NULL' }} <small v-if="r.presence !== '两期均有'">{{ r.presence }}</small></th>
        <td>{{ r.base }}</td><td>{{ r.current }}</td>
        <td><span class="delta"><span class="bar" aria-hidden="true"><i :class="{ negative: r.delta.startsWith('-') }" :style="{ width: (48 * Math.abs(Number(r.delta)) / peak) + '%' }"></i></span>{{ signed(r.delta) }}</span></td>
      </tr></tbody>
    </table></div>
    <button v-if="item.drivers.length > 8" class="button" @click="expanded = !expanded">{{ expanded ? '收起' : '查看全部 ' + item.drivers.length + ' 组' }}</button>
  </section>
</template>
<style scoped>
.contribution { background: var(--surface); color: var(--navy); border: 1px solid var(--line); border-radius: 10px; padding: 14px; min-width: 0 }
h3 { font-size: 16px; margin: 0 0 12px; overflow-wrap: anywhere }
.totals { display: grid; grid-template-columns: repeat(3,minmax(0,1fr)); gap: 8px }
.totals div { background: var(--surface-muted); padding: 8px; border-radius: 5px; display: grid; gap: 4px; overflow-wrap: anywhere }
small { font-size: 11px; color: var(--muted); font-weight: 400 }
strong { font: 650 clamp(15px,2vw,22px) var(--mono); font-variant-numeric: tabular-nums }
.scroll { overflow: auto }
table { width: 100%; border-collapse: collapse; margin: 12px 0 4px; font-variant-numeric: tabular-nums; font-size: 13px }
th,td { padding: 6px; border-bottom: 1px solid var(--line); text-align: right }
th:first-child { text-align: left }
.bar { display: inline-block; width: 58px; height: 10px; position: relative; vertical-align: middle; margin-right: 6px; background: linear-gradient(90deg,transparent 49%,var(--line-strong) 49% 51%,transparent 51%) }
.delta { display: inline-grid; grid-template-columns: 64px minmax(5ch,auto); align-items: center }
i { position: absolute; left: 50%; height: 6px; top: 2px; background: var(--brand) }
i.negative { left: auto; right: 50%; background: var(--warning) }
</style>
