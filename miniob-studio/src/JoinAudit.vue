<script setup>
import { computed, ref } from 'vue'
const props = defineProps({ audit:Object, sql:String })
const emit = defineEmits(['open-sql'])
const grain = ref('')
const choice = computed(()=>props.audit.choices.find(c=>c.key===grain.value))
function money(cents) {
  if (cents == null) return 'NULL'
  const value = BigInt(cents)
  const digits = (value < 0n ? -value : value).toString().padStart(3,'0')
  return (value < 0n ? '−¥' : '¥')+digits.slice(0,-2).replace(/\B(?=(\d{3})+(?!\d))/g,',')+'.'+digits.slice(-2)
}
</script>
<template>
  <section class="audit" aria-label="重复计数诊断">
    <h3>重复计数侦探</h3>
    <p>最终结果中，{{ audit.duplicateOrders }} 笔订单出现了多次。原查询合计 <strong>{{ money(audit.baseline) }}</strong>。</p>
    <ol><li v-for="(s,i) in audit.steps" :key="s.join">
      <code>{{ s.join }}</code><p>{{ s.orders }} 笔订单 · {{ s.rows }} 行 · 订单金额累加 {{ money(s.cents) }}</p>
      <div v-if="s.example" class="proof"><strong>第 {{ i }} 步 JOIN · {{ s.expandedOrders }} 笔订单发生一对多匹配</strong>
        <p>订单 {{ s.example.orderNo }}（ID {{ s.example.id }}）金额 {{ money(s.example.cents) }}。该订单的行数从 {{ s.example.before }} 变为 {{ s.example.after }}；其中一条输入行匹配了 {{ s.example.matchesForInput }} 行。</p>
        <table><caption>该输入行的匹配记录（最多展示 5 行）</caption><thead><tr><th v-for="col in s.example.columns" :key="col">{{ col }}</th><th>计入订单金额</th></tr></thead>
          <tbody><tr v-for="(r,j) in s.example.matches" :key="j"><td v-for="(v,k) in r" :key="k">{{ v }}</td><td>{{ money(s.example.cents) }}</td></tr></tbody></table>
      </div>
    </li></ol>
    <fieldset><legend>选择要统计的金额</legend>
      <label v-for="c in audit.choices" :key="c.key"><input type="radio" v-model="grain" :value="c.key"> {{ c.label }}</label>
    </fieldset>
    <div v-if="choice" class="pair">
      <article><h4>修正前 · {{ money(audit.baseline) }}</h4><pre>{{ sql }}</pre></article>
      <article><h4>{{ choice.label }} · {{ money(choice.cents) }}</h4><pre>{{ choice.sql }}</pre>
        <button class="button" type="button" @click="emit('open-sql',choice.sql)">在编辑器打开修正 SQL</button></article>
    </div>
    <p v-if="choice">修正后减原查询为 <strong>{{ money(choice.difference) }}</strong>。{{ choice.key==='order'?'每笔匹配订单的总额计一次。':'每条匹配明细按数量 × 单价计一次，订单折扣等差异也可能影响金额。' }}</p>
  </section>
</template>
<style scoped>
.audit {border:1px solid var(--line);background:var(--surface);padding:16px;border-radius:9px;color:var(--navy);min-width:0}
h3,h4,p {margin:0 0 8px}.audit ol {padding-left:22px}.audit li {margin-bottom:12px}code,pre {overflow-wrap:anywhere;white-space:pre-wrap}
.proof {padding:10px;border-left:3px solid var(--warning);background:var(--warning-soft)}.proof table {border-collapse:collapse;font-size:13px}.proof th,.proof td {padding:3px 8px;border-bottom:1px solid var(--line-strong)}.proof caption {text-align:left}
fieldset {border:1px solid var(--line);margin:12px 0;padding:8px}label {display:inline-block;margin-right:14px}.pair {display:grid;grid-template-columns:repeat(auto-fit,minmax(min(230px,100%),1fr));gap:10px}.pair article {background:var(--surface-muted);padding:10px;min-width:0}pre {font:12px/1.5 var(--mono)}
</style>
