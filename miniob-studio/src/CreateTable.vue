<script setup>
import { ref } from 'vue'
import { Braces, Plus, Save, X } from 'lucide-vue-next'
import TableEditorDialog from './TableEditorDialog.vue'
import TableFieldGrid from './TableFieldGrid.vue'
import primaryKeyIcon from './assets/icons/PK.svg'
import foreignKeyIcon from './assets/icons/FK.svg'

const props = defineProps({ database: String, query: Function })
const emit = defineEmits(['draft', 'changed'])
const error = ref('')
const busy = ref(false)
const dialog = ref()
const targetDatabase = ref('')
const panel = ref('fields')
const name = ref('')
const fields = ref([])
const identifier = /^[A-Za-z_][A-Za-z0-9_]*$/
const types = ['INT', 'CHAR', 'FLOAT', 'DATE', 'TEXT']
let nextId = 0

function addField(fieldName = '', primary = false) {
  panel.value = 'fields'
  fields.value.push({ id: nextId++, name: fieldName, type: 'INT', length: 64, nullable: false, primary, parent: '', target: '' })
}

function open(database = props.database) {
  targetDatabase.value = database
  name.value = ''
  fields.value = []
  error.value = ''
  addField('id', true)
  dialog.value.open()
}

function buildSql() {
  if (!identifier.test(name.value)) {
    panel.value = 'fields'
    throw Error('请输入有效的表名。')
  }
  const definitions = fields.value.map((field, index) => {
    if (!identifier.test(field.name) || (field.type === 'CHAR' && (!Number.isInteger(field.length) || field.length < 1))) {
      panel.value = 'fields'
      throw Error('请检查第 ' + (index + 1) + ' 个字段的名称和长度。')
    }
    const type = field.type === 'CHAR' ? `CHAR(${field.length})` : field.type
    return `  ${field.name} ${type}${field.nullable ? ' NULL' : ''}`
  })
  if (new Set(fields.value.map(f => f.name.toLowerCase())).size < fields.value.length) {
    panel.value = 'fields'
    throw Error('字段名称重复。')
  }
  const keys = fields.value.filter(f => f.primary).map(f => f.name)
  if (keys.length) definitions.push('  PRIMARY KEY (' + keys.join(', ') + ')')
  for (const field of fields.value) {
    if (!field.parent && !field.target) continue
    if (!identifier.test(field.parent) || !identifier.test(field.target)) {
      panel.value = 'keys'
      throw Error('请为字段「' + field.name + '」填写有效的引用表和引用字段。')
    }
    definitions.push('  FOREIGN KEY (' + field.name + ') REFERENCES ' + field.parent + ' (' + field.target + ')')
  }
  return `CREATE TABLE ${name.value} (\n${definitions.join(',\n')}\n);`
}

async function submit(event) {
  if (busy.value) return
  error.value = ''
  try {
    const sql = buildSql()
    if (event.submitter?.value === 'draft') emit('draft', sql, targetDatabase.value)
    else {
      busy.value = true
      await props.query('query', sql, targetDatabase.value)
      emit('changed', name.value, targetDatabase.value)
    }
    dialog.value.close()
  } catch (e) { error.value = e.message } finally { busy.value = false }
}

defineExpose({ open })
</script>

<template>
  <TableEditorDialog ref="dialog" title="新建表" :subtitle="'数据库 ' + targetDatabase" close-label="关闭新建表"
    :panel="panel" :busy="busy" @select-panel="panel = $event" @input="error = ''" @submit="submit">
    <template #actions>
      <button class="button run-button" type="submit" :disabled="busy"><Save :size="15" /> 创建表</button>
      <button class="button" type="button" :disabled="busy" @click="addField()"><Plus :size="15" /> 添加字段</button>
      <button class="button" type="submit" value="draft" :disabled="busy"><Braces :size="15" /> 生成 SQL</button>
    </template>

    <label class="create-table-name">表名
      <input v-model.trim="name" required :disabled="busy" placeholder="例如 inventory" autofocus>
    </label>
    <TableFieldGrid v-if="panel === 'fields'">
      <template #actions>操作</template>
      <tr v-for="(field, index) in fields" :key="field.id" class="create-field">
        <th scope="row">
          <input v-model.trim="field.name" required class="field-name-input" :disabled="busy"
            :aria-label="'字段 ' + (index + 1) + ' 名称'" placeholder="字段名" @keydown.enter.prevent>
        </th>
        <td><select v-model="field.type" :disabled="busy" :aria-label="'字段 ' + (index + 1) + ' 类型'">
          <option v-for="type in types" :key="type">{{ type }}</option>
        </select></td>
        <td class="length-cell">
          <input v-if="field.type === 'CHAR'" v-model.number="field.length" type="number" min="1" required
            :disabled="busy" :aria-label="'字段 ' + (index + 1) + ' 长度'" @keydown.enter.prevent>
          <span v-else class="empty-cell">—</span>
        </td>
        <td><input type="checkbox" :checked="!field.nullable" :disabled="busy || field.primary"
          :aria-label="'字段 ' + (index + 1) + ' 非空'" @change="field.nullable = !$event.target.checked"></td>
        <td>
          <span class="field-keys">
            <label class="create-primary">
              <input v-model="field.primary" type="checkbox" :disabled="busy" aria-label="主键"
                @change="field.primary && (field.nullable = false)">
              <img :src="primaryKeyIcon" width="20" height="20" alt="">
            </label>
            <img v-if="field.parent && field.target" :src="foreignKeyIcon" width="20" height="20" alt="外键">
          </span>
        </td>
        <td :class="{ 'empty-cell': !(field.parent && field.target) }">
          {{ field.parent && field.target ? field.parent + '.' + field.target : '—' }}
        </td>
        <td><button class="icon-button" type="button" :disabled="busy || fields.length === 1"
          :aria-label="'移除字段 ' + (index + 1)" @click="fields.splice(index, 1)"><X :size="15" /></button></td>
      </tr>
    </TableFieldGrid>

    <div v-else class="manager-grid" tabindex="0" aria-label="外键表格">
      <table>
        <thead><tr><th scope="col">字段</th><th scope="col">引用表</th><th scope="col">引用字段</th></tr></thead>
        <tbody>
          <tr v-for="(field, index) in fields" :key="field.id" class="create-key">
            <th scope="row">{{ field.name || '字段 ' + (index + 1) }}</th>
            <td><input v-model.trim="field.parent" :disabled="busy"
              :aria-label="'字段 ' + (index + 1) + ' 引用表'" placeholder="可选" @keydown.enter.prevent></td>
            <td><input v-model.trim="field.target" :disabled="busy"
              :aria-label="'字段 ' + (index + 1) + ' 引用字段'" @keydown.enter.prevent></td>
          </tr>
        </tbody>
      </table>
    </div>

    <p v-if="error" role="alert" class="form-error manager-state">{{ error }}</p>
  </TableEditorDialog>
</template>

<style scoped>
.create-table-name { max-width:320px;margin:0 0 12px }
.create-field select { width:100%;min-width:82px }
.create-field .length-cell input { width:76px }
.table-tool .manager-body .create-primary { display:flex;align-items:center;gap:3px }
.create-field .create-primary img { opacity:.45 }
.create-field .create-primary input:checked + img { opacity:1 }
.create-key th[scope=row] { padding:6px 10px }
.create-key input { width:100% }
</style>
