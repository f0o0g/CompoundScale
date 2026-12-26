import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'

export default defineConfig({
  plugins: [vue()],
  server: {
    host: '127.0.0.1',
    proxy: {
      '/api': { target: process.env.CS_BACKEND || 'http://127.0.0.1:8080' },
    },
  },
})
