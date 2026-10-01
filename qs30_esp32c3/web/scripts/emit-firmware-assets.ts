// 构建收尾：把 dist/index.html（已内联全部 CSS/JS）gzip 后写出为
// main/root.html.gz，供 ESP-IDF EMBED_FILES 直接内嵌。
// 固件只内嵌 gzip 版以节省 flash，原始 HTML 不落盘到 main/。
import { gzipSync } from 'node:zlib'
import { readFileSync, writeFileSync } from 'node:fs'
import { resolve } from 'node:path'

const dist = resolve(process.cwd(), 'dist')
const html: Buffer = readFileSync(resolve(dist, 'index.html'))
const gz: Buffer = gzipSync(html, { level: 9 })

writeFileSync(resolve(dist, 'root.html.gz'), gz)

const mainDir = resolve(process.cwd(), '..', 'main')
writeFileSync(resolve(mainDir, 'root.html.gz'), gz)

const kib = (n: number): string => `${(n / 1024).toFixed(2)} KiB`
console.log(`index.html    ${kib(html.length)}`)
console.log(`root.html.gz  ${kib(gz.length)}  (-${((1 - gz.length / html.length) * 100).toFixed(0)}%)`)
console.log('written to main/root.html.gz')
