import './style.css'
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

type DisplayMode = 'normal' | 'test' | 'self_test' | 'off'

function $<T extends HTMLElement>(id: string): T {
  const el = document.getElementById(id)
  if (el === null) throw new Error(`页面缺少元素 #${id}`)
  return el as T
}

const ui = {
  toast: $<HTMLDivElement>('toast'),
  lamp: $<HTMLSpanElement>('lamp-link'),
  lampText: $<HTMLSpanElement>('lamp-text'),
  rtcBadge: $<HTMLSpanElement>('rtc-badge'),
  tubeCanvas: $<HTMLCanvasElement>('tube-canvas'),
  resetView: $<HTMLButtonElement>('reset-view'),
  previewNote: $<HTMLSpanElement>('preview-note'),
  renderLabel: $<HTMLSpanElement>('render-label'),
  fallback: $<HTMLDivElement>('tube-fallback'),
  fallbackDigits: $<HTMLDivElement>('fallback-digits'),
  chipSsid: $<HTMLSpanElement>('chip-ssid'),
  chipSec: $<HTMLSpanElement>('chip-sec'),
  localTime: $<HTMLSpanElement>('local-time'),
  deviceTime: $<HTMLSpanElement>('device-time'),
  driftValue: $<HTMLSpanElement>('drift-value'),
  driftNote: $<HTMLSpanElement>('drift-note'),
  sync: $<HTMLButtonElement>('sync'),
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
  password: $<HTMLInputElement>('password'),
  savePassword: $<HTMLButtonElement>('save-password'),
  apSsid: $<HTMLInputElement>('ap-ssid'),
  saveSsid: $<HTMLButtonElement>('save-ssid'),
}

let toastTimer: number | undefined
function showMessage(text: string, error = false): void {
  ui.toast.textContent = text
  ui.toast.classList.toggle('error', error)
  ui.toast.classList.add('show')
  clearTimeout(toastTimer)
  toastTimer = window.setTimeout(() => ui.toast.classList.remove('show'), 3600)
}

let connected = false
let displayMode = 0
let displayedDigits: number[] = [0, 0, 0, 0]
let displayedColon = false
let effectDraftDirty = false
let testDraftDirty = false
/** 首次拿到 /api/status 后把当前热点名称回填进输入框，只做一次，避免覆盖用户编辑 */
let ssidPrefilled = false
ui.effect.addEventListener('change', () => { effectDraftDirty = true })
ui.digits.forEach((input) => input.addEventListener('input', () => { testDraftDirty = true }))
ui.testColon.addEventListener('change', () => { testDraftDirty = true })

function setLink(ok: boolean): void {
  connected = ok
  ui.lamp.classList.toggle('ok', ok)
  ui.lamp.classList.toggle('err', !ok)
  ui.lampText.textContent = ok ? '设备已连接' : '设备未连接'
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
  const text = `${abs >= 100 ? abs.toFixed(0) : abs.toFixed(1)} s`
  ui.driftValue.textContent = sec > 0 ? `+${text}` : `−${text}`
  ui.driftValue.className = `clock-value drift-value ${abs < 2 ? 'ok' : abs < 10 ? 'warn' : 'bad'}`
  ui.driftNote.textContent = `设备${sec > 0 ? '快' : '慢'} ${text} · 已校正网络延迟`
}

function showPreview(h: number, m: number, colonOn: boolean, label: string): void {
  tubeClock?.setTime(h, m, colonOn)
  const digits = pad(h) + ':' + pad(m)
  ui.fallbackDigits.textContent = digits
  ui.previewNote.textContent = label
  ui.tubeCanvas.setAttribute('aria-label', label + '，' + digits + '；拖动或方向键旋转，Home 复位')
}

function blankPreview(label: string): void {
  tubeClock?.setBlank()
  ui.fallbackDigits.textContent = '--:--'
  ui.previewNote.textContent = label
  ui.tubeCanvas.setAttribute('aria-label', label + '；拖动或方向键旋转，Home 复位')
}

function renderLocalClock(): void {
  const now = new Date()
  ui.localTime.textContent = fmtHMS(now)
  if (!connected) {
    showPreview(now.getHours(), now.getMinutes(), now.getSeconds() % 2 === 0, '本机时间预览 · 设备未连接')
    return
  }
  const device = rtcValid && driftMs !== null ? new Date(now.getTime() + driftMs) : null
  ui.deviceTime.textContent = device ? fmtHMS(device) : '--:--:--'
  if (displayMode === 3) {
    blankPreview('辉光管已关闭')
  } else if (displayMode === 1 && displayedDigits.length === 4) {
    showPreview(displayedDigits[0] * 10 + displayedDigits[1], displayedDigits[2] * 10 + displayedDigits[3], displayedColon, '设备测试模式 · 自定义数字')
  } else if (displayMode === 2) {
    // The API does not expose the live self-test digit; do not invent its timing.
    blankPreview('设备正在执行 0–9 自检')
  } else if (device) {
    showPreview(device.getHours(), device.getMinutes(), device.getSeconds() % 2 === 0, '设备时间 · 实时预览')
  } else {
    blankPreview('RTC 未同步 · 等待校准')
  }
}
setInterval(renderLocalClock, 250)

function updateDisplayStatus(s: StatusPayload): void {
  if (!effectDraftDirty && document.activeElement !== ui.effect) ui.effect.value = String(s.effect || 0)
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
    if (!testDraftDirty && input !== undefined && document.activeElement !== input) input.value = String(digit)
  })
  if (!testDraftDirty) ui.testColon.checked = !!s.test_colon
  /* display_mode: 0 正常 / 1 测试 / 2 自检 / 3 辉光管关闭 */
  const mode = s.display_mode ?? 0
  displayMode = mode
  displayedDigits = digits
  displayedColon = !!s.test_colon
  ui.showTest.classList.toggle('active', mode === 1)
  ui.selfTest.classList.toggle('active', mode === 2)
  ui.offDisplay.classList.toggle('active', mode === 3)
  ui.normalDisplay.classList.toggle('active', mode === 0)
}

function clearTubes(): void {
  tubeClock?.setBlank()
  ui.deviceTime.textContent = '--:--:--'
}

let polling = false
async function pollStatus(): Promise<void> {
  if (polling) return
  polling = true
  const controller = new AbortController()
  const timeout = window.setTimeout(() => controller.abort(), 4500)
  const t0 = performance.now()
  let s: StatusPayload
  try {
    const r = await fetch('/api/status', { cache: 'no-store', signal: controller.signal })
    if (!r.ok) throw new Error(`HTTP ${r.status}`)
    s = (await r.json()) as StatusPayload
  } catch {
    setLink(false)
    ui.rtcBadge.textContent = '等待设备连接'
    ui.rtcBadge.className = 'badge warn'
    ui.deviceTime.textContent = '--:--:--'
    ui.driftValue.textContent = '—'
    ui.driftValue.className = 'clock-value drift-value'
    ui.driftNote.textContent = '请连接时钟热点后重试'
    renderLocalClock()
    return
  } finally {
    clearTimeout(timeout)
    polling = false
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
    ui.driftNote.textContent = '设备时间未同步，请进行校准'
    clearTubes()
  }
  renderDrift()

  if (!ssidPrefilled && s.ssid && document.activeElement !== ui.apSsid) {
    ui.apSsid.value = s.ssid
    ssidPrefilled = true
  }
  ui.chipSsid.textContent = `AP · ${s.ssid || '未知'}`
  ui.chipSec.textContent = s.secured ? 'WPA2 加密' : '开放热点'
  updateDisplayStatus(s)
  renderLocalClock()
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
    effectDraftDirty = false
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
    testDraftDirty = false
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
    void pollStatus()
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

function byteLength(text: string): number {
  return new TextEncoder().encode(text).length
}

ui.saveSsid.addEventListener('click', async () => {
  const ssid = ui.apSsid.value
  if (byteLength(ssid) > 32) {
    showMessage('热点名称最长 32 字节（约 10 个汉字）', true)
    return
  }
  const target = ssid ? `「${ssid}」` : '默认热点名称'
  if (!confirm(`把热点名称改为${target}并重启热点？`)) return
  ui.saveSsid.disabled = true
  showMessage('正在保存热点名称…')
  try {
    const r = await fetch('/api/ap', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ ssid }),
    })
    const data = (await r.json()) as ApiResult
    if (!r.ok) throw new Error(data.error || '保存失败')
    showMessage(`已保存，设备约 2 秒后重启，请重新连接${target}`)
  } catch (e) {
    showMessage(e instanceof Error ? e.message : '保存失败', true)
  } finally {
    ui.saveSsid.disabled = false
  }
})

ui.savePassword.addEventListener('click', async () => {
  const password = ui.password.value
  if (password && byteLength(password) < 8) {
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

tubeClock = startTubeClock(ui.tubeCanvas)
ui.resetView.addEventListener('click', () => tubeClock?.resetView())
function showFallback(show: boolean): void {
  ui.tubeCanvas.hidden = show
  ui.fallback.hidden = !show
  ui.renderLabel.textContent = show ? '时钟预览' : '3D 设备预览'
  ui.resetView.hidden = show
  const hint = document.querySelector<HTMLElement>('.stage-hint')
  if (hint) hint.hidden = show
}
showFallback(!tubeClock)
ui.tubeCanvas.addEventListener('webglcontextlost', () => showFallback(true))
ui.tubeCanvas.addEventListener('webglcontextrestored', () => showFallback(false))
renderLocalClock()

void pollStatus()
setInterval(() => void pollStatus(), 1000)
document.addEventListener('visibilitychange', () => {
  if (!document.hidden) void pollStatus()
})
