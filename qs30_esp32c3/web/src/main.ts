import './style.css'
import { startGlowScene } from './scene'
import { startTubeClock, type TubeClock } from './tube-clock'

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
  /** 各特效播放时长（毫秒），下标对应特效编号，0 号为关闭特效、恒为 0 */
  effect_durations?: number[]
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

/** GET /api/scan 的返回结构（firmware: network_portal.c scan_handler） */
interface ScanAp {
  ssid: string
  rssi: number
  auth: boolean
}

interface ScanPayload {
  aps?: ScanAp[]
  error?: string
}

type DisplayMode = 'normal' | 'test' | 'self_test' | 'off'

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
  tubeCanvas: $<HTMLCanvasElement>('tube-canvas'),
  chipSsid: $<HTMLSpanElement>('chip-ssid'),
  chipSec: $<HTMLSpanElement>('chip-sec'),
  chipSta: $<HTMLSpanElement>('chip-sta'),
  localTime: $<HTMLSpanElement>('local-time'),
  deviceTime: $<HTMLSpanElement>('device-time'),
  driftValue: $<HTMLSpanElement>('drift-value'),
  driftNote: $<HTMLSpanElement>('drift-note'),
  sync: $<HTMLButtonElement>('sync'),
  staSsid: $<HTMLInputElement>('sta-ssid'),
  scan: $<HTMLButtonElement>('scan-wifi'),
  scanList: $<HTMLDivElement>('scan-list'),
  staPassword: $<HTMLInputElement>('sta-password'),
  staStatus: $<HTMLSpanElement>('sta-status'),
  saveSta: $<HTMLButtonElement>('save-sta'),
  effect: $<HTMLSelectElement>('effect'),
  saveEffect: $<HTMLButtonElement>('save-effect'),
  effectDurations: [
    $<HTMLInputElement>('effect-dur-1'),
    $<HTMLInputElement>('effect-dur-2'),
    $<HTMLInputElement>('effect-dur-3'),
  ],
  effectDurationValues: [
    $<HTMLSpanElement>('effect-dur-value-1'),
    $<HTMLSpanElement>('effect-dur-value-2'),
    $<HTMLSpanElement>('effect-dur-value-3'),
  ],
  previewEffect: [
    $<HTMLButtonElement>('preview-effect-1'),
    $<HTMLButtonElement>('preview-effect-2'),
    $<HTMLButtonElement>('preview-effect-3'),
  ],
  resetEffectDurations: $<HTMLButtonElement>('reset-effect-durations'),
  digits: [
    $<HTMLInputElement>('digit-0'),
    $<HTMLInputElement>('digit-1'),
    $<HTMLInputElement>('digit-2'),
    $<HTMLInputElement>('digit-3'),
  ],
  testColon: $<HTMLInputElement>('test-colon'),
  showTest: $<HTMLButtonElement>('show-test'),
  selfTest: $<HTMLButtonElement>('self-test'),
  offDisplay: $<HTMLButtonElement>('off-display'),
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

/* ── 走时偏差 ─────────────────────────────
 * driftMs = 设备时间 - 浏览器时间（毫秒）。
 * 设备只上报到秒，这里用 /api/status 的往返延迟一半做校正，
 * 之后页面里的"设备时间"由浏览器时钟 + driftMs 平滑外推。 */
let driftMs: number | null = null
let rtcValid = false
let tubeClock: TubeClock | null = null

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
    tubeClock?.setTime(device.getHours(), device.getMinutes(), device.getSeconds() % 2 === 0)
  }
}
setInterval(renderLocalClock, 250)

/** 用户改过 SSID 输入框后，轮询不再覆盖其未保存的编辑 */
let staSsidTouched = false

function updateStaStatus(s: StatusPayload): void {
  if (!staSsidTouched && document.activeElement !== ui.staSsid) ui.staSsid.value = s.sta_ssid || ''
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
  const durations = s.effect_durations || []
  ui.effectDurations.forEach((slider, i) => {
    if (document.activeElement === slider) return
    const duration = durations[i + 1]
    if (typeof duration !== 'number' || Number.isNaN(duration)) return
    slider.value = String(duration)
    ui.effectDurationValues[i].textContent = fmtDuration(duration)
  })
  const digits: number[] = s.test_digits || []
  digits.forEach((digit, i) => {
    const input = ui.digits[i]
    if (input !== undefined && document.activeElement !== input) input.value = String(digit)
  })
  ui.testColon.checked = !!s.test_colon
  /* display_mode: 0 正常 / 1 测试 / 2 自检 / 3 辉光管关闭 */
  const mode = s.display_mode ?? 0
  ui.showTest.classList.toggle('active', mode === 1)
  ui.selfTest.classList.toggle('active', mode === 2)
  ui.offDisplay.classList.toggle('active', mode === 3)
  ui.normalDisplay.classList.toggle('active', mode === 0)
}

function clearTubes(): void {
  tubeClock?.setBlank()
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

/* ── 特效时长与试玩 ───────────────────────
 * 滑块松手即保存（POST /api/effect/duration）；
 * 「试玩」（POST /api/effect/preview）让设备立即完整播放一次，
 * 不改变已保存的生效特效，播完自动恢复走时显示。 */

const EFFECT_NAMES = ['', '防中毒巡检', '逐位漫游', '数字滚动'] as const
const EFFECT_DEFAULT_DURATIONS = [0, 1000, 400, 600] as const

function fmtDuration(ms: number): string {
  return ms < 1000 ? `${ms} ms` : `${(ms / 1000).toFixed(2)} s`
}

function previewErrorText(error: string | undefined): string {
  if (!error) return '试玩失败'
  if (error.includes('normal display')) return '请先恢复正常显示（并确保设备时间已同步）再试玩'
  return error
}

async function saveEffectDuration(effect: number, durationMs: number): Promise<void> {
  const r = await fetch('/api/effect/duration', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ effect, duration_ms: durationMs }),
  })
  const data = (await r.json()) as ApiResult
  if (!r.ok) throw new Error(data.error || '保存失败')
}

ui.effectDurations.forEach((slider, i) => {
  const effect = i + 1
  const refreshLabel = (): void => {
    ui.effectDurationValues[i].textContent = fmtDuration(Number(slider.value))
  }
  slider.addEventListener('input', refreshLabel)
  slider.addEventListener('change', async () => {
    refreshLabel()
    const durationMs = Number(slider.value)
    try {
      await saveEffectDuration(effect, durationMs)
      showMessage(`已保存「${EFFECT_NAMES[effect]}」时长 ${fmtDuration(durationMs)}`)
    } catch (e) {
      showMessage(e instanceof Error ? e.message : '保存失败', true)
    }
  })
})

ui.previewEffect.forEach((button, i) => {
  const effect = i + 1
  button.addEventListener('click', async () => {
    button.disabled = true
    showMessage(`正在设备上播放「${EFFECT_NAMES[effect]}」…`)
    try {
      const r = await fetch('/api/effect/preview', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ effect }),
      })
      const data = (await r.json()) as ApiResult
      if (!r.ok) throw new Error(previewErrorText(data.error))
      showMessage(`「${EFFECT_NAMES[effect]}」播放完毕，已恢复走时显示`)
    } catch (e) {
      showMessage(e instanceof Error ? e.message : '试玩失败', true)
    } finally {
      button.disabled = false
    }
  })
})

ui.resetEffectDurations.addEventListener('click', async () => {
  ui.resetEffectDurations.disabled = true
  try {
    for (let effect = 1; effect <= 3; ++effect) {
      const durationMs = EFFECT_DEFAULT_DURATIONS[effect]
      await saveEffectDuration(effect, durationMs)
      ui.effectDurations[effect - 1].value = String(durationMs)
      ui.effectDurationValues[effect - 1].textContent = fmtDuration(durationMs)
    }
    showMessage('已恢复默认特效时长（1.00 s / 0.40 s / 0.60 s）')
  } catch (e) {
    showMessage(e instanceof Error ? e.message : '恢复默认失败', true)
  } finally {
    ui.resetEffectDurations.disabled = false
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

ui.offDisplay.addEventListener('click', async () => {
  try {
    await setDisplayMode('off')
    showMessage('辉光管已关闭，按「恢复正常显示」重新点亮')
    void pollStatus()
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

/* ── 外部 Wi-Fi 扫描 ─────────────────────
 * GET /api/scan 由固件扫描周围 AP（约 2 秒，期间会暂停 STA 自动重连），
 * 返回按信号强度排序、同名去重后的列表。 */

let scanBusy = false
let autoScanDone = false

function rssiClass(rssi: number): string {
  if (rssi >= -55) return 'great'
  if (rssi >= -67) return 'good'
  if (rssi >= -78) return 'fair'
  return 'weak'
}

function markSelectedScanRow(): void {
  const current = ui.staSsid.value.trim()
  ui.scanList.querySelectorAll<HTMLButtonElement>('.scan-row').forEach((row) => {
    row.classList.toggle('selected', row.dataset.ssid === current)
  })
}

function renderScanList(aps: ScanAp[]): void {
  const list = ui.scanList
  list.textContent = ''
  if (aps.length === 0) {
    const empty = document.createElement('p')
    empty.className = 'scan-empty'
    empty.textContent = '未发现网络，可手动输入 SSID'
    list.appendChild(empty)
  }
  for (const ap of aps) {
    const row = document.createElement('button')
    row.type = 'button'
    row.className = 'scan-row'
    row.dataset.ssid = ap.ssid

    const bars = document.createElement('span')
    bars.className = `rssi ${rssiClass(ap.rssi)}`
    bars.append(...Array.from({ length: 4 }, () => document.createElement('i')))

    const name = document.createElement('span')
    name.className = 'scan-ssid'
    name.textContent = ap.ssid

    const meta = document.createElement('span')
    meta.className = 'scan-meta'
    meta.textContent = `${ap.auth ? '加密' : '开放'} · ${ap.rssi} dBm`

    row.append(bars, name, meta)
    row.addEventListener('click', () => {
      ui.staSsid.value = ap.ssid
      staSsidTouched = true
      markSelectedScanRow()
      ui.staPassword.focus()
    })
    list.appendChild(row)
  }
  list.hidden = false
  markSelectedScanRow()
}

async function runScan(): Promise<void> {
  if (scanBusy) return
  scanBusy = true
  ui.scan.disabled = true
  const label = ui.scan.textContent
  ui.scan.textContent = '正在扫描…（约 2 秒）'
  try {
    const controller = new AbortController()
    const timer = window.setTimeout(() => controller.abort(), 20000)
    const r = await fetch('/api/scan', { cache: 'no-store', signal: controller.signal })
    clearTimeout(timer)
    const data = (await r.json()) as ScanPayload
    if (!r.ok) throw new Error(data.error || '扫描失败')
    renderScanList(data.aps ?? [])
    showMessage(`发现 ${data.aps?.length ?? 0} 个网络，点击列表填入 SSID`)
  } catch (e) {
    const aborted = e instanceof DOMException && e.name === 'AbortError'
    showMessage(
      aborted ? '扫描超时，请重试或手动输入 SSID' :
      e instanceof Error ? e.message : '扫描失败，可手动输入 SSID',
      true,
    )
  } finally {
    scanBusy = false
    ui.scan.disabled = false
    ui.scan.textContent = label ?? '⟳ 扫描周围网络'
  }
}

ui.scan.addEventListener('click', () => void runScan())

// 第一次聚焦 SSID 输入框时自动扫描一次
ui.staSsid.addEventListener('focus', () => {
  if (autoScanDone) return
  autoScanDone = true
  void runScan()
})
ui.staSsid.addEventListener('input', () => {
  staSsidTouched = true
  markSelectedScanRow()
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
    staSsidTouched = false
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
tubeClock = startTubeClock(ui.tubeCanvas)

void pollStatus()
setInterval(() => void pollStatus(), 1000)
document.addEventListener('visibilitychange', () => {
  if (!document.hidden) void pollStatus()
})
