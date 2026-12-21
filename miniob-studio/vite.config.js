import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'
import { miniobApi } from './server/api.js'
import { startSemanticProvider } from './server/semantic-provider.js'

function configureMiniob(server) {
  server.middlewares.use(miniobApi)
  // On restart Vite configures the replacement before closing the old server.
  // Start its bridge only once the replacement actually owns the HTTP listener.
  const httpServer = server.httpServer
  httpServer?.once('listening', () => {
    const semanticProvider = startSemanticProvider({ optional: true })
    httpServer.once('close', () => semanticProvider?.close())
  })
}

export default defineConfig({
  // Open workspaces may still request lazy chunks from their original build.
  build: { emptyOutDir: false },
  plugins: [
    vue(),
    {
      name: 'miniob-api',
      configureServer: configureMiniob,
      configurePreviewServer: configureMiniob,
    },
  ],
})
