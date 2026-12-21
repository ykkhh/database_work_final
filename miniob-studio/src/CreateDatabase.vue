<script setup>
import { ref } from 'vue'
import { Plus, X } from 'lucide-vue-next'

const props = defineProps({ create: { type: Function, required: true } })
const dialog = ref()
const name = ref('')
const error = ref('')
const pending = ref(false)

function open() {
  name.value = ''
  error.value = ''
  dialog.value.showModal()
}

async function submit() {
  if (pending.value) return
  pending.value = true
  error.value = ''
  try {
    await props.create(name.value)
    dialog.value.close()
  } catch (failure) {
    error.value = failure.message
  } finally {
    pending.value = false
  }
}

defineExpose({ open })
</script>

<template>
  <dialog ref="dialog" class="create-dialog database-dialog" aria-labelledby="create-database-title" @cancel="pending && $event.preventDefault()">
    <form @submit.prevent="submit">
      <div class="dialog-heading">
        <h2 id="create-database-title">新建数据库</h2>
        <button class="icon-button" type="button" aria-label="关闭新建数据库" :disabled="pending" @click="dialog.close()"><X :size="18" /></button>
      </div>
      <label class="table-name">数据库名称
        <input v-model="name" required pattern="[A-Za-z_][A-Za-z0-9_]*" placeholder="例如 course_demo" :disabled="pending" autofocus>
      </label>
      <p v-if="error" class="form-error" role="alert">{{ error }}</p>
      <div class="dialog-actions database-actions">
        <button class="button" type="button" :disabled="pending" @click="dialog.close()">取消</button>
        <button class="button run-button" type="submit" :disabled="pending"><Plus :size="16" /> {{ pending ? '创建中' : '创建数据库' }}</button>
      </div>
    </form>
  </dialog>
</template>
