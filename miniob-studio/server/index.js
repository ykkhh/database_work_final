import { createServer } from 'node:http'
import { readFile } from 'node:fs/promises'
import { resolve, extname, sep } from 'node:path'
import { fileURLToPath } from 'node:url'
import { miniobApi } from './api.js'
import { startSemanticProvider } from './semantic-provider.js'

const root = fileURLToPath(new URL('../dist', import.meta.url))
const mime = { '.html': 'text/html', '.css': 'text/css', '.js': 'text/javascript', '.svg': 'image/svg+xml' }
const port = Number(process.env.WEB_PORT || 5173)

async function serve(req, res) {
  if (!['GET', 'HEAD'].includes(req.method)) {
    res.writeHead(405).end()
    return
  }
  try {
    const path = decodeURIComponent(new URL(req.url, 'http://localhost').pathname)
    const filename = resolve(root, path === '/' ? 'index.html' : '.' + path)
    if (!filename.startsWith(root + sep)) {
      res.writeHead(404).end()
      return
    }
    const bytes = await readFile(filename)
    const extension = extname(filename)
    res.writeHead(200, {
      'Content-Type': (mime[extension] || 'application/octet-stream') + '; charset=utf-8',
      ...(extension === '.html' ? { 'Cache-Control': 'no-cache' } : {}),
      'X-Content-Type-Options': 'nosniff',
    })
    res.end(req.method === 'HEAD' ? undefined : bytes)
  } catch {
    res.writeHead(404).end('请先运行 npm run build。')
  }
}

const semanticProvider = startSemanticProvider({ optional: true })
createServer((req, res) => miniobApi(req, res, () => serve(req, res)))
  .once('close', () => semanticProvider?.close())
  .listen(port, '127.0.0.1', () => console.log(`MiniOB Studio http://127.0.0.1:${port}`))
