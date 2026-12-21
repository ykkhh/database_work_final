<script setup>
import { computed, ref } from 'vue'
import { Database, Network } from 'lucide-vue-next'
import primaryKeyIcon from './assets/icons/PK.svg'
import foreignKeyIcon from './assets/icons/FK.svg'
const props = defineProps({ query: Function })
const dialog = ref(), database = ref(''), tables = ref([]), error = ref(''), loading = ref(false)
let revision = 0
async function open(db,names) {
  const request = ++revision
  database.value = db; error.value = ''; tables.value = []; loading.value = true
  dialog.value.showModal()
  try {
    const items = []
    for (const name of names) {
      if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(name)) throw Error('无法读取对象 ' + name)
      const result = await props.query('query', 'DESC ' + name + ' FULL;', db)
      items.push({name, rows:result.rows})
    }
    if (request === revision) tables.value = items
  } catch(e) { if (request === revision) error.value = e.message }
  finally { if (request === revision) loading.value = false }
}
const graph = computed(() => {
  const nodes = [], edges = []
  let y = 25
  for (let i=0;i<tables.value.length;i+=2) {
    let height = 0
    tables.value.slice(i,i+2).forEach((t,col) => {
      const h = 44 + t.rows.length * 26
      nodes.push({...t, x:col ? 492 : 54,y,h})
      height = Math.max(height,h)
    })
    y += height + 48
  }
  for (const n of nodes) n.rows.forEach((r,i) => {
    for (const target of (r[5] || '').split(', ').filter(Boolean)) {
      const [table,field] = target.split('.')
      const p = nodes.find(t => t.name === table)
      const j = p?.rows.findIndex(c => c[0] === field)
      if (!p || j < 0) continue
      const same = n.x === p.x, right = n.x < p.x
      const x1 = same ? n.x : n.x + (right ? 245 : 0)
      const x2 = same ? p.x : p.x + (right ? 0 : 245)
      const y1=n.y + 53+i*26,y2=p.y+53+j*26
      const bend = same ? x1 - 21 - edges.length%4*9 : (x1+x2)/2 + edges.length%4*9
      edges.push({path:'M '+x1+' '+y1+' H '+bend+' V '+y2+' H '+x2,label:n.name+'.'+r[0]+' → '+target})
    }
  })
  return {nodes,edges,width:tables.value.length === 1 ? 353 : 800,height:Math.max(y,120)}
})
const shorten = (text, limit) => String(text).length > limit ? String(text).slice(0,limit-1)+'…' : text
defineExpose({open})
</script>
<template><dialog ref="dialog" class="create-dialog relationships" aria-labelledby="relations-title">
  <div class="dialog-heading"><h2 id="relations-title"><Network :size="18"/>表关联图</h2><button class="button" @click="dialog.close()">关闭</button></div>
  <div class="relation-summary"><span><Database :size="13"/>{{database}}</span><span v-if="!loading && !error">{{tables.length}} 张表 · {{graph.edges.length}} 条外键</span></div>
  <p v-if="loading">正在读取键约束…</p><p v-else-if="error" role="alert">{{ error }}</p>
  <p v-else-if="!tables.length">数据库暂无表。</p>
  <template v-else>
  <div class="canvas" tabindex="0"><svg :width="graph.width" :height="graph.height" role="img" aria-label="表与字段关系">
    <defs><marker id="fk-arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" orient="auto-start-reverse"><path d="M 0 0 L 10 5 L 0 10 z" fill="var(--link)"/></marker></defs>
    <path v-for="e in graph.edges" :key="e.label" :d="e.path" fill="none" stroke="var(--link)" stroke-width="1.5" marker-end="url(#fk-arrow)"><title>{{e.label}}</title></path>
    <g v-for="n in graph.nodes" :key="n.name">
      <rect :x="n.x" :y="n.y" width="245" :height="n.h" rx="7" fill="var(--surface)" stroke="var(--line-strong)"/>
      <path :d="'M '+(n.x+7)+' '+n.y+'h231q7 0 7 7v27h-245v-27q0 -7 7 -7z'" fill="var(--surface-muted)"/>
      <g :transform="'translate('+(n.x+12)+','+(n.y+11)+')'" stroke="var(--link)" fill="none"><rect width="13" height="12" rx="2"/><path d="M0 4h13M5 4v8"/></g>
      <text :x="n.x+34" :y="n.y+22" class="node-title">{{shorten(n.name,24)}}<title>{{n.name}}</title></text>
      <g v-for="(c,i) in n.rows" :key="c[0]">
        <text :x="n.x+12" :y="n.y+56+i*26" class="field-name">{{shorten(c[0],18)}}<title>{{c[0]}}</title></text>
        <text :x="n.x+155" :y="n.y+56+i*26" class="field-type">{{c[1]}}</text>
        <image v-if="c[4]?.includes('PK')" :href="primaryKeyIcon"
          :x="n.x + (c[4].includes('FK') ? 193 : 215)" :y="n.y+43+i*26"
          width="20" height="20" role="img" aria-label="主键"><title>主键</title></image>
        <image v-if="c[4]?.includes('FK')" :href="foreignKeyIcon"
          :x="n.x+215" :y="n.y+43+i*26"
          width="20" height="20" role="img" aria-label="外键"><title>外键</title></image>
      </g>
    </g>
  </svg></div>
  <p class="relation-legend">
    <span><img :src="primaryKeyIcon" alt="" width="18" height="18">主键</span>
    <span><img :src="foreignKeyIcon" alt="" width="18" height="18">外键</span>
  </p>
  <p v-if="!graph.edges.length">当前数据库没有已声明的外键。</p></template>
</dialog></template>
<style scoped>
.relationships{width:min(900px,94vw);max-height:90vh;overflow:auto}
.dialog-heading h2,.relation-summary,.relation-summary span{display:flex;align-items:center;gap:7px}
.dialog-heading h2 svg{color:var(--link)}.relation-summary{justify-content:space-between;margin:10px 0;color:var(--muted);font-size:12px}
.canvas{overflow:auto;max-height:55vh;border:1px solid var(--line);border-radius:8px;background:var(--surface-muted) radial-gradient(var(--line-strong) 1px,transparent 1px);background-size:13px 13px}
.canvas svg{display:block;margin-inline:auto}.canvas text{font:12px var(--mono);fill:var(--muted)}
.canvas .node-title{font-weight:650;fill:var(--link)}.canvas .field-type{font-size:10px;fill:var(--muted)}
.relationships p{font-size:12px;color:var(--muted);line-height:1.6}
.relation-legend,.relation-legend span{display:flex;align-items:center;gap:5px}
.relation-legend{flex-wrap:wrap;gap:6px 14px;margin:9px 0}
</style>
