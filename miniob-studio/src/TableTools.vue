<script setup>
import { ref, computed } from 'vue'
import { Plus, Save, Unlink2 } from 'lucide-vue-next'
import TableEditorDialog from './TableEditorDialog.vue'
import TableFieldGrid from './TableFieldGrid.vue'
import primaryKeyIcon from './assets/icons/PK.svg'
import foreignKeyIcon from './assets/icons/FK.svg'
const props = defineProps({ query: Function })
const emit = defineEmits(['changed'])
const dialog = ref(), table = ref(''), database = ref(''), mode = ref(''), schema = ref([])
const busy = ref(false), error = ref('')
const field = ref(''), parent = ref(''), parentField = ref('')
const panel = ref('fields'), fieldNames = ref([])
const ident = /^[A-Za-z_][A-Za-z0-9_]*$/
const selectedKey = ref('')
const fieldChanges = computed(() => schema.value.flatMap(([from], index) => {
  const to = fieldNames.value[index].trim()
  return from === to ? [] : [{ from, to, index }]
}))
const existingKeys = computed(() => schema.value.flatMap(row => (row[5] || '').split(', ').filter(Boolean).map(reference => {
  const [parentTable, column] = reference.split('.')
  return { id: row[0] + ' → ' + reference, field: row[0], parentTable, column }
})))
function changeMode(nextMode) {
  mode.value = nextMode
  parent.value = ''; parentField.value = ''
  error.value = ''
}
function openPanel(section) {
  if (panel.value === section) return
  changeMode('')
  if (section === 'keys' && !existingKeys.value.some(key => key.id === selectedKey.value)) {
    selectedKey.value = existingKeys.value[0]?.id || ''
  }
  panel.value = section
}
async function open(name, db) {
  table.value = name; database.value = db
  panel.value = 'fields'; mode.value = ''
  error.value = ''; busy.value = true; schema.value = []
  field.value = ''; fieldNames.value = []; parent.value = ''; parentField.value = ''
  selectedKey.value = ''
  dialog.value.open()
  try {
    if (!ident.test(name)) throw Error('无法识别此表名。')
    const desc = await props.query('query', 'DESC ' + name + ' FULL;', db)
    if (desc.rows[0]?.[6] === 'VIEW') throw Error('视图仅支持查看。')
    fieldNames.value = desc.rows.map(row => row[0])
    schema.value = desc.rows
    field.value = desc.rows[0]?.[0] || ''
    selectedKey.value = existingKeys.value[0]?.id || ''
    changeMode('')
  } catch (e) { error.value = e.message } finally { busy.value = false }
}

function planRenames() {
  const remaining = [...fieldChanges.value]
  for (const { from, to } of remaining) {
    if (!ident.test(from) || !ident.test(to)) throw Error('请为字段「' + from + '」填写有效名称。')
  }
  const names = fieldNames.value.map(name => name.trim().toLowerCase())
  if (new Set(names).size !== names.length) throw Error('字段名不能重复。')

  const occupied = new Set(schema.value.map(row => row[0].toLowerCase()))
  const ordered = []
  while (remaining.length) {
    const index = remaining.findIndex(({ from, to }) =>
      from.toLowerCase() === to.toLowerCase() || !occupied.has(to.toLowerCase()))
    if (index < 0) throw Error('字段名存在循环互换。请先将其中一个字段改为未使用的名称并保存。')
    const [change] = remaining.splice(index, 1)
    occupied.delete(change.from.toLowerCase())
    occupied.add(change.to.toLowerCase())
    ordered.push(change)
  }
  return ordered
}

function prepareSql() {
  const t = table.value
  if (mode.value === 'foreign') {
    const parentTable = parent.value.trim()
    const column = parentField.value.trim()
    if (![field.value, parentTable, column].every(name => ident.test(name))) {
      throw Error('请选择字段，并填写有效的引用表及主键字段。')
    }
    return 'ALTER TABLE ' + t + ' ADD FOREIGN KEY (' + field.value + ') REFERENCES ' + parentTable + ' (' + column + ')'
  }
  if (mode.value === 'dropForeign') {
    const key = existingKeys.value.find(item => item.id === selectedKey.value)
    if (!key || ![key.field, key.parentTable, key.column].every(name => typeof name === 'string' && ident.test(name))) {
      throw Error('请选择要删除的外键。')
    }
    return 'ALTER TABLE ' + t + ' DROP FOREIGN KEY (' + key.field + ') REFERENCES ' + key.parentTable + ' (' + key.column + ')'
  }
  throw Error('请选择表结构操作。')
}

async function saveFieldNames() {
  const changes = planRenames()
  let saved = 0
  for (const { from, to, index } of changes) {
    try {
      await props.query('query', 'ALTER TABLE ' + table.value + ' RENAME COLUMN ' + from + ' TO ' + to + ';', database.value)
    } catch (e) {
      if (saved) emit('changed', table.value, database.value)
      throw Error('字段「' + from + '」保存失败。已保存 ' + saved + ' 项，剩余 ' + (changes.length - saved) + ' 项。' + e.message)
    }
    schema.value[index][0] = to
    fieldNames.value[index] = to
    if (field.value === from) field.value = to
    saved++
  }
}

async function submit() {
  const editingFields = panel.value === 'fields'
  if (busy.value || !(editingFields ? fieldChanges.value.length : mode.value)) return
  error.value = ''
  busy.value = true
  try {
    if (editingFields) {
      await saveFieldNames()
    } else {
      const sql = prepareSql()
      await props.query('query', sql + ';', database.value)
      if (fieldChanges.value.length) {
        emit('changed', table.value, database.value)
        changeMode('')
        panel.value = 'fields'
        const edits = new Map(fieldChanges.value.map(({ from, to }) => [from, to]))
        try {
          const desc = await props.query('query', 'DESC ' + table.value + ' FULL;', database.value)
          fieldNames.value = desc.rows.map(([name]) => edits.get(name) ?? name)
          schema.value = desc.rows
        } catch (e) {
          error.value = '外键已保存，表结构刷新失败。' + e.message
        }
        return
      }
    }
    emit('changed', table.value, database.value)
    dialog.value.close()
  } catch (e) { error.value = e.message } finally { busy.value = false }
}
defineExpose({open})
</script>
<template>
  <TableEditorDialog ref="dialog" title="设计表" :subtitle="database + '.' + table" close-label="关闭表设计"
    :panel="panel" :busy="busy" @select-panel="openPanel" @submit="submit">
    <template #actions>
      <button class="button" :class="mode === 'dropForeign' ? 'delete-button' : 'run-button'" type="submit"
        :disabled="busy || !(panel === 'fields' ? fieldChanges.length : mode)">
        <Save :size="15" aria-hidden="true" />
        {{ mode === 'dropForeign' ? '确认删除外键' : '保存' }}
        <span v-if="panel === 'fields' && fieldChanges.length" aria-hidden="true">{{ fieldChanges.length }}</span>
      </button>
      <button v-if="panel === 'fields' && fieldChanges.length" class="button" type="button" :disabled="busy"
        @click="fieldNames = schema.map(row => row[0]); error = ''">
        撤销未保存修改
      </button>
      <template v-if="panel === 'keys'">
        <button class="button" type="button" :disabled="busy || !schema.length" :aria-pressed="mode === 'foreign'"
          @click="changeMode('foreign')"><Plus :size="15" aria-hidden="true" />添加外键</button>
        <button class="button" type="button" :disabled="busy || !selectedKey" :aria-pressed="mode === 'dropForeign'"
          @click="changeMode('dropForeign')"><Unlink2 :size="15" aria-hidden="true" />删除外键</button>
      </template>
    </template>

    <p v-if="busy && !schema.length" role="status" class="manager-state">正在读取表结构…</p>
    <template v-else-if="panel === 'fields' && schema.length">
      <TableFieldGrid>
        <tr v-for="(column, index) in schema" :key="index"
          :class="{ edited: fieldNames[index].trim() !== column[0] }">
          <th scope="row">
            <input v-model="fieldNames[index]" class="field-name-input" :aria-label="'字段名 ' + column[0]"
              :disabled="busy" @keydown.enter.prevent>
          </th>
          <td>{{ column[1] }}</td>
          <td class="length-cell">{{ column[2] }}</td>
          <td>{{ column[3] === 'NO' ? '是' : '否' }}</td>
          <td><span class="field-keys">
            <img v-if="column[4]?.includes('PK')" :src="primaryKeyIcon" alt="主键" width="20" height="20">
            <img v-if="column[4]?.includes('FK')" :src="foreignKeyIcon" alt="外键" width="20" height="20">
            <span v-if="!column[4]" class="empty-cell">—</span>
          </span></td>
          <td :class="{ 'empty-cell': !column[5] }">{{ column[5] || '—' }}</td>
        </tr>
      </TableFieldGrid>
    </template>

    <template v-else-if="panel === 'keys' && schema.length">
      <div v-if="existingKeys.length" class="manager-grid" tabindex="0" aria-label="外键表格">
        <table>
          <thead><tr><th scope="col">字段</th><th scope="col">引用表</th><th scope="col">引用字段</th></tr></thead>
          <tbody><tr v-for="key in existingKeys" :key="key.id" :class="{ selected: selectedKey === key.id }"
            @click="!busy && (selectedKey = key.id)">
            <th scope="row"><button type="button" class="field-select" :aria-pressed="selectedKey === key.id"
              :aria-label="key.id" :disabled="busy" @click.stop="selectedKey = key.id">{{ key.field }}</button></th>
            <td>{{ key.parentTable }}</td><td>{{ key.column }}</td>
          </tr></tbody>
        </table>
      </div>
      <p v-else class="manager-state">此表没有外键。</p>
      <div v-if="mode === 'foreign'" class="manager-edit">
        <label>字段<select v-model="field" aria-label="字段" :disabled="busy">
          <option v-for="col in schema" :key="col[0]">{{ col[0] }}</option>
        </select></label>
        <label>引用表<input v-model="parent" :disabled="busy"></label>
        <label>引用表的主键字段<input v-model="parentField" :disabled="busy"></label>
      </div>
    </template>

    <p v-if="mode === 'dropForeign'" class="manager-state" role="alert">确认删除外键 {{ selectedKey }}？</p>
    <p v-if="error" class="form-error manager-state" role="alert">{{ error }}</p>
  </TableEditorDialog>
</template>
