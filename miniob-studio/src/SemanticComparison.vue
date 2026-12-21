<script setup>
import { computed } from 'vue'
import { Check, CircleAlert, GitBranch } from 'lucide-vue-next'
const props = defineProps({ comparison: Object, pending: Boolean, connected: Boolean })
const emit = defineEmits(['compare'])
const runs = computed(() => props.comparison?.runs || [])
const value = v => v == null ? '—' : Number(v).toLocaleString('zh-CN', { maximumFractionDigits: 1 })
const money = cents => cents == null ? '—' : (cents / 100).toLocaleString('zh-CN', { maximumFractionDigits: 2 })
const total = run => run.amountCents ?? run.orders?.reduce((sum,order)=>sum + Number(order.amountCents),0)
const planText = plan => Array.isArray(plan) ? plan.join('\n') : plan
</script>

<template>
  <section class="surface semantic-comparison" aria-label="执行方式对照" data-testid="semantic-comparison">
    <div class="surface-heading"><h2><GitBranch/>执行方式对照</h2><button class="button" :disabled="pending || !connected" @click="emit('compare')">{{pending ? '执行中…' : comparison ? '重新对照' : '开始对照'}}</button></div>
    <div class="compare-intro"><p>使用静态小样本和同一条业务规则，比较逐行基线、优化执行、条件反写与缓存复查。需要确认后才会调用模型。</p><p>逐轮核对前后数据，检测变化立即停止；这不是快照保证，并发写入时请勿作等价性能结论。</p><p>AND 条件的书写顺序不指定物理执行顺序；反写对照用于检查等价写法，不能据此推断有没有优化器。</p></div>
    <template v-if="runs.length">
      <p v-if="comparison.comparisonScope" class="compare-note">{{comparison.comparisonScope}}</p>
      <div class="consistency" :class="{mismatch:comparison.consistent === false}" role="status"><Check v-if="comparison.consistent === true" :size="15"/><CircleAlert v-else :size="15"/><span>{{ comparison.consistent === true ? '四组结果一致：返回的订单证据相同' : comparison.consistent === false ? '结果存在差异，请展开各组订单核对；本次不宣称优化保持相同结果' : '结果一致性尚未确认' }}</span></div>
      <div class="compare-scroll"><table><thead><tr><th>执行方式</th><th>提交行数</th><th>模型批数</th><th>缓存命中</th><th>输入 / 输出 tokens</th><th>总耗时</th><th>命中订单</th><th>命中金额</th></tr></thead><tbody><tr v-for="(run,i) in runs" :key="run.key || i"><th>{{run.label}}</th><td>{{value(run.stats?.providerRows)}}</td><td>{{value(run.stats?.providerCalls)}}</td><td>{{value(run.stats?.cacheHits)}}</td><td>{{run.stats?.usageKnown ? value(run.stats.inputTokens)+' / '+value(run.stats.outputTokens) : '供应商未报告'}}</td><td>{{run.durationMs == null ? '—' : value(run.durationMs)+' ms'}}</td><td>{{value(run.orders?.length)}}</td><td>¥{{money(total(run))}}</td></tr></tbody></table></div>
      <p class="compare-note">以上都是本次执行记录。批数与处理行数不同，token 用量也不等于金额；耗时包含网关与数据库操作，单次结果不代表稳定性能优势。</p>
      <div class="compare-evidence"><details v-for="(run,i) in runs" :key="run.key || i"><summary>{{run.label}} · SQL、计划与订单证据</summary><p class="run-ids">订单：{{run.orders?.length ? run.orders.map(o=>o.id).join('、') : '未命中'}}</p><ul class="run-orders"><li v-for="order in run.orders" :key="order.id"><strong>{{order.id}}</strong><span>¥{{money(order.amountCents)}} · {{order.city ?? '未填写城市'}}</span><p>{{order.comment}}</p></li></ul><h3>本组 SQL</h3><pre>{{run.sql}}</pre><h3>本组 EXPLAIN</h3><pre>{{planText(run.plan) || '未返回'}}</pre></details></div>
    </template>
    <p v-else class="compare-note">尚未运行对照，不显示模拟的节省比例。三次冷跑用于比较执行方式，随后一次复查观察缓存复用。</p>
  </section>
</template>

<style scoped>
.semantic-comparison{margin:15px 0}.compare-intro{padding:13px 18px 0}.compare-intro p{font-size:12px;line-height:1.7;margin:0 0 6px;color:var(--muted)}.compare-intro p+p{font-size:11px;color:var(--muted)}.consistency{display:flex;gap:7px;align-items:center;background:var(--success-soft);color:var(--success);font-size:12px;margin:13px 18px;padding:10px 12px;border-radius:7px}.consistency.mismatch{background:var(--warning-soft);color:var(--warning)}.consistency svg{flex:none}.compare-scroll{overflow-x:auto}.compare-scroll table{width:100%;border-collapse:collapse;min-width:720px;text-align:right;font-size:12px}.compare-scroll th{font-weight:550;color:var(--muted)}.compare-scroll td,.compare-scroll th{padding:10px 13px;border-bottom:1px solid var(--line);white-space:nowrap}.compare-scroll th:first-child{text-align:left;padding-left:18px}.compare-scroll td{font-family:var(--mono)}.compare-note{font-size:11px;line-height:1.7;color:var(--muted);margin:12px 18px 15px}.compare-evidence{padding:0 18px 16px}.compare-evidence details{border:1px solid var(--line);border-radius:7px;margin-top:7px;padding:10px 12px}.compare-evidence summary{font-size:12px;color:var(--link);cursor:pointer}.compare-evidence h3{font-size:11px;font-weight:550;color:var(--muted);margin:12px 0 5px}.compare-evidence pre{font-size:11px;line-height:1.6;white-space:pre-wrap;overflow-wrap:anywhere;margin:0;padding:10px;background:var(--surface-muted);border-radius:5px;max-height:260px;overflow:auto}.run-ids{font-size:11px;line-height:1.7;overflow-wrap:anywhere}@media(max-width:480px){.compare-intro{padding-inline:13px}.compare-note,.consistency{margin-inline:13px}.compare-evidence{padding-inline:13px}}
</style>

<style scoped>
.run-orders{list-style:none;padding:0;margin:8px 0}.run-orders li{font-size:11px;border-left:2px solid var(--line);margin:8px 0;padding:3px 10px}.run-orders strong{font-weight:550;color:var(--link)}.run-orders span{margin-left:12px;color:var(--muted)}.run-orders p{margin:5px 0;color:var(--muted);line-height:1.7;overflow-wrap:anywhere}
</style>
