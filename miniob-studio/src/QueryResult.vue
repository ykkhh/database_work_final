<script setup>
import { computed } from 'vue'
import { CircleAlert, Terminal } from 'lucide-vue-next'

const props = defineProps({
  item: { type: Object, required: true },
  compact: Boolean,
})

const source = computed(() => ({
  miniob: 'SenseDB 返回的错误',
  gateway: '请求校验错误',
  connection: '连接错误',
})[props.item.diagnostic?.source])
const errorMessage = computed(() => props.item.diagnostic?.position
  ? props.item.error.replace(/^(SQL_SYNTAX) > line \d+, column \d+: /, '$1 > ')
  : props.item.error)
const mysqlSyntaxError = computed(() => props.item.error?.startsWith('SQL_SYNTAX') &&
  /\b(?:AUTO_INCREMENT|ENGINE\s*=\s*InnoDB|FOREIGN\s+KEY)\b/i.test(props.item.sql ?? ''))
const pasteFormattingError = computed(() =>
  /(?:^|\n)[\t ]*(?:\\--|&#x20;)|\\[\t ]*\r?\n/i.test(props.item.sql ?? ''))
</script>

<template>
  <div v-if="item.error" :class="compact ? 'statement-message' : 'empty'" role="alert">
    <div v-if="!compact" class="empty-icon failure"><CircleAlert :size="24" /></div>
    <strong v-if="!compact">执行失败</strong>
    <p v-if="source">
      {{ source }}
      <span v-if="item.diagnostic.position"> · 提交的 SQL 第 {{ item.diagnostic.position.line }} 行，第 {{ item.diagnostic.position.column }} 列</span>
    </p>
    <p>{{ errorMessage }}</p>
    <p v-if="mysqlSyntaxError">这条语句含有当前 SenseDB 不支持的 MySQL 语法。</p>
    <p v-if="pasteFormattingError">粘贴内容含有富文本转义，请复制纯文本 SQL。</p>
    <pre v-if="item.sql" class="failed-sql" aria-label="失败的 SQL" tabindex="0">{{ item.sql }}</pre>
  </div>
  <div v-else-if="item.columns?.length" class="grid-scroll" tabindex="0" aria-label="查询结果表">
    <table>
      <thead><tr><th scope="col" class="row-number">#</th><th v-for="(column, index) in item.columns" :key="index" scope="col">{{ column }}</th></tr></thead>
      <tbody>
        <tr v-for="(row, index) in item.rows" :key="index">
          <th scope="row" class="row-number">{{ index + 1 }}</th>
          <td v-for="(cell, cellIndex) in row" :key="cellIndex">
            <span v-if="cell === null" class="null">NULL</span>
            <span v-else>{{ cell }}</span>
          </td>
        </tr>
      </tbody>
    </table>
    <p v-if="!item.rows.length" class="zero-rows">查询返回 0 行。</p>
  </div>
  <div v-else-if="!compact" class="empty" role="status">
    <div class="empty-icon success"><Terminal :size="24" /></div><strong>执行成功</strong>
    <p v-if="item.message && !['SUCCESS', '执行成功'].includes(item.message)">{{ item.message }}</p>
  </div>
  <p v-else-if="item.message && !['SUCCESS', '执行成功'].includes(item.message)" class="statement-message">{{ item.message }}</p>
</template>
