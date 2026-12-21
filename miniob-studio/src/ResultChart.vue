<script setup>
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { init, use } from 'echarts/core'
import { PieChart, BarChart, HeatmapChart, LineChart, ScatterChart } from 'echarts/charts'
import { LegendComponent, TitleComponent, MarkPointComponent, MarkLineComponent, DataZoomComponent, GridComponent, ToolboxComponent, TooltipComponent, VisualMapComponent } from 'echarts/components'
import { SVGRenderer } from 'echarts/renderers'
import { chartAxes, chartLabels, chartOptions } from '../shared/result-charts.js'

use([PieChart, BarChart, HeatmapChart, LineChart, ScatterChart, LegendComponent, TitleComponent, MarkPointComponent, MarkLineComponent, DataZoomComponent, GridComponent, ToolboxComponent, TooltipComponent, VisualMapComponent, SVGRenderer])

const props = defineProps({
  schema: { type: Object, required: true },
  rowCount: { type: Number, required: true },
  truncated: Boolean,
  requested: { type: Object, required: true },
})

const plot = ref(null)
const error = ref(false)
const type = computed(() => props.requested.type)
const axes = computed(() => chartAxes(props.schema, type.value))
const xField = computed(() => axes.value.xFields.find(field => field.index === props.requested.x))
const yField = computed(() => axes.value.yFields.find(field => field.index === props.requested.y))
const correlationLimited = computed(() => type.value === 'heatmap' && props.schema.varying.length > 12)
const heading = computed(() => {
  if (props.requested.title) return props.requested.title
  if (type.value === 'heatmap') return '数值字段之间的相关性'
  if (type.value === 'histogram') return xField.value?.name + ' 的分布'
  return `按 ${xField.value?.name} 查看 ${yField.value?.name}`
})
const tall = computed(() => type.value === 'bar' && xField.value?.kind === 'category' && props.rowCount <= 20
  ? Math.max(225, 65 + 23 * props.rowCount) : undefined)
let chart
let observer

function draw() {
  const element = plot.value
  if (!element?.clientWidth) return
  try {
    chart ??= init(element, null, { renderer: 'svg' })
    const option = chartOptions(type.value, xField.value, yField.value, props.schema, props.rowCount, props.requested, element.clientWidth < 520)
    option.toolbox = {
      right: 12, top: 4, itemSize: 13,
      feature: {
        ...(!['heatmap','donut'].includes(type.value) ? { dataZoom: { title: { zoom: '框选放大', back: '还原缩放' } } } : {}),
        saveAsImage: { title: '下载图表', name: heading.value },
      },
    }
    option.animation = !window.matchMedia('(prefers-reduced-motion: reduce)').matches
    chart.setOption(option, { notMerge: true })
    error.value = false
  } catch {
    error.value = true
  }
}

onMounted(() => {
  draw()
  observer = new ResizeObserver(() => {
    if (!plot.value?.clientWidth) return
    if (chart) {
      const narrow = width => width < 520
      const changed = narrow(chart.getWidth()) !== narrow(plot.value.clientWidth)
      chart.resize()
      if (changed) draw()
    }
    else draw()
  })
  observer.observe(plot.value)
})
watch([type, xField, yField, () => props.schema, () => props.rowCount], draw, { flush: 'post' })
onBeforeUnmount(() => {
  observer?.disconnect()
  chart?.dispose()
})
</script>

<template>
  <figure class="result-chart" :aria-label="chartLabels[type]">
    <figcaption><strong>{{ heading }}</strong><span>{{ chartLabels[type] }} / {{ rowCount }} 行{{ truncated ? '（部分结果）' : '' }}</span></figcaption>
    <p v-if="error" class="chart-note" role="alert">图表渲染失败。可以查看 JSON 或重新提问。</p>
    <div ref="plot" class="chart-plot" :style="{ height: tall ? tall + 'px' : undefined }"></div>
    <p v-if="truncated || correlationLimited" class="chart-note">
      <span v-if="truncated">图表基于当前返回的 {{ rowCount }} 行。</span>
      <span v-if="correlationLimited">热力图显示前 12 个有变化的数值字段。</span>
    </p>
  </figure>
</template>

<style scoped>
.result-chart { margin: 0; min-width: 0; }
figcaption { display: flex; flex-wrap: wrap; align-items: baseline; justify-content: space-between; gap: 5px 12px; padding: 18px 18px 4px; }
figcaption strong { font-size: 18px; color: var(--navy); overflow-wrap: anywhere; }
figcaption span { color: var(--muted); font-size: 12px; }
.chart-plot { width: 100%; height: clamp(310px, 42vh, 430px); }
.chart-note { padding: 6px 10px 10px; color: var(--muted); font-size: 12px; }
</style>
