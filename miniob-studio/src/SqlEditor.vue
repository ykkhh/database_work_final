<script setup>
import { onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { basicSetup, EditorView } from 'codemirror'
import { sql } from '@codemirror/lang-sql'
import { Prec } from '@codemirror/state'

const props = defineProps({ modelValue: { type: String, required: true } })
const emit = defineEmits(['update:modelValue', 'run'])
const mount = ref()
let editor

onMounted(() => {
  editor = new EditorView({
    doc: props.modelValue,
    parent: mount.value,
    extensions: [
      basicSetup,
      sql(),
      EditorView.lineWrapping,
      EditorView.contentAttributes.of({ 'aria-label': 'SQL 编辑器', spellcheck: 'false' }),
      EditorView.updateListener.of(update => {
        if (update.docChanged) emit('update:modelValue', update.state.doc.toString())
      }),
      Prec.highest(EditorView.domEventHandlers({
        keydown(event) {
          if ((event.ctrlKey || event.metaKey) && event.key === 'Enter') {
            event.preventDefault()
            emit('run')
            return true
          }
          return false
        },
      })),
    ],
  })
})

watch(() => props.modelValue, value => {
  if (editor && editor.state.doc.toString() !== value) {
    editor.dispatch({ changes: { from: 0, to: editor.state.doc.length, insert: value } })
  }
})

onBeforeUnmount(() => editor?.destroy())
defineExpose({
  selection: () => {
    if (!editor) return ''
    const { from, to } = editor.state.selection.main
    return editor.state.sliceDoc(from, to)
  },
})
</script>

<template>
  <div ref="mount" class="editor-mount"></div>
</template>
