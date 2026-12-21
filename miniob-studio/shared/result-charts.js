const ink = '#273e49'
const teal = '#087c70'
const rust = '#b05b42'
const chartColors = { bar: teal, line: '#3467b4', scatter: '#7858ac', histogram: '#ad731b' }
const numberLabel = new Intl.NumberFormat('zh-CN', { maximumSignificantDigits: 17 })

export const chartLabels = {
  area: '面积图', donut: '环形图', combo: '组合图', bar: '柱状图', line: '折线图', scatter: '散点图', histogram: '直方图', heatmap: '相关性热力图',
}

function numericValue(value) {
  if (typeof value === 'number' && Number.isFinite(value)) return value
  if (typeof value === 'string' && /^[+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?$/i.test(value.trim()) &&
      Number.isFinite(Number(value))) return Number(value)
  return null
}

function isDate(value) {
  return typeof value === 'string' && /^\d{4}-\d{2}-\d{2}(?:[ T].+)?$/.test(value) &&
    Number.isFinite(Date.parse(value))
}

export function describeResult({ columns, rows }) {
  const fields = columns.map((name, index) => {
    const values = rows.map(row => row[index] ?? null)
    const present = values.filter(value => value !== null && value !== '')
    const numbers = values.map(numericValue)
    let kind = 'category'
    if (present.length && present.every(value => numericValue(value) !== null)) kind = 'numeric'
    else if (present.length && present.every(isDate)) kind = 'date'
    return {
      index, name, kind, varies: kind === 'numeric' && new Set(numbers.filter(value => value !== null)).size > 1,
      values: kind === 'numeric' ? numbers : values,
    }
  })
  const numeric = fields.filter(field => field.kind === 'numeric')
  const varying = numeric.filter(field => field.varies)
  const dates = fields.filter(field => field.kind === 'date')
  const categories = fields.filter(field => field.kind === 'category')
  const types = []
  if (numeric.length) types.push('bar', 'line', 'histogram')
  if (numeric.length && fields.length > 1) types.push('area', 'donut')
  if (numeric.length >= 2) types.push('scatter')
  if (numeric.length >= 2 && fields.length >= 3) types.push('combo')
  if (varying.length >= 2) types.push('heatmap')
  return { fields, numeric, varying, dates, categories, types }
}

export function chartAxes(schema, type) {
  if (type === 'heatmap') return { xFields: [], yFields: [] }
  if (type === 'histogram') return { xFields: schema.numeric, yFields: [] }
  if (type === 'donut' || type === 'combo') return { xFields: schema.fields, yFields: schema.numeric }
  if (type === 'scatter') return { xFields: schema.numeric, yFields: schema.numeric }
  const rowNumber = { index: -1, name: '行号', kind: 'numeric' }
  const dimensions = type === 'bar'
    ? [...schema.categories, ...schema.dates, ...schema.numeric]
    : [...schema.dates, ...schema.numeric, ...schema.categories]
  return { xFields: [...dimensions, rowNumber], yFields: schema.numeric }
}

function correlation(left, right) {
  const pairs = left.flatMap((value, index) =>
    value !== null && right[index] !== null ? [[value, right[index]]] : [])
  if (pairs.length < 2) return null
  const maxX = Math.max(...pairs.map(([x]) => Math.abs(x))) || 1
  const maxY = Math.max(...pairs.map(([, y]) => Math.abs(y))) || 1
  const meanX = pairs.reduce((sum, [x]) => sum + x / maxX, 0) / pairs.length
  const meanY = pairs.reduce((sum, [, y]) => sum + y / maxY, 0) / pairs.length
  let xx = 0, yy = 0, xy = 0
  for (const [x, y] of pairs) {
    const dx = x / maxX - meanX
    const dy = y / maxY - meanY
    xx += dx * dx
    yy += dy * dy
    xy += dx * dy
  }
  const scale = Math.sqrt(xx * yy)
  return scale ? Math.max(-1, Math.min(1, xy / scale)) : null
}

function categoryAxis(labels) {
  return {
    type: 'category',
    data: labels,
    axisTick: { show: false },
    axisLabel: { overflow: 'truncate', width: 112, hideOverlap: true },
  }
}

function histogramLabel(value) {
  // Preserve distinct monetary amounts, but keep very large/small exponents compact.
  const text = String(value)
  return text.includes('e') ? text : numberLabel.format(value)
}

function histogramBoundary(min, max, size) {
  // Interpolate ordinary decimal amounts in integer units. For example the
  // midpoint of 0.1 and 0.5 should be 0.3, not 0.30000000000000004.
  const places = value => String(value).split('.')[1]?.length ?? 0
  const scale = 10 ** Math.max(places(min), places(max))
  const low = Math.round(min * scale)
  const high = Math.round(max * scale)
  if (Number.isSafeInteger(low * size) && Number.isSafeInteger(high * size) &&
      low / scale === min && high / scale === max) {
    return i => ((size - i) * low + i * high) / (size * scale)
  }
  // Opposite finite extremes can overflow when subtracted.
  const span = max - min
  if (Number.isFinite(span)) return i => min + span * (i / size)
  return i => min * (1 - i / size) + max * (i / size)
}

function histogram(values, format = histogramLabel) {
  const numbers = values.filter(value => value !== null)
  const min = Math.min(...numbers)
  const max = Math.max(...numbers)
  if (min === max) return { labels: [format(min)], counts: [numbers.length] }

  const size = Math.min(24, Math.ceil(Math.sqrt(numbers.length)))
  const boundary = histogramBoundary(min, max, size)
  const edges = [min]
  for (let i = 1; i < size; i++) {
    const edge = boundary(i)
    // Adjacent floating-point values may have no representable point between them.
    if (edge > edges.at(-1) && edge < max) edges.push(edge)
  }
  edges.push(max)
  const counts = Array(edges.length - 1).fill(0)
  for (const value of numbers) {
    // Use the displayed boundaries for [left, right), including max in the last bin.
    let bin = 0
    while (bin < counts.length - 1 && value >= edges[bin + 1]) bin++
    counts[bin]++
  }
  const ticks = edges.map(format)
  const labels = counts.map((_, i) => `[${ticks[i]}, ${ticks[i + 1]}${i === counts.length - 1 ? ']' : ')'}`)
  return { labels, counts }
}

const palette = ['#087f78', '#476ad1', '#efa84a', '#9164c8', '#e37156', '#47b7bd', '#b55f8b', '#789452', '#566784', '#92cbbb', '#d89774', '#aa9ddc']
const gradient = (from, to, horizontal = false) => ({
  type: 'linear', x: 0, y: 0, x2: horizontal ? 1 : 0, y2: horizontal ? 0 : 1,
  colorStops: [{ offset: 0, color: from }, { offset: 1, color: to }],
})

const currency = new Intl.NumberFormat('zh-CN', { style: 'currency', currency: 'CNY' })
const decimal = new Intl.NumberFormat('zh-CN', { maximumFractionDigits: 4 })

// Convert only the display copy. COUNT(price_cents) is a count, not money.
function displayField(field, label, format) {
  if (!field) return null
  const cents = /^(?:(?:sum|avg|min|max)\(\s*)?[\w.]+_cents\s*\)?$/i.test(field.name)
  const unit = cents ? 'cents' : format
  const money = unit === 'cents' || unit === 'yuan'
  const ratio = unit === 'ratio'
  const convert = value => value == null ? null : unit === 'cents' ? value / 100 : ratio ? value * 100 : value
  const values = field.kind !== 'numeric' ? field.values : field.values.map(convert)
  const print = value => value == null ? '—' : money ? currency.format(value) : decimal.format(value) + (ratio ? '%' : '')
  const tick = value => {
    const size = Math.abs(value)
    const factor = size >= 1e8 ? 1e8 : size >= 1e4 ? 1e4 : 1
    return (money ? '¥' : '') + decimal.format(value / factor) + (factor === 1e8 ? '亿' : factor === 1e4 ? '万' : '') + (ratio ? '%' : '')
  }
  return { ...field, name: label || field.name, values, print, tick, money, ratio, convert }
}

function trend(points) {
  const valid = points.filter(([x,y]) => x != null && y != null)
  if (valid.length < 3) return
  const mean = i => valid.reduce((sum, p) => sum + p[i] / valid.length, 0)
  const x = mean(0), y = mean(1)
  const slope = valid.reduce((sum,[a,b]) => sum + (a-x)*(b-y),0) /
    valid.reduce((sum,[a]) => sum + (a-x)**2,0)
  if (!Number.isFinite(slope)) return
  const xs = valid.map(p => p[0])
  return [Math.min(...xs), Math.max(...xs)].map(a => ({ coord: [a, y + slope*(a-x)] }))
}

export function chartOptions(type, xField, yField, schema, rowCount, config = {}, narrow = false) {
  const grid = { left: 16, right: 22, top: 54, bottom: 50, outerBoundsMode: 'same' }
  const option = {
    color: [chartColors[type] ?? teal],
    animationDuration: 450,
    textStyle: { color: ink, fontFamily: 'system-ui, sans-serif' },
    grid,
    tooltip: {
      trigger: 'item', renderMode: 'richText', confine: true,
      backgroundColor: '#17353c', borderColor: '#17353c', textStyle: { color: '#fff' },
    },
  }
  const valueAxis = field => ({
    type: 'value', name: field.name, nameLocation: 'end', nameGap: 12,
    nameTextStyle: { align: 'left', fontSize: 11, color: '#516b79' },
    nameTruncate: { maxWidth: narrow ? 90 : 160 },
    axisLabel: { hideOverlap: true, formatter: field.tick },
    splitLine: { lineStyle: { color: '#dee8ed', type: 'dashed' } },
  })
  if (type === 'heatmap') {
    const fields = schema.varying.slice(0, 12)
    const labels = fields.map(field => field.name)
    const data = fields.flatMap((left, y) => fields.flatMap((right, x) => {
      const value = correlation(left.values, right.values)
      return value === null ? [] : [{ name: left.name + ' / ' + right.name, value: [x, y, value],
        label: { color: Math.abs(value) > 0.65 ? '#fff' : ink } }]
    }))
    option.tooltip.formatter = ({ name, value }) => name + '\n相关系数 ' + value[2].toFixed(2)
    return {
      ...option, grid: { ...grid, bottom: 74 },
      xAxis: categoryAxis(labels), yAxis: { ...categoryAxis(labels), inverse: true },
      visualMap: { min: -1, max: 1, orient: 'horizontal', left: 'center', bottom: 8,
        itemWidth: 10, itemHeight: 130, calculable: true, precision: 2,
        inRange: { color: ['#674ab3', '#f2f6fb', '#007871'] } },
      series: [{ type: 'heatmap', data, itemStyle: { borderWidth: 2, borderColor: '#fff', borderRadius: 5 },
        label: { show: fields.length <= (narrow ? 4 : 9), formatter: p => p.value[2].toFixed(2) } }],
    }
  }

  const X = displayField(xField, config.xLabel, config.xFormat)
  const Y = displayField(yField, config.yLabel, config.yFormat)
  const x = X.index === -1 ? Array.from({ length: rowCount }, (_, index) => index + 1) : X.values
  const bottomAxis = axis => ({ ...axis, name: X.name, nameLocation: 'middle', nameGap: 32 })
  if (type === 'histogram') {
    // Keep binning in the original units so conversion never shifts a boundary.
    const { labels, counts } = histogram(xField.values)
    const displayed = histogram(xField.values, edge => histogramLabel(X.convert(edge))).labels
    const axis = bottomAxis(categoryAxis(labels))
    axis.axisLabel.formatter = (_, index) => displayed[index]
    option.tooltip.formatter = p => displayed[p.dataIndex] + '\n频数 ' + p.value
    const name = X.name + (X.money ? '（元）' : X.ratio ? '（%）' : '')
    return {
      ...option, xAxis: { ...axis, name },
      yAxis: { ...valueAxis({name:'频数'}), minInterval: 1 },
      series: [{ name: '频数', type: 'bar', data: counts, barCategoryGap: '5%',
        label: { show: counts.length <= 12, position: 'top', color: ink },
        itemStyle: { color: gradient('#da8826','#f7d99e'), borderRadius: [5,5,0,0] } }],
    }
  }

  const pairs = x.map((value, index) => [value, Y.values[index], index])
    .filter(([value]) => X.kind === 'category' || value !== null || type === 'donut')
  const date = X.kind === 'date'
  if (date && type === 'combo') pairs.sort((a,b) => Date.parse(a[0])-Date.parse(b[0]))
  const labels = pairs.map(([value]) => String(value ?? 'NULL'))
  if (type === 'donut') {
    const total = Y.values.reduce((sum,value) => sum + value, 0)
    const center = narrow ? ['50%', '40%'] : ['37%', '51%']
    const text = Y.print(total)
    return {
      ...option, color: palette,
      title: { text, subtext: Y.name + '合计', left: center[0], top: center[1], textAlign: 'center', textVerticalAlign: 'middle',
        itemGap: 4, padding: 0, textStyle: { fontSize: Math.min(24, 190 / text.length), color: ink }, subtextStyle: { color: '#536b7b' } },
      legend: { ...(narrow ? { bottom: 18, left: 'center', width: '92%' } : { right: '9%', top: 'middle', orient: 'vertical', height: '78%' }),
        type: 'scroll', selectedMode: false, icon: 'circle', itemHeight: 10, itemWidth: 10, itemGap: narrow ? 12 : 9,
        formatter: name => name + '   ' + (Y.values[labels.indexOf(name)] / total * 100).toFixed(1) + '%' },
      tooltip: { ...option.tooltip, formatter: p => p.name + '\n' + Y.print(p.value) + '  ·  ' + p.percent + '%' },
      series: [{ type: 'pie', radius: narrow ? ['43%','62%'] : ['54%','80%'], center,
        data: labels.map((name,i) => ({ name, value: Y.values[i] })), label: { show: false },
        itemStyle: { borderRadius: 5, borderColor: '#fff', borderWidth: 2 }, emphasis: { scaleSize: 5 } }],
    }
  }

  if (type === 'combo') {
    const second = displayField(schema.fields[config.y2], config.y2Label, config.y2Format)
    return {
      ...option, grid: { ...grid, top: 75 },
      legend: { top: 8, left: 12, itemWidth: 16, itemHeight: 8 },
      tooltip: { ...option.tooltip, trigger: 'axis' },
      xAxis: bottomAxis(categoryAxis(labels)),
      yAxis: [{...valueAxis(Y), name:''}, {...valueAxis(second), name:'', splitLine:{show:false}}],
      series: [
        { type:'bar', name:Y.name, data:pairs.map(p => p[1]), barMaxWidth:36, tooltip:{valueFormatter:Y.print},
          itemStyle:{ color:gradient('#30ac9b','#bee6db'), borderRadius:[5,5,0,0] } },
        { type:'line', name:second.name, yAxisIndex:1, data:pairs.map(p => second.values[p[2]]),
          tooltip:{valueFormatter:second.print}, smooth:0.18, symbolSize:8, itemStyle:{color:'#465ac2'}, lineStyle:{width:3} },
      ],
    }
  }
  if (type === 'bar') {
    const horizontal = X.kind === 'category' && pairs.length <= 20
    const categories = categoryAxis(labels)
    const values = valueAxis(Y)
    const peak = Math.max(...Y.values.filter(v => v != null))
    const data = pairs.map(([, value], index) => ({
      name: labels[index], value,
      itemStyle: { color: value < 0 ? rust : value === peak ? '#006b64' : gradient('#4bb7aa','#8ad7ca',horizontal),
        borderRadius: horizontal ? value < 0 ? [5,0,0,5] : [0,5,5,0] : value < 0 ? [0,0,5,5] : [5,5,0,0] },
      label: { position: horizontal ? value < 0 ? 'left' : 'right' : value < 0 ? 'bottom' : 'top', fontWeight: value === peak ? 700 : 400 },
    }))
    if (horizontal) {
      grid.bottom = 32
      grid.right = narrow ? 80 : 96
      values.name = ''
      categories.axisLabel.width = narrow ? 60 : 112
    }
    return {
      ...option, tooltip: { ...option.tooltip, valueFormatter:Y.print },
      xAxis: horizontal ? values : bottomAxis(categories),
      yAxis: horizontal ? { ...categories, inverse: true } : values,
      series: [{ name:Y.name, type:'bar', data, barMaxWidth:22, labelLayout:{hideOverlap:true},
        label: { show:pairs.length <= 20, color:ink, formatter:p => p.value == null ? '' : narrow && !Y.money ? Y.tick(p.value) : Y.print(p.value) } }],
    }
  }

  const categorical = X.kind === 'category'
  const points = pairs.map(([a,b], i) => [categorical ? i : date ? Date.parse(a) : a, b])
  const line = type === 'line' || type === 'area'
  if (line && !categorical) points.sort(([left], [right]) => left - right)
  option.tooltip.formatter = ({ value }) => {
    const label = categorical ? labels[value[0]] : date ? new Date(value[0]).toLocaleDateString('zh-CN') : X.print(value[0])
    return X.name + '  ' + label + '\n' + Y.name + '  ' + Y.print(value[1])
  }
  const fit = line ? null : trend(points)
  const peak = Math.max(...points.map(p => p[1] ?? -Infinity))
  const peakIndex = points.findIndex(p => p[1] === peak)
  const align = peakIndex < points.length / 2 ? 'left' : 'right'
  const color = type === 'area' ? teal : '#4169d8'
  return {
    ...option,
    xAxis: bottomAxis(categorical ? categoryAxis(labels) : date ? {type:'time', axisLabel:{hideOverlap:true}} : valueAxis(X)),
    yAxis: valueAxis(Y),
    series: [line ? {
      name:Y.name, type:'line', data:points, symbol:'circle', symbolSize:7, smooth:0.18, smoothMonotone:'x',
      lineStyle:{width:3,color}, itemStyle:{color,borderColor:'#fff',borderWidth:1.5}, showSymbol:points.length<=50,
      areaStyle: type === 'area' ? {color:gradient('#35baa9aa','#35baa908')} : undefined,
      markPoint:{symbol:'circle',symbolSize:10, data:[{type:'max',name:'峰值'}],
        label:{position:'top',align,color, fontWeight:700, formatter:p => '峰值 '+Y.print(p.value)}},
      markLine:{silent:true,precision:6,symbol:'none',lineStyle:{color:'#a66922',type:'dashed'},
        label:{position:'insideEndBottom',formatter:p => '均值 '+Y.print(p.value)},data:[{type:'average'}]},
    } : {
      name:Y.name,type:'scatter',data:points,symbolSize:points.length>100?7:14,
      itemStyle:{opacity:0.6,color:'#7758c6',borderColor:'#5937a2'},
      markLine:fit ? {silent:true,symbol:'none',label:{show:false},lineStyle:{color:'#7653be',width:2},data:[fit]} : undefined,
    }],
  }
}
