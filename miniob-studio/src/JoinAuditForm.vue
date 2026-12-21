<script setup>
import { ref } from 'vue'
const props = defineProps({database:String})
const emit = defineEmits(['answer'])
const sql = ref('SELECT SUM(o.total_amount_cents) FROM orders o\nJOIN order_items i ON i.order_id = o.id;')
const busy = ref(false), error = ref('')
async function run() {
  if (busy.value) return
  const db = props.database
  busy.value=true; error.value=''
  try {
    const response=await fetch('/api/join-audit',{method:'POST',headers:{'Content-Type':'application/json'},
      body:JSON.stringify({database:db,sql:sql.value})})
    const answer=await response.json()
    if (!response.ok) throw Error(answer.error)
    if (db === props.database) emit('answer',answer)
  } catch (e) { error.value=e.message } finally { busy.value=false }
}
</script>
<template>
  <details class="detect"><summary>重复计数侦探 · 核查订单 JOIN</summary>
    <form @submit.prevent="run"><label>待核查的订单 SQL<textarea v-model="sql" required rows="3" maxlength="8000"/></label>
      <button class="button" :disabled="busy">{{ busy?'正在逐步核查…':'核查重复计数' }}</button>
      <p v-if="error" role="alert">{{ error }}</p>
    </form>
  </details>
</template>
<style scoped>
.detect{margin:0 0 8px;font-size:13px;color:var(--link)}summary{cursor:pointer;padding:6px 0;font-weight:650}label{display:grid;gap:6px}textarea{width:100%;min-width:0;resize:vertical;border:1px solid var(--line);padding:8px;border-radius:4px;font:13px var(--mono)}button{margin:6px 0}
</style>
