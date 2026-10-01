import './style.css'
import { startGlowScene } from './scene'

/** PCF8563 日期时间字段（firmware: network_portal.c status_handler） */
interface DeviceDateTime {
  year: number
  month: number
  day: number
  hour: number
  minute: number
  second: number
}

/** GET /api/status 的返回结构 */
interface StatusPayload {
  rtc_valid: boolean
  /** RTC 无效时固件返回空对象 */
  datetime?: DeviceDateTime
  ssid: string
  secured: boolean
  csi_enabled: boolean
  person_present: boolean
  csi_ready: boolean
  sta_configured: boolean
  sta_connected: boolean
  sta_ssid: string
  sta_ip: string
  effect: number
  display_mode: number
  test_digits: number[]
  test_colon: boolean
}

/** POST 接口的 JSON 返回 */
interface ApiResult {
  ok?: boolean
  enabled?: boolean
  effect?: number
  message?: string
  error?: string
}

type DisplayMode = 'normal' | 'test' | 'self_test'

function $<T extends HTMLElement>(id: string): T {
  const el = document.getElementById(id)
  if (el === null) throw new Error(`页面缺少元素 #${id}`)
  return el as T
}

const ui = {
  toast: $<HTMLDivElement>('toast'),
  glowCanvas: $<HTMLCanvasElement>('glow-canvas'),
  lamp: $<HTMLSpanElement>('lamp-link'),
  lampText: $<HTMLSpanElement>('lamp-text'),
  rtcBadge: $<HTMLSpanElement>('rtc-badge'),
  tubes: {
    h1: $<HTMLSpanElement>('tube-h1'),
    h2: $<HTMLSpanElement>('tube-h2'),
    m1: $<HTMLSpanElement>('tube-m1'),
    m2: $<HTMLSpanElement>('tube-m2'),
    colon: $<HTMLSpanElement>('tube-colon'),
  },
  chipSsid: $<HTMLSpanElement>('chip-ssid'),
  chipSec: $<HTMLSpanElement>('chip-sec'),
  chipSta: $<HTMLSpanElement>('chip-sta'),
  localTime: $<HTMLSpanElement>('local-time'),
  deviceTime: $<HTMLSpanElement>('device-time'),
  driftValue: $<HTMLSpanElement>('drift-value'),
  driftNote: $<HTMLSpanElement>('drift-note'),
  sync: $<HTMLButtonElement>('sync'),
  staSsid: $<HTMLInputElement>('sta-ssid'),
  staPassword: $<HTMLInputElement>('sta-password'),
  staStatus: $<HTMLSpanElement>('sta-status'),
  saveSta: $<HTMLButtonElement>('save-sta'),
  effect: $<HTMLSelectElement>('effect'),
  saveEffect: $<HTMLButtonElement>('save-effect'),
  digits: [
    $<HTMLInputElement>('digit-0'),
    $<HTMLInputElement>('digit-1'),
    $<HTMLInputElement>('digit-2'),
    $<HTMLInputElement>('digit-3'),
  ],
  testColon: $<HTMLInputElement>('test-colon'),
  showTest: $<HTMLButtonElement>('show-test'),
  selfTest: $<HTMLButtonElement>('self-test'),
  normalDisplay: $<HTMLButtonElement>('normal-display'),
  csiEnabled: $<HTMLInputElement>('csi-enabled'),
  presence: $<HTMLSpanElement>('presence'),
  password: $<HTMLInputElement>('password'),
  savePassword: $<HTMLButtonElement>('save-password'),
}

let toastTimer: number | undefined
function showMessage(text: string, error = false): void {
  ui.toast.textContent = text
  ui.toast.classList.toggle('error', error)
  ui.toast.classList.add('show')
  clearTimeout(toastTimer)
  toastTimer = window.setTimeout(() => ui.toast.classList.remove('show'), 3600)
}

function setLink(ok: boolean): void {
  ui.lamp.classList.toggle('ok', ok)
  ui.lamp.classList.toggle('err', !ok)
  ui.lampText.textContent = ok ? 'ONLINE' : 'OFFLINE'
}

function setTube(el: HTMLSpanElement, text: string): void {
  if (el.textContent === text) return
  el.textContent = text
  el.classList.remove('swap')
  void el.offsetWidth
  el.classList.add('swap')
}

/* ── 走时偏差 ─────────────────────────────
 * driftMs = 设备时间 - 浏览器时间（毫秒）。
 * 设备只上报到秒，这里用 /api/status 的往返延迟一半做校正，
 * 之后页面里的"设备时间"由浏览器时钟 + driftMs 平滑外推。 */
let driftMs: number | null = null
let rtcValid = false

const pad = (n: number): string => String(n).padStart(2, '0')
const fmtHMS = (d: Date): string =>
  `${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`

function renderDrift(): void {
  if (!rtcValid || driftMs === null) {
    ui.driftValue.textContent = '—'
    ui.driftValue.className = 'clock-value drift-value'
    return
  }
  const sec = driftMs / 1000
  const abs = Math.abs(sec)
  if (abs < 0.05) {
    ui.driftValue.textContent = '0.0 s'
    ui.driftValue.className = 'clock-value drift-value ok'
    ui.driftNote.textContent = '走时一致（偏差小于 0.1 s）'
    return
  }
  const text = `${abs >= 100 ? sec.toFixed(0) : sec.toFixed(1)} s`
  ui.driftValue.textContent = sec > 0 ? `+${text}` : `−${text}`
  ui.driftValue.className = `clock-value drift-value ${abs < 2 ? 'ok' : abs < 10 ? 'warn' : 'bad'}`
  ui.driftNote.textContent = `设备${sec > 0 ? '快' : '慢'} ${text} · 已校正网络延迟`
}

function renderLocalClock(): void {
  const now = new Date()
  ui.localTime.textContent = fmtHMS(now)
  if (rtcValid && driftMs !== null) {
    const device = new Date(now.getTime() + driftMs)
    ui.deviceTime.textContent = fmtHMS(device)
    const hhmm = pad(device.getHours()) + pad(device.getMinutes())
    setTube(ui.tubes.h1, hhmm.charAt(0))
    setTube(ui.tubes.h2, hhmm.charAt(1))
    setTube(ui.tubes.m1, hhmm.charAt(2))
    setTube(ui.tubes.m2, hhmm.charAt(3))
    ui.tubes.colon.classList.toggle('on', device.getSeconds() % 2 === 0)
  }
}
setInterval(renderLocalClock, 250)

function updateStaStatus(s: StatusPayload): void {
  if (document.activeElement !== ui.staSsid) ui.staSsid.value = s.sta_ssid || ''
  let text: string
  if (!s.sta_configured) {
    text = 'AP-only · 未配置外部 Wi-Fi'
  } else if (s.sta_connected) {
    text = s.sta_ip ? `已连接 · ${s.sta_ip}` : '已连接 · 等待 IP'
  } else {
    text = '正在连接或尚未连接'
  }
  ui.staStatus.textContent = text
  ui.chipSta.textContent = !s.sta_configured
    ? 'STA · AP-only'
    : s.sta_connected
      ? 'STA · 已连接'
      : 'STA · 未连接'
}

function updatePresenceStatus(s: StatusPayload): void {
  ui.csiEnabled.checked = !!s.csi_enabled
  let text: string
  if (!s.csi_enabled) {
    text = '检测未启用'
  } else if (!s.sta_configured) {
    text = '等待配置外部 Wi-Fi'
  } else if (!s.sta_connected) {
    text = '等待外部 Wi-Fi 连接'
  } else if (!s.csi_ready) {
    text = '正在校准或等待 CSI 数据'
  } else {
    text = s.person_present ? '有人' : '无人'
  }
  ui.presence.textContent = text
}

function updateDisplayStatus(s: StatusPayload): void {
  if (document.activeElement !== ui.effect) ui.effect.value = String(s.effect || 0)
  const digits: number[] = s.test_digits || []
  digits.forEach((digit, i) => {
    const input = ui.digits[i]
    if (input !== undefined && document.activeElement !== input) input.value = String(digit)
  })
  ui.testColon.checked = !!s.test_colon
}

function clearTubes(): void {
  ;[ui.tubes.h1, ui.tubes.h2, ui.tubes.m1, ui.tubes.m2].forEach((el) => setTube(el, '–'))
  ui.deviceTime.textContent = '--:--:--'
}

async function pollStatus(): Promise<void> {
  const t0 = performance.now()
  let s: StatusPayload
  try {
    const r = await fetch('/api/status', { cache: 'no-store' })
    if (!r.ok) throw new Error(`HTTP ${r.status}`)
    s = (await r.json()) as StatusPayload
  } catch {
    setLink(false)
    return
  }
  const rtt = performance.now() - t0
  const receivedAt = Date.now()
  setLink(true)

  rtcValid = !!s.rtc_valid
  if (rtcValid && s.datetime) {
    const d = s.datetime
    const deviceEpoch = new Date(d.year, d.month - 1, d.day, d.hour, d.minute, d.second).getTime()
    driftMs = deviceEpoch + rtt / 2 - receivedAt
    ui.rtcBadge.textContent = 'RTC 正常'
    ui.rtcBadge.className = 'badge ok'
  } else {
    driftMs = null
    ui.rtcBadge.textContent = 'RTC 未同步'
    ui.rtcBadge.className = 'badge warn'
    clearTubes()
  }
  renderDrift()

  ui.chipSsid.textContent = `AP · ${s.ssid || '未知'}`
  ui.chipSec.textContent = s.secured ? 'WPA2 加密' : '开放热点'
  updateStaStatus(s)
  updatePresenceStatus(s)
  updateDisplayStatus(s)
}

/* ── 操作 ─────────────────────────────── */

function testDigits(): number[] {
  return ui.digits.map((input) => Number(input.value))
}

async function setDisplayMode(mode: DisplayMode, digits: number[] = testDigits()): Promise<unknown> {
  const body: Record<string, unknown> = { mode }
  if (mode === 'test') {
    body.digits = digits
    body.colon = ui.testColon.checked
  }
  const r = await fetch('/api/display', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body),
  })
  const data = (await r.json()) as ApiResult
  if (!r.ok) throw new Error(data.error || '显示模式切换失败')
  return data
}

ui.saveEffect.addEventListener('click', async () => {
  const effect = Number(ui.effect.value)
  ui.saveEffect.disabled = true
  showMessage('正在应用特效…')
  try {
    const r = await fetch('/api/effect', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ effect, enabled: effect !== 0 }),
    })
    const data = (await r.json()) as ApiResult
    if (!r.ok) throw new Error(data.error || '应用失败')
    showMessage(effect === 0 ? '特效已关闭' : '特效已应用')
    void pollStatus()
  } catch (e) {
    showMessage(e instanceof Error ? e.message : '应用失败', true)
  } finally {
    ui.saveEffect.disabled = false
  }
})

ui.showTest.addEventListener('click', async () => {
  const digits = testDigits()
  if (digits.some((d) => !Number.isInteger(d) || d < 0 || d > 9)) {
    showMessage('每位数字必须为 0–9', true)
    return
  }
  try {
    await setDisplayMode('test', digits)
    showMessage('已进入测试模式')
    void pollStatus()
  } catch (e) {
    showMessage(e instanceof Error ? e.message : '显示模式切换失败', true)
  }
})

ui.selfTest.addEventListener('click', async () => {
  try {
    await setDisplayMode('self_test')
    showMessage('正在执行 0–9 自检')
  } catch (e) {
    showMessage(e instanceof Error ? e.message : '显示模式切换失败', true)
  }
})

ui.normalDisplay.addEventListener('click', async () => {
  try {
    await setDisplayMode('normal')
    showMessage('已恢复正常显示')
    void pollStatus()
  } catch (e) {
    showMessage(e instanceof Error ? e.message : '显示模式切换失败', true)
  }
})

ui.saveSta.addEventListener('click', async () => {
  const ssid = ui.staSsid.value.trim()
  const password = ui.staPassword.value
  if (ssid && password && new TextEncoder().encode(password).length < 8) {
    showMessage('外部 Wi-Fi 密码至少需要 8 个字节', true)
    return
  }
  if (!confirm(ssid ? '保存外部 Wi-Fi 并重启设备？' : '清除外部 Wi-Fi 配置并切换到 AP-only？')) return
  ui.saveSta.disabled = true
  showMessage('正在保存外部 Wi-Fi…')
  try {
    const r = await fetch('/api/sta', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ ssid, password }),
    })
    const data = (await r.json()) as ApiResult
    if (!r.ok) throw new Error(data.error || '保存失败')
    showMessage(data.message || '已保存，设备即将重启')
  } catch (e) {
    showMessage(e instanceof Error ? e.message : '保存失败', true)
    ui.saveSta.disabled = false
  }
})

ui.csiEnabled.addEventListener('change', async () => {
  const enabled = ui.csiEnabled.checked
  ui.csiEnabled.disabled = true
  showMessage(enabled ? '正在启用 CSI…' : '正在关闭 CSI…')
  try {
    const r = await fetch('/api/csi', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ enabled }),
    })
    const data = (await r.json()) as ApiResult
    if (!r.ok) throw new Error(data.error || '保存失败')
    showMessage(enabled ? 'CSI 人体检测已启用' : 'CSI 人体检测已关闭')
    void pollStatus()
  } catch (e) {
    ui.csiEnabled.checked = !enabled
    showMessage(e instanceof Error ? e.message : '保存失败', true)
  } finally {
    ui.csiEnabled.disabled = false
  }
})

ui.sync.addEventListener('click', async () => {
  const now = new Date()
  const payload: DeviceDateTime = {
    year: now.getFullYear(),
    month: now.getMonth() + 1,
    day: now.getDate(),
    hour: now.getHours(),
    minute: now.getMinutes(),
    second: now.getSeconds(),
  }
  ui.sync.disabled = true
  showMessage('正在同步…')
  try {
    const r = await fetch('/api/time', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload),
    })
    const data = (await r.json()) as ApiResult
    if (!r.ok) throw new Error(data.error || 'RTC 写入失败')
    showMessage('同步成功')
    void pollStatus()
  } catch (e) {
    showMessage(e instanceof Error ? e.message : 'RTC 写入失败', true)
  } finally {
    ui.sync.disabled = false
  }
})

ui.savePassword.addEventListener('click', async () => {
  const password = ui.password.value
  if (password && new TextEncoder().encode(password).length < 8) {
    showMessage('密码至少需要 8 个字节', true)
    return
  }
  if (!confirm(password ? '保存这个 AP 密码并重启热点？' : '清除密码并恢复开放热点？')) return
  try {
    const r = await fetch('/api/ap', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ password }),
    })
    const data = (await r.json()) as ApiResult
    if (!r.ok) throw new Error(data.error || '保存失败')
    showMessage(data.message || '已保存，设备即将重启')
  } catch (e) {
    showMessage(e instanceof Error ? e.message : '保存失败', true)
  }
})

/* ── 启动 ─────────────────────────────── */

startGlowScene(ui.glowCanvas)

// 辉光管随指针轻微 3D 倾斜，呼应背景视差
const deck = document.querySelector<HTMLElement>('.tubes')
if (deck !== null && !matchMedia('(prefers-reduced-motion: reduce)').matches) {
  let tiltRaf = 0
  window.addEventListener(
    'pointermove',
    (e) => {
      if (tiltRaf !== 0) return
      const x = (e.clientX / window.innerWidth) * 2 - 1
      const y = (e.clientY / window.innerHeight) * 2 - 1
      tiltRaf = requestAnimationFrame(() => {
        tiltRaf = 0
        deck.style.transform = `perspective(700px) rotateX(${(-y * 5).toFixed(2)}deg) rotateY(${(x * 7).toFixed(2)}deg)`
      })
    },
    { passive: true },
  )
}

void pollStatus()
setInterval(() => void pollStatus(), 1000)
document.addEventListener('visibilitychange', () => {
  if (!document.hidden) void pollStatus()
})
