import { readFile } from 'node:fs/promises'

export const DEEPSEEK_CHAT_URL = 'https://api.deepseek.com/chat/completions'
const localConfigPath = new URL('../.env.local', import.meta.url)

export async function deepseekConfig({ semantic = false } = {}) {
  const local = {}
  try {
    const file = await readFile(localConfigPath, 'utf8')
    for (const line of file.split(/\r?\n/)) {
      const entry = line.match(/^\s*(DEEPSEEK_API_KEY|DEEPSEEK_MODEL|DEEPSEEK_SEMANTIC_MODEL|DEEPSEEK_SEMANTIC_MODEL_REVISION)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^#]*?))\s*(?:#.*)?$/)
      if (entry) {
        const [, name, doubleQuoted, singleQuoted, bare] = entry
        local[name] = (doubleQuoted ?? singleQuoted ?? bare).trim()
      }
    }
  } catch (error) {
    if (error.code !== 'ENOENT') {
      throw Object.assign(new Error('无法读取 MiniOB Studio 的 .env.local，请检查文件权限。'), { status: 503 })
    }
  }
  const setting = name => process.env[name]?.trim() || local[name]
  const key = setting('DEEPSEEK_API_KEY')
  if (!key) {
    throw Object.assign(new Error('请在 miniob-studio/.env.local 中填写 DEEPSEEK_API_KEY。'), { status: 503 })
  }
  if (semantic) {
    const model = setting('DEEPSEEK_SEMANTIC_MODEL') || 'deepseek-flash'
    return { key, model, revision: setting('DEEPSEEK_SEMANTIC_MODEL_REVISION') }
  }
  const model = setting('DEEPSEEK_MODEL') || 'deepseek-flash'
  return { key, model }
}

export function requestDeepSeek({ key, model }, parameters, signal) {
  return fetch(DEEPSEEK_CHAT_URL, {
    method: 'POST',
    redirect: 'error',
    signal,
    headers: { Authorization: `Bearer ${key}`, 'Content-Type': 'application/json' },
    body: JSON.stringify({ ...parameters, model }),
  })
}

export async function completeChat(config, messages, tools, signal) {
  let response
  try {
    response = await requestDeepSeek(config, {
      thinking: { type: 'disabled' },
      ...(tools.length ? { tools, tool_choice: 'auto' } : {}),
      max_tokens: 2000,
      messages,
    }, signal)
    if (response.ok) {
      const data = await response.json()
      const choice = data.choices?.[0]
      const message = choice?.message
      if (choice?.finish_reason === 'stop' && typeof message?.content === 'string' && message.content.trim()) {
        return { content: message.content.trim().slice(0, 4000), toolCalls: [] }
      }
      if (choice?.finish_reason === 'tool_calls' && Array.isArray(message?.tool_calls) &&
          message.tool_calls.length > 0 && message.tool_calls.length <= 8 &&
          new Set(message.tool_calls.map(call => call?.id)).size === message.tool_calls.length &&
          message.tool_calls.every(call => typeof call?.id === 'string' && call.id &&
            call.type === 'function' && typeof call.function?.name === 'string' &&
            typeof call.function.arguments === 'string')) {
        return { content: message.content, toolCalls: message.tool_calls }
      }
      throw new Error('Invalid chat response')
    }
    await response.body?.cancel()
  } catch (error) {
    if (error.name === 'TimeoutError' || error.name === 'AbortError') {
      throw Object.assign(new Error('等待 DeepSeek 响应超时，请重试。'), { status: 504 })
    }
    const message = response?.ok ? 'DeepSeek 未返回可用的回复，请换一种问法重试。' : '无法连接 DeepSeek，请检查服务端网络。'
    throw Object.assign(new Error(message), { status: 502 })
  }
  const message = {
    401: 'DeepSeek 认证失败，请检查服务端 API 密钥。',
    402: 'DeepSeek 账户余额不足。',
    429: 'DeepSeek 请求过多，请稍后重试。',
  }[response.status] || `DeepSeek 请求失败（HTTP ${response.status}），请检查服务端模型配置或稍后重试。`
  throw Object.assign(new Error(message), { status: response.status === 429 ? 429 : 502 })
}
