<template>
  <div class="manager-grid" tabindex="0" aria-label="字段表格">
    <table>
      <thead>
        <tr>
          <th scope="col">名称</th>
          <th scope="col">类型</th>
          <th scope="col">长度</th>
          <th scope="col">非空</th>
          <th scope="col">键</th>
          <th scope="col">引用字段</th>
          <th v-if="$slots.actions" scope="col"><slot name="actions" /></th>
        </tr>
      </thead>
      <tbody><slot /></tbody>
    </table>
  </div>
</template>
