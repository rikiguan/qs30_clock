import { defineConfig } from 'vite'
import { viteSingleFile } from 'vite-plugin-singlefile'

export default defineConfig({
  plugins: [viteSingleFile()],
  server: {
    // 开发时把 /api 代理到设备热点，便于连着 QS30-Clock AP 调试
    proxy: {
      '/api': { target: 'http://192.168.4.1', changeOrigin: true },
    },
  },
  build: {
    // 单文件内嵌进固件，目标为现代移动/桌面浏览器
    target: 'es2020',
    cssCodeSplit: false,
  },
})
