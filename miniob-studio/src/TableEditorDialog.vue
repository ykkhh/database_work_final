<script setup>
import { ref, useId } from 'vue'
import { Link2, Table2, X } from 'lucide-vue-next'

defineProps({
  title: { type: String, required: true },
  subtitle: { type: String, required: true },
  closeLabel: { type: String, required: true },
  panel: { type: String, required: true },
  busy: Boolean,
})
const emit = defineEmits(['select-panel', 'submit'])
const dialog = ref(null)
const titleId = useId()
const panels = [
  { id: 'fields', label: '字段', icon: Table2 },
  { id: 'keys', label: '外键', icon: Link2 },
]

function open() { dialog.value.showModal() }
function close() { dialog.value.close() }
defineExpose({ open, close })
</script>

<template>
  <dialog ref="dialog" class="create-dialog table-tool" :aria-labelledby="titleId" @cancel="busy && $event.preventDefault()">
    <form novalidate @submit.prevent="emit('submit', $event)">
      <header class="manager-heading">
        <div class="manager-title">
          <Table2 :size="20" aria-hidden="true" />
          <div>
            <h2 :id="titleId">{{ title }}</h2>
            <code class="managed-object">{{ subtitle }}</code>
          </div>
        </div>
        <button type="button" class="icon-button" :aria-label="closeLabel" :disabled="busy" @click="close">
          <X :size="18" />
        </button>
      </header>
      <div class="manager-toolbar" role="group" aria-label="表操作"><slot name="actions" /></div>
      <nav class="manager-panels" aria-label="表设计页面">
        <button v-for="section in panels" :key="section.id" type="button" :aria-pressed="panel === section.id"
          :disabled="busy" @click="emit('select-panel', section.id)">
          <component :is="section.icon" :size="15" aria-hidden="true" />
          {{ section.label }}
        </button>
      </nav>
      <div class="manager-body"><slot /></div>
    </form>
  </dialog>
</template>
<style>
.create-dialog.table-tool {
  width:min(940px, calc(100vw - 28px));max-height:calc(100dvh - 28px);padding:0;overflow:auto;
  .manager-heading,.manager-title,.manager-toolbar,.manager-panels {
    display:flex;align-items:center;gap:8px
  }
  .manager-heading { justify-content:space-between;padding:13px 18px;border-bottom:1px solid var(--line) }
  .manager-title { min-width:0;gap:11px }
  .manager-title>svg { color:var(--link);flex:none }
  .manager-title h2 { margin:0 0 2px;font-size:17px;color:var(--navy) }
  .manager-toolbar { flex-wrap:wrap;padding:9px 18px;background:var(--surface-muted);border-bottom:1px solid var(--line) }
  .manager-toolbar .button { display:inline-flex;align-items:center;gap:6px }
  .manager-toolbar .button[aria-pressed=true] { background:var(--link-soft);color:var(--link);border-color:var(--line-strong) }
  .manager-panels { gap:2px;padding-inline:12px;border-bottom:1px solid var(--line);overflow:auto }
  .manager-panels button {
    display:flex;align-items:center;gap:5px;white-space:nowrap;padding:11px 12px 9px;border:0;
    border-bottom:2px solid transparent;background:transparent;color:var(--muted);font-size:13px
  }
  .manager-panels button[aria-pressed=true] { border-bottom-color:var(--brand);color:var(--link);font-weight:650 }
  .manager-panels button:hover:not(:disabled) { background:var(--surface-muted) }
  .manager-body { min-height:230px;padding:12px 18px 18px }
  .manager-grid { overflow:auto;max-height:43dvh;border:1px solid var(--line);border-radius:6px }
  .manager-grid table { width:100%;min-width:560px;border-collapse:separate;border-spacing:0;text-align:left }
  .manager-grid th,.manager-grid td { padding:6px 10px;border-bottom:1px solid var(--line);white-space:nowrap }
  .manager-grid thead th {
    position:sticky;top:0;background:var(--surface-muted);color:var(--muted);
    font-size:12px;font-weight:650;z-index:1
  }
  .manager-grid tbody th,.manager-grid tbody td { color:var(--navy);font:12px/1.4 var(--mono) }
  .manager-grid tbody th { width:29%;padding:0 }
  .manager-grid tbody tr:last-child>* { border-bottom:0 }
  .manager-grid tbody tr { cursor:pointer }
  .manager-grid tbody tr:hover,.manager-grid tbody tr.selected { background:var(--link-soft) }
  .manager-grid .field-select {
    display:block;width:100%;padding:8px 10px;text-align:left;color:inherit;font:inherit;border:0;background:none
  }
  .manager-grid tr.selected .field-select { box-shadow:inset 3px 0 var(--brand);font-weight:650 }
  .manager-grid .field-name-input {
    display:block;width:calc(100% - 10px);min-height:28px;margin:3px 5px;padding:4px 5px;
    border-color:transparent;background:transparent;color:inherit;font:inherit
  }
  .manager-grid .field-name-input:hover,.manager-grid .field-name-input:focus { border-color:var(--line-strong);background:var(--surface) }
  .manager-grid tr.edited .field-name-input { background:var(--link-soft);border-color:var(--line-strong);font-weight:650 }
  .length-cell { width:11%;font-variant-numeric:tabular-nums }
  .field-keys { display:flex;align-items:center;gap:3px;min-width:44px }
  .manager-grid .empty-cell { color:var(--muted) }
  .manager-edit { display:flex;flex-wrap:wrap;align-items:end;gap:10px;padding:11px 0 0 }
  .manager-body label { display:grid;gap:4px }
  .manager-body input:not([type=checkbox], .field-name-input),.manager-body select {
    min-width:0;padding:7px 8px;border:1px solid var(--line-strong)
  }
  .manager-state { margin:10px 0;color:var(--muted);font-size:13px }
  .manager-state[role=alert] { color:var(--danger) }
  & :is(button, input, select, [tabindex]):focus-visible { outline:2px solid var(--focus);outline-offset:-2px }
  @media(max-width:560px) {
    .manager-heading,.manager-toolbar,.manager-body { padding-inline:10px }
    .manager-panels { padding-inline:4px }
    .manager-panels button { padding-inline:9px }
  }
}
</style>
