<script setup>
import { computed } from 'vue'
import MarkdownIt from 'markdown-it'

const props = defineProps({ text: { type: String, required: true } })
const markdown = new MarkdownIt({ html: false, breaks: true }).disable('image')
const rendered = computed(() => markdown.render(props.text))
</script>

<template>
  <div class="assistant-markdown" v-html="rendered"></div>
</template>

<style scoped>
.assistant-markdown {
  min-width: 0;
  padding: 0 0 0 16px;
  border-left: 3px solid var(--brand);
  color: var(--navy);
  font-size: 14px;
  line-height: 1.75;
  overflow-wrap: anywhere;
}
.assistant-markdown :deep(p),
.assistant-markdown :deep(ul),
.assistant-markdown :deep(ol),
.assistant-markdown :deep(blockquote) { margin: 0 0 .8em; max-width: 72ch; }
.assistant-markdown :deep(h1),
.assistant-markdown :deep(h2),
.assistant-markdown :deep(h3) { font-size: 1.12em; letter-spacing: 0; margin: .9em 0 .35em; }
.assistant-markdown :deep(h4),
.assistant-markdown :deep(h5),
.assistant-markdown :deep(h6) { font-size: 1em; margin: .8em 0 .3em; }
.assistant-markdown :deep(:first-child) { margin-top: 0; }
.assistant-markdown > :deep(:last-child) { margin-bottom: 0; }
.assistant-markdown :deep(ul), .assistant-markdown :deep(ol) { padding-inline-start: 1.45em; }
.assistant-markdown :deep(li + li) { margin-top: .25em; }
.assistant-markdown :deep(a) { color: var(--link); }
.assistant-markdown :deep(blockquote) { padding: 5px 12px; border-left: 2px solid var(--line-strong); color: var(--muted); }
.assistant-markdown :deep(blockquote p:last-child) { margin: 0; }
.assistant-markdown :deep(pre) {
  padding: 10px 12px;
  margin: 0 0 .8em;
  overflow: auto;
  max-height: 270px;
  border-radius: 6px;
  background: var(--dark-panel);
  color: var(--on-dark);
  font: 13px/1.65 var(--mono);
}
.assistant-markdown :deep(:not(pre) > code) { background: var(--surface-muted); color: var(--navy); padding: .12em .35em; border-radius: 3px; font: .9em var(--mono); }
.assistant-markdown :deep(table) { display: block; max-width: 100%; overflow: auto; margin: 0 0 .8em; border-collapse: collapse; font: inherit; }
.assistant-markdown :deep(th),
.assistant-markdown :deep(td) { padding: 6px 11px; border: 1px solid var(--line); white-space: normal; }
.assistant-markdown :deep(th) { background: var(--surface-muted); font-weight: 650; }
</style>
