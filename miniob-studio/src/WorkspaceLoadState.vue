<script setup>
defineProps({ error: Error })
</script>

<template>
  <div class="workspace-load-state" :role="error ? 'alert' : 'status'">
    <template v-if="error">
      <strong>页面加载失败</strong>
      <p>请先复制需要保留的 SQL，再刷新页面。</p>
    </template>
    <p v-else>正在加载页面…</p>
  </div>
</template>

<style scoped>
.workspace-load-state { padding: 24px; color: var(--muted); font-size: 14px; line-height: 1.7; }
.workspace-load-state strong { color: var(--danger); }
</style>
