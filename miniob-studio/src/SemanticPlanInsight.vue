<script setup>
import { computed } from 'vue'
import { GitBranch, Info } from 'lucide-vue-next'
const props = defineProps({ plan: Object, stats: Object })
const text = computed(() => Array.isArray(props.plan?.plan) ? props.plan.plan.join('\n') : String(props.plan?.plan || ''))
const field = key => text.value.match(new RegExp('(?:^|[, (])' + key + '=([^, )\\n]+)'))?.[1]
const num = value => value == null ? '—' : Number(value).toLocaleString('zh-CN', { maximumFractionDigits: 3 })
const order = computed(() => field('order'))
const estimates = computed(() => [
  ['候选行数', field('candidates_est')], ['模型请求批数', field('calls_est')], ['输出 tokens', field('output_tokens_est')],
  ['候选计划', field('candidate_plans')], ['预期成本分', field('expected_cost')], ['风险罚分', field('risk_penalty')],
].filter(([,value]) => value != null))
const actuals = computed(() => props.stats ? [
  ['提交模型行数', props.stats.providerRows], ['模型请求批数', props.stats.providerCalls], ['缓存命中行数', props.stats.cacheHits],
  ['实际输出 tokens', props.stats.usageKnown ? props.stats.outputTokens : '供应商未报告'],
] : [])
</script>

<template>
  <section class="surface predicate-plan" aria-label="为什么这样执行" data-testid="predicate-plan-insight">
    <div class="surface-heading"><h2><GitBranch/>为什么这样执行</h2><span class="surface-note">估计用于选计划，实测用于核对</span></div>
    <div v-if="text" class="plan-body">
      <div class="decision-copy">
        <strong>{{ order === 'semantic_first' ? '先判断语义，再执行金额等普通条件' : order === 'sql_first' ? '先用普通条件缩小范围，再判断语义' : '由实例返回的执行计划决定顺序' }}</strong>
        <p>每批最多 {{ field('batch') || '—' }} 行。{{ field('cache') === 'bypass' ? '本计划绕过缓存' : field('cache') === 'reuse' ? '允许复用相同规则、模型与文本的已缓存判定' : '计划未明确缓存策略' }}。</p>
        <p v-if="field('optimizer') === 'cascades_semantic'">在语义过滤子树中比较执行顺序、批宽和缓存策略，用预期成本与风险罚分共同选择。这里的分值不是人民币费用。</p>
        <p v-else>当前计划显示普通过滤与批量语义判断。完整候选与代价以实例 EXPLAIN 为准。</p>
        <div class="decision-source"><Info :size="13"/><span>{{ field('feedback_source') === 'execution' ? '已使用历史执行反馈' : '尚无可用执行反馈，包含先验或启发式估计' }}<template v-if="field('feedback_samples')"> · 已完成反馈 {{ field('feedback_samples') }} 轮</template></span></div>
        <p v-if="field('semantic_selectivity_est')" class="estimate-detail">语义选择率估计 {{ field('semantic_selectivity_est') }}<template v-if="field('semantic_variance')"> · 方差 {{ field('semantic_variance') }}</template>。这是估计信息，不是模型准确率。</p>
      </div>
      <div class="plan-numbers"><div><h3>执行前估计</h3><dl><div v-for="[label,value] in estimates" :key="label"><dt>{{label}}</dt><dd>{{value}}</dd></div></dl></div>
        <div><h3>本次实际执行</h3><dl v-if="actuals.length"><div v-for="[label,value] in actuals" :key="label"><dt>{{label}}</dt><dd>{{typeof value === 'number' ? num(value) : value}}</dd></div></dl><p v-else class="pending-actual">尚未运行，不将估计数当作实际消耗。</p></div>
      </div>
    </div>
    <div v-else class="plan-placeholder"><p>读取计划后，查看数据库为什么选择这个顺序和批宽。读取 EXPLAIN 不调用模型。</p><slot/></div>
  </section>
</template>

<style scoped>
.predicate-plan{margin:15px 0}.plan-body{padding:16px 18px;display:grid;grid-template-columns:1.1fr 1fr;gap:24px}.decision-copy strong{font-size:13px}.decision-copy p{font-size:12px;color:var(--muted);line-height:1.7;margin:7px 0}.decision-source{display:flex;align-items:flex-start;gap:6px;color:var(--link);font-size:11px;line-height:1.6}.decision-source svg{flex:none;margin-top:2px}.decision-copy .estimate-detail{font-size:11px}.plan-numbers{display:grid;grid-template-columns:1fr 1fr;gap:18px}.plan-numbers h3{font-size:12px;margin:0 0 10px}.plan-numbers dl{margin:0;display:grid;gap:9px}.plan-numbers dl>div{display:flex;justify-content:space-between;align-items:baseline;gap:8px}.plan-numbers dt{font-size:11px;color:var(--muted)}.plan-numbers dd{margin:0;font:12px var(--mono);overflow-wrap:anywhere}.pending-actual,.plan-placeholder p{font-size:12px;color:var(--muted);line-height:1.7}.plan-placeholder{padding:8px 18px 16px}.plan-placeholder p{margin-bottom:10px}@media(max-width:900px){.plan-body{grid-template-columns:1fr;gap:15px}.plan-numbers{padding-top:12px;border-top:1px solid var(--line)}}@media(max-width:480px){.plan-body{padding:13px}.predicate-plan .surface-note{display:none}.plan-numbers{gap:15px}.plan-numbers dl>div{display:block}.plan-numbers dd{margin-top:3px}}
</style>
