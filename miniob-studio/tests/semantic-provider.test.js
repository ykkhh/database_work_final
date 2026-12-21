import assert from 'node:assert/strict'
import { once } from 'node:events'
import { test } from 'node:test'
import { createSemanticProvider } from '../server/semantic-provider.js'

const config = { key: 'test-key', model: 'deepseek-flash', revision: 'test-revision' }
const rows = [{ id: 44, text: '包裹已签收' }, { id: 13, text: '包装已经损坏' }]

function completion(content, usage, fields = {}) {
  return Response.json({
    choices: [{ finish_reason: 'stop', message: { role: 'assistant', content } }],
    usage,
    ...fields,
  })
}

async function start(t, options) {
  const server = createSemanticProvider({ loadConfig: async () => config, ...options })
  server.listen(0, '127.0.0.1')
  await once(server, 'listening')
  t.after(() => new Promise(resolve => server.close(resolve)))
  const base = `http://127.0.0.1:${server.address().port}/semantic/v1`

  function getModel(headers = {}) {
    return fetch(`${base}/model`, { headers: { 'X-MiniOB-Semantic': '1', ...headers } })
  }

  function classify(identity, overrides = {}) {
    return fetch(`${base}/classify`, {
      method: 'POST',
      headers: { 'X-MiniOB-Semantic': '1', 'Content-Type': 'application/json' },
      body: JSON.stringify({ identity, rows, rule: '是否为商品运输投诉', max_output_tokens: 256, ...overrides }),
    })
  }

  return { getModel, classify }
}

test('uses JSON mode and the requested cap, preserves UTF-8 text and aligns verdicts by ID', async t => {
  const { getModel, classify } = await start(t, {
    request: async (resolvedConfig, request, signal) => {
      assert.deepEqual(resolvedConfig, config)
      assert.equal(signal.aborted, false)
      assert.deepEqual(request.response_format, { type: 'json_object' })
      assert.deepEqual(request.thinking, { type: 'disabled' })
      assert.equal(request.max_tokens, 256)
      assert.deepEqual(JSON.parse(request.messages[1].content), { rule: '是否为商品运输投诉', rows })
      return completion('{"results":[[13,true],[44,false]]}', { prompt_tokens: 180, completion_tokens: 22 })
    },
  })
  const { identity } = await (await getModel()).json()
  assert.match(identity, /^[0-9a-f]{64}$/)
  const result = await classify(identity)
  assert.equal(result.status, 200)
  assert.deepEqual(await result.json(), {
    identity,
    verdicts: [{ id: 44, matched: false }, { id: 13, matched: true }],
    usage: { input_tokens: 180, output_tokens: 22 },
    charged_output_tokens: 22,
  })
})

test('reports unknown usage and charges the full cap', async t => {
  const { getModel, classify } = await start(t, {
    request: async () => completion('{"results":[[13,true],[44,false]]}'),
  })
  const { identity } = await (await getModel()).json()
  const result = await classify(identity, { max_output_tokens: 100 })
  assert.equal(result.status, 200)
  const data = await result.json()
  assert.equal(data.usage, null)
  assert.equal(data.charged_output_tokens, 100)
})

test('rejects missing, duplicate, unrequested, or malformed verdicts and inconsistent usage', async t => {
  let response
  const { getModel, classify } = await start(t, { request: async () => response })
  const { identity } = await (await getModel()).json()
  for (const content of [
    '{"results":[[44,true]]}',
    '{"results":[[44,true],[44,false]]}',
    '{"results":[[44,true],[45,false]]}',
    '{"results":[[44,"true"],[13,false]]}',
    '{"results":[[44,true],[13,false]],"results":[[44,false],[13,true]]}',
    '```json\n{"results":[[44,true],[13,false]]}\n```',
    '',
  ]) {
    response = completion(content)
    const result = await classify(identity)
    assert.equal(result.status, 502)
    assert.deepEqual(await result.json(), { error: 'invalid_deepseek_response' })
  }
  const valid = '{"results":[[44,true],[13,false]]}'
  response = completion(valid, { prompt_tokens: 150, completion_tokens: 257 })
  assert.equal((await classify(identity)).status, 502)
  response = completion(valid, { completion_tokens: 256 })
  assert.equal((await classify(identity)).status, 502)

  response = completion('', undefined, { choices: [{ finish_reason: 'length' }] })
  const truncated = await classify(identity)
  assert.equal(truncated.status, 422)
  assert.deepEqual(await truncated.json(), { error: 'output_budget_exhausted' })
})

test('checks local origin, batch limits and cached model identity before calling DeepSeek', async t => {
  let calls = 0
  const { getModel, classify } = await start(t, { request: async () => { calls++ } })
  assert.equal((await getModel({ Origin: 'http://example.test' })).status, 403)
  assert.equal((await getModel({ 'X-MiniOB-Semantic': '0' })).status, 403)
  const { identity } = await (await getModel()).json()
  for (const overrides of [
    { rows: [] },
    { rows: [rows[0], rows[0]] },
    { rows: Array.from({ length: 17 }, (_, id) => ({ id, text: '' })) },
    { rows: [{ id: 0, text: '汉'.repeat(1366) }] },
    { rows: [{ id: 0, text: '\ud800' }] },
    { rule: '汉'.repeat(342) },
    { max_output_tokens: 513 },
  ]) {
    assert.equal((await classify(identity, overrides)).status, 400)
  }
  assert.equal((await classify(identity, { rows: [{ id: 0, text: 'a'.repeat(410000) }] })).status, 413)
  assert.equal((await classify('0'.repeat(64))).status, 409)
  assert.equal(calls, 0)
})

test('refreshes the cache namespace when the backend fingerprint or configured revision changes', async t => {
  let fingerprint = 'backendA'
  let revision = 'revisionA'
  const { getModel, classify } = await start(t, {
    loadConfig: async () => ({ ...config, revision }),
    request: async () => completion('{"results":[[13,true],[44,false]]}', undefined, { system_fingerprint: fingerprint }),
  })
  const initial = (await (await getModel()).json()).identity
  assert.equal((await classify(initial)).status, 200)
  fingerprint = 'backendB'
  assert.equal((await classify(initial)).status, 409)
  const next = (await (await getModel()).json()).identity
  assert.notEqual(initial, next)
  assert.equal((await classify(next)).status, 200)
  revision = 'revisionB'
  assert.equal((await classify(next)).status, 409)
  assert.notEqual((await (await getModel()).json()).identity, next)
})

test('aborts timed-out DeepSeek calls, limits concurrency, and sends no verdicts on error', async t => {
  let calls = 0
  let allStarted
  const started = new Promise(resolve => { allStarted = resolve })
  const { getModel, classify } = await start(t, {
    timeoutMs: 500,
    request: async (resolvedConfig, request, signal) => new Promise((resolve, reject) => {
      if (++calls === 4) allStarted()
      signal.addEventListener('abort', () => reject(signal.reason), { once: true })
    }),
  })
  const { identity } = await (await getModel()).json()
  const requests = Array.from({ length: 4 }, () => classify(identity))
  await started
  const overflow = await classify(identity)
  assert.equal(overflow.status, 429)
  assert.deepEqual(await overflow.json(), { error: 'provider_busy' })
  for (const response of await Promise.all(requests)) {
    assert.equal(response.status, 504)
    assert.deepEqual(await response.json(), { error: 'deepseek_timeout' })
  }
  assert.equal(calls, 4)
})

test('reports missing credentials and upstream auth and rate-limit failures', async t => {
  let available = false
  let status = 401
  const { getModel, classify } = await start(t, {
    loadConfig: async () => {
      if (!available) throw new Error('credential missing')
      return config
    },
    request: async () => new Response('upstream details', { status }),
  })
  const unavailable = await getModel()
  assert.equal(unavailable.status, 503)
  assert.deepEqual(await unavailable.json(), { error: 'deepseek_configuration_unavailable' })
  available = true
  const { identity } = await (await getModel()).json()
  const unauthorized = await classify(identity)
  assert.equal(unauthorized.status, 502)
  assert.deepEqual(await unauthorized.json(), { error: 'deepseek_auth' })
  status = 429
  const limited = await classify(identity)
  assert.equal(limited.status, 429)
  assert.deepEqual(await limited.json(), { error: 'deepseek_rate_limit' })
})
