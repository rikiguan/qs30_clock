// three.js 立体辉光管时钟，按实机 QS30 球形泡照片建模：
// 拉丝铝面板开孔安装 4 只球形玻璃泡，泡内蜂窝网栅 + 按景深堆叠的
// 数字薄片，中缝两只氖泡作冒号，面板下沿蓝色灯带。数字换位带过辉。
import {
  AdditiveBlending,
  AmbientLight,
  BoxGeometry,
  CanvasTexture,
  CircleGeometry,
  Color,
  CylinderGeometry,
  DirectionalLight,
  DoubleSide,
  EdgesGeometry,
  ExtrudeGeometry,
  Group,
  LineBasicMaterial,
  LineSegments,
  Mesh,
  MeshBasicMaterial,
  MeshStandardMaterial,
  Path,
  PerspectiveCamera,
  PlaneGeometry,
  PointLight,
  PMREMGenerator,
  RepeatWrapping,
  Scene,
  ShaderMaterial,
  Shape,
  SphereGeometry,
  SRGBColorSpace,
  TorusGeometry,
  WebGLRenderer,
} from 'three'
import { RoomEnvironment } from 'three/examples/jsm/environments/RoomEnvironment.js'

// The real QS-30 has four nearly touching bulbs across the aluminium face.
// Keeping the centres close makes the model read as one instrument instead of
// four floating cards.
const TUBE_X = [-1.8, -0.6, 0.6, 1.8]
const GHOST = 0.04

const GLASS_VERT = /* glsl */ `
varying vec3 vN;
varying vec3 vV;
void main() {
  vec4 mv = modelViewMatrix * vec4(position, 1.0);
  vN = normalMatrix * normal;
  vV = -mv.xyz;
  gl_Position = projectionMatrix * mv;
}
`

// 玻璃壳：菲涅尔边缘光，正面近乎透明，侧缘泛出玻璃高光
const GLASS_FRAG = /* glsl */ `
uniform vec3 uColor;
uniform float uAlpha;
varying vec3 vN;
varying vec3 vV;
void main() {
  float f = pow(1.0 - abs(dot(normalize(vN), normalize(vV))), 2.2);
  // Keep the face readable while the rim catches the cool studio light.
  float rim = smoothstep(0.16, 0.86, f);
  gl_FragColor = vec4(uColor + vec3(rim * 0.11), uAlpha * (0.08 + rim * 0.9));
}
`

export interface TubeClock {
  setTime(h: number, m: number, colonOn: boolean): void
  setBlank(): void
}

// ── 程序化纹理 ────────────────────────────

function canvasTexture(w: number, h: number, draw: (ctx: CanvasRenderingContext2D) => void): CanvasTexture {
  const c = document.createElement('canvas')
  c.width = w
  c.height = h
  const ctx = c.getContext('2d')
  if (ctx === null) throw new Error('2d canvas unavailable')
  draw(ctx)
  const tex = new CanvasTexture(c)
  tex.colorSpace = SRGBColorSpace
  tex.anisotropy = 4
  return tex
}

function makeDigitTexture(text: string): CanvasTexture {
  return canvasTexture(160, 224, (ctx) => {
    ctx.font = '600 172px ui-monospace, "SF Mono", Menlo, Consolas, monospace'
    ctx.textAlign = 'center'
    ctx.textBaseline = 'middle'
    // Thin dual strokes read like hot cathode wire instead of a flat font.
    ctx.shadowColor = 'rgba(255, 72, 12, 0.9)'
    ctx.strokeStyle = 'rgba(255, 104, 28, 0.95)'
    ctx.lineWidth = 7
    ctx.lineJoin = 'round'
    ctx.lineCap = 'round'
    ctx.shadowBlur = 22
    ctx.strokeText(text, 80, 118)
    ctx.shadowBlur = 0
    ctx.strokeStyle = '#ffd19a'
    ctx.lineWidth = 2.2
    ctx.strokeText(text, 80, 118)
  })
}

function makeGlowTexture(): CanvasTexture {
  return canvasTexture(128, 128, (ctx) => {
    const g = ctx.createRadialGradient(64, 64, 4, 64, 64, 62)
    g.addColorStop(0, 'rgba(255, 130, 45, 0.9)')
    g.addColorStop(0.45, 'rgba(255, 100, 30, 0.3)')
    g.addColorStop(1, 'rgba(255, 90, 20, 0)')
    ctx.fillStyle = g
    ctx.fillRect(0, 0, 128, 128)
  })
}

// 蜂窝网栅：暗色蜂窝孔 + 亮橙网壁，中心更亮，边缘渐隐
function makeHexTexture(): CanvasTexture {
  return canvasTexture(512, 512, (ctx) => {
    const s = 512
    const base = ctx.createRadialGradient(s / 2, s / 2, 30, s / 2, s / 2, s / 2 - 6)
    base.addColorStop(0, '#431507')
    base.addColorStop(0.65, '#260c04')
    base.addColorStop(1, '#140603')
    ctx.fillStyle = base
    ctx.fillRect(0, 0, s, s)
    const r = 24
    const dx = r * Math.sqrt(3)
    ctx.strokeStyle = 'rgba(255, 105, 30, 0.68)'
    ctx.lineWidth = 2.5
    for (let row = -1; row * r * 1.5 < s + r; ++row) {
      for (let col = -1; col * dx < s + dx; ++col) {
        const cx = col * dx + (row % 2 !== 0 ? dx / 2 : 0)
        const cy = row * r * 1.5
        ctx.beginPath()
        for (let i = 0; i < 6; ++i) {
          const a = Math.PI / 6 + (i * Math.PI) / 3
          const x = cx + Math.cos(a) * (r - 2)
          const y = cy + Math.sin(a) * (r - 2)
          if (i === 0) ctx.moveTo(x, y)
          else ctx.lineTo(x, y)
        }
        ctx.closePath()
        ctx.stroke()
      }
    }
    ctx.globalCompositeOperation = 'lighter'
    const bloom = ctx.createRadialGradient(s / 2, s / 2, 10, s / 2, s / 2, s / 2 - 10)
    bloom.addColorStop(0, 'rgba(255, 145, 55, 0.38)')
    bloom.addColorStop(1, 'rgba(255, 110, 30, 0)')
    ctx.fillStyle = bloom
    ctx.fillRect(0, 0, s, s)
    ctx.globalCompositeOperation = 'destination-in'
    const fade = ctx.createRadialGradient(s / 2, s / 2, s * 0.34, s / 2, s / 2, s / 2 - 2)
    fade.addColorStop(0, 'rgba(0, 0, 0, 1)')
    fade.addColorStop(1, 'rgba(0, 0, 0, 0)')
    ctx.fillStyle = fade
    ctx.fillRect(0, 0, s, s)
    ctx.globalCompositeOperation = 'source-over'
  })
}

// 玻璃泡上的斜向高光条
function makeStreakTexture(): CanvasTexture {
  return canvasTexture(128, 64, (ctx) => {
    const g = ctx.createLinearGradient(0, 0, 128, 0)
    g.addColorStop(0, 'rgba(255, 255, 255, 0)')
    g.addColorStop(0.5, 'rgba(255, 255, 255, 0.85)')
    g.addColorStop(1, 'rgba(255, 255, 255, 0)')
    ctx.fillStyle = g
    ctx.fillRect(0, 20, 128, 12)
    ctx.globalAlpha = 0.4
    ctx.fillRect(0, 36, 128, 5)
  })
}

// 面板下沿向下渐隐的蓝色灯带
function makeBlueGradient(): CanvasTexture {
  return canvasTexture(64, 256, (ctx) => {
    const g = ctx.createLinearGradient(0, 0, 0, 256)
    g.addColorStop(0, 'rgba(50, 195, 255, 0.75)')
    g.addColorStop(0.32, 'rgba(30, 125, 255, 0.26)')
    g.addColorStop(1, 'rgba(40, 110, 255, 0)')
    ctx.fillStyle = g
    ctx.fillRect(0, 0, 64, 256)
  })
}

// 拉丝铝：底色 + 大量水平细划痕
function makeBrushedTexture(): CanvasTexture {
  const tex = canvasTexture(512, 256, (ctx) => {
    ctx.fillStyle = '#aeb2b8'
    ctx.fillRect(0, 0, 512, 256)
    for (let i = 0; i < 700; ++i) {
      const y = Math.random() * 256
      const light = Math.random() > 0.5
      ctx.strokeStyle = light
        ? `rgba(255, 255, 255, ${0.02 + Math.random() * 0.05})`
        : `rgba(30, 32, 38, ${0.015 + Math.random() * 0.04})`
      ctx.lineWidth = 0.5 + Math.random() * 1.2
      ctx.beginPath()
      ctx.moveTo(0, y)
      ctx.lineTo(512, y + (Math.random() - 0.5) * 6)
      ctx.stroke()
    }
  })
  tex.wrapS = tex.wrapT = RepeatWrapping
  return tex
}

export function startTubeClock(canvas: HTMLCanvasElement): TubeClock | null {
  let renderer: WebGLRenderer
  try {
    renderer = new WebGLRenderer({ canvas, alpha: true, antialias: true, powerPreference: 'low-power' })
  } catch {
    canvas.style.display = 'none'
    return null
  }
  renderer.setClearColor(0x000000, 0)

  const scene = new Scene()
  const camera = new PerspectiveCamera(30, 1, 0.1, 60)
  // A small fixed three-quarter angle exposes the base depth and bulb volume.
  camera.position.set(0.7, 0.5, 6)

  // 金属需要环境反射才有铝质感
  const pmrem = new PMREMGenerator(renderer)
  scene.environment = pmrem.fromScene(new RoomEnvironment(), 0.04).texture
  pmrem.dispose()

  scene.add(new AmbientLight(0xffe8c8, 0.52))
  const key = new DirectionalLight(0xfff2e0, 1.0)
  key.position.set(2.5, 3.5, 5)
  scene.add(key)
  const blueLight = new PointLight(0x2196ff, 5, 3.2, 2)
  blueLight.position.set(0, -1.05, 0.72)
  scene.add(blueLight)
  // A small pool of orange light under each bulb gives the aluminium face the
  // reflected warmth visible in the physical clock.
  for (const x of TUBE_X) {
    const tubeLight = new PointLight(0xff5b1a, 1.25, 1.65, 2)
    tubeLight.position.set(x, -0.08, 0.72)
    scene.add(tubeLight)
  }

  const digitTextures = Array.from({ length: 10 }, (_, d) => makeDigitTexture(String(d)))
  const glowTex = makeGlowTexture()
  const hexTex = makeHexTexture()
  const streakTex = makeStreakTexture()
  const blueTex = makeBlueGradient()
  const brushedTex = makeBrushedTexture()
  brushedTex.repeat.set(0.22, 0.22)

  // 共享几何体与材质
  const bulbGeo = new SphereGeometry(0.59, 48, 32)
  const meshDiscGeo = new CircleGeometry(0.535, 48)
  const digitPlaneGeo = new PlaneGeometry(0.7, 0.82)
  const glowPlaneGeo = new PlaneGeometry(1.2, 1.2)
  const streakPlaneGeo = new PlaneGeometry(0.54, 0.22)
  const socketGeo = new CylinderGeometry(0.32, 0.4, 0.26, 28)
  const collarGeo = new TorusGeometry(0.4, 0.055, 14, 40)
  const bulbRimGeo = new TorusGeometry(0.575, 0.014, 10, 48)
  const hexMat = new MeshBasicMaterial({
    map: hexTex,
    transparent: true,
    depthWrite: false,
  })
  const streakMat = new MeshBasicMaterial({
    map: streakTex,
    transparent: true,
    blending: AdditiveBlending,
    depthWrite: false,
    opacity: 0.42,
  })
  const socketMat = new MeshStandardMaterial({ color: 0x14100c, roughness: 0.7, metalness: 0.4 })
  const collarMat = new MeshStandardMaterial({ color: 0x565a61, roughness: 0.32, metalness: 0.9 })
  const rimMat = new MeshStandardMaterial({
    color: 0x7e8993,
    roughness: 0.18,
    metalness: 0.72,
    transparent: true,
    opacity: 0.5,
  })
  const glassMat = new ShaderMaterial({
    uniforms: {
      uColor: { value: new Color(0.72, 0.8, 0.9) },
      uAlpha: { value: 0.55 },
    },
    vertexShader: GLASS_VERT,
    fragmentShader: GLASS_FRAG,
    transparent: true,
    depthWrite: false,
    blending: AdditiveBlending,
    side: DoubleSide,
  })

  const warmOutlineMat = new LineBasicMaterial({
    color: 0xff9e3d,
    transparent: true,
    opacity: 0.48,
    blending: AdditiveBlending,
    depthWrite: false,
  })
  const coolOutlineMat = new LineBasicMaterial({
    color: 0x7acfff,
    transparent: true,
    opacity: 0.5,
    blending: AdditiveBlending,
    depthWrite: false,
  })

  // ── 铝面板（开四个圆孔）+ 底部支撑槽 ──
  const panelShape = new Shape()
  panelShape.moveTo(-2.95, -0.82)
  panelShape.lineTo(2.95, -0.82)
  panelShape.lineTo(2.95, 0.82)
  panelShape.lineTo(-2.95, 0.82)
  panelShape.closePath()
  for (const x of TUBE_X) {
    const hole = new Path()
    hole.absarc(x, 0, 0.44, 0, Math.PI * 2, true)
    panelShape.holes.push(hole)
  }
  const panelGeo = new ExtrudeGeometry(panelShape, {
    depth: 0.18,
    bevelEnabled: true,
    bevelThickness: 0.02,
    bevelSize: 0.02,
    bevelSegments: 2,
  })
  const panelMat = new MeshStandardMaterial({
    map: brushedTex,
    color: 0xd4d2ce,
    metalness: 0.64,
    roughness: 0.56,
    envMapIntensity: 0.48,
  })
  const panel = new Mesh(panelGeo, panelMat)
  panel.position.z = -0.2
  scene.add(panel)
  const panelOutline = new LineSegments(new EdgesGeometry(panelGeo, 18), coolOutlineMat)
  panelOutline.position.copy(panel.position)
  panelOutline.renderOrder = 5
  scene.add(panelOutline)

  // The photograph shows a deep graphite lower case below the thin aluminium
  // face. Separate pieces give the silhouette a readable edge at small sizes.
  const caseMat = new MeshStandardMaterial({ color: 0x171a1e, roughness: 0.54, metalness: 0.72 })
  const caseSideMat = new MeshStandardMaterial({ color: 0x0d1014, roughness: 0.62, metalness: 0.58 })
  const baseCase = new Mesh(new BoxGeometry(6.18, 0.3, 1.38), caseMat)
  baseCase.position.set(0, -0.99, 0.08)
  scene.add(baseCase)
  const baseTopGeo = new BoxGeometry(6.04, 0.1, 1.44)
  const baseTop = new Mesh(baseTopGeo, panelMat)
  baseTop.position.set(0, -0.82, 0.08)
  scene.add(baseTop)
  const baseOutline = new LineSegments(new EdgesGeometry(baseTopGeo), warmOutlineMat)
  baseOutline.position.copy(baseTop.position)
  baseOutline.renderOrder = 5
  scene.add(baseOutline)
  const baseFront = new Mesh(new BoxGeometry(6.08, 0.18, 0.08), caseSideMat)
  baseFront.position.set(0, -1.02, 0.8)
  scene.add(baseFront)
  const baseFrontOutline = new LineSegments(new EdgesGeometry(baseFront.geometry), coolOutlineMat)
  baseFrontOutline.position.copy(baseFront.position)
  baseFrontOutline.renderOrder = 5
  scene.add(baseFrontOutline)

  // Narrow side rails and countersunk fasteners make the plate read as a
  // mounted panel rather than a floating rectangle.
  const railMat = new MeshStandardMaterial({ color: 0x5c626b, roughness: 0.34, metalness: 0.86 })
  for (const x of [-2.9, 2.9]) {
    const rail = new Mesh(new BoxGeometry(0.07, 1.6, 0.23), railMat)
    rail.position.set(x, 0, 0.03)
    scene.add(rail)
  }
  const screwGeo = new CylinderGeometry(0.045, 0.045, 0.018, 16)
  const screwMat = new MeshStandardMaterial({ color: 0xc2c8ce, roughness: 0.22, metalness: 0.9 })
  for (const x of [-2.68, 2.68]) {
    for (const y of [-0.61, 0.61]) {
      const screw = new Mesh(screwGeo, screwMat)
      screw.rotation.x = Math.PI / 2
      screw.position.set(x, y, 0.09)
      scene.add(screw)
    }
  }

  // ── 每只管子：网栅盘 + 数字堆 + 辉光 + 玻璃泡 + 高光 ──
  const tubes: { mats: MeshBasicMaterial[]; targets: number[]; glow: MeshBasicMaterial; flash: number; active: number }[] = []
  for (let i = 0; i < 4; ++i) {
    const group = new Group()
    group.position.set(TUBE_X[i], 0, 0)

    const socket = new Mesh(socketGeo, socketMat)
    socket.rotation.x = Math.PI / 2
    socket.position.z = 0.02
    group.add(socket)

    const collar = new Mesh(collarGeo, collarMat)
    collar.position.z = 0.13
    group.add(collar)

    const meshDiscBack = new Mesh(meshDiscGeo, hexMat)
    meshDiscBack.position.z = 0.28
    meshDiscBack.renderOrder = 1
    const meshDiscFront = new Mesh(meshDiscGeo, hexMat)
    meshDiscFront.position.z = 0.46
    meshDiscFront.renderOrder = 1
    group.add(meshDiscBack, meshDiscFront)

    const mats: MeshBasicMaterial[] = []
    const targets: number[] = []
    for (let d = 0; d < 10; ++d) {
      const mat = new MeshBasicMaterial({
        map: digitTextures[d],
        transparent: true,
        blending: AdditiveBlending,
        depthTest: false,
        depthWrite: false,
        opacity: GHOST,
      })
      const digit = new Mesh(digitPlaneGeo, mat)
      // Keep every cathode layer just in front of the front mesh disc. The
      // layers still sit well inside the glass bulb, but the low digit (0/1)
      // must not disappear behind the depth-tested honeycomb plane.
      digit.position.set(0, 0, (d / 9) * 0.25 + 0.52)
      digit.renderOrder = 2
      group.add(digit)
      mats.push(mat)
      targets.push(GHOST)
    }

    const glowMat = new MeshBasicMaterial({
      map: glowTex,
      transparent: true,
      blending: AdditiveBlending,
      depthWrite: false,
      opacity: 0.05,
    })
    const glow = new Mesh(glowPlaneGeo, glowMat)
    glow.position.z = 0.52
    glow.renderOrder = 1
    group.add(glow)

    const bulb = new Mesh(bulbGeo, glassMat)
    bulb.position.z = 0.58
    bulb.renderOrder = 3
    group.add(bulb)

    const bulbRim = new Mesh(bulbRimGeo, rimMat)
    bulbRim.position.z = 0.59
    bulbRim.renderOrder = 4
    group.add(bulbRim)

    // A restrained technical outline keeps the glass readable against the
    // dark console without turning the tube into a solid wireframe cage.
    const bulbOutline = new LineSegments(new EdgesGeometry(bulbGeo, 8), warmOutlineMat)
    bulbOutline.position.z = 0.58
    bulbOutline.renderOrder = 5
    group.add(bulbOutline)

    const streak = new Mesh(streakPlaneGeo, streakMat)
    streak.position.set(-0.2, 0.25, 0.96)
    streak.rotation.z = -0.55
    streak.renderOrder = 4
    group.add(streak)

    scene.add(group)
    tubes.push({ mats, targets, glow: glowMat, flash: 0, active: -1 })
  }

  // ── 中缝氖泡冒号（暗色凹槽背板，避免橙色淹没在亮面板里）──
  const recessGeo = new CircleGeometry(0.11, 24)
  const recessMat = new MeshStandardMaterial({ color: 0x302820, roughness: 0.68, metalness: 0.45 })
  const neonGlassGeo = new SphereGeometry(0.09, 24, 16)
  const neonGlassMat = new ShaderMaterial({
    uniforms: {
      uColor: { value: new Color(0.75, 0.82, 0.92) },
      uAlpha: { value: 0.7 },
    },
    vertexShader: GLASS_VERT,
    fragmentShader: GLASS_FRAG,
    transparent: true,
    depthWrite: false,
    blending: AdditiveBlending,
    side: DoubleSide,
  })
  const neonGlowMat = new MeshBasicMaterial({
    map: glowTex,
    transparent: true,
    depthWrite: false,
    opacity: 0.06,
  })
  const neonElectrodeMat = new MeshBasicMaterial({ color: 0x464c55 })
  for (const y of [0.2, -0.2]) {
    const recess = new Mesh(recessGeo, recessMat)
    recess.position.set(0, y, 0.096)
    const glass = new Mesh(neonGlassGeo, neonGlassMat)
    glass.position.set(0, y, 0.36)
    glass.scale.set(1, 1.45, 1)
    glass.renderOrder = 3
    const glow = new Mesh(glowPlaneGeo, neonGlowMat)
    glow.position.set(0, y, 0.35)
    glow.scale.set(0.22, 0.22, 1)
    glow.renderOrder = 2
    const electrode = new Mesh(new PlaneGeometry(0.016, 0.1), neonElectrodeMat)
    electrode.position.set(0, y, 0.33)
    electrode.renderOrder = 2
    scene.add(recess, glass, glow, electrode)
  }

  // ── 蓝色灯带 ──
  const blueGlowMat = new MeshBasicMaterial({
    map: blueTex,
    transparent: true,
    blending: AdditiveBlending,
    depthWrite: false,
    opacity: 0.7,
  })
  const blueGlow = new Mesh(new PlaneGeometry(5.15, 0.52), blueGlowMat)
  blueGlow.position.set(0, -1.04, 0.84)
  blueGlow.renderOrder = 1
  scene.add(blueGlow)
  const blueStripMat = new MeshBasicMaterial({ color: 0x19bfff })
  const blueStrip = new Mesh(new BoxGeometry(5.15, 0.035, 0.026), blueStripMat)
  blueStrip.position.set(0, -1.08, 0.86)
  blueStrip.renderOrder = 2
  scene.add(blueStrip)

  // ── 相机取景：面板恰好填满画布 ──
  let baseDist = 8
  let fittedW = 0
  let fittedH = 0
  function fit(): void {
    const w = canvas.clientWidth || 340
    const h = canvas.clientHeight || 190
    fittedW = w
    fittedH = h
    renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2))
    renderer.setSize(w, h, false)
    camera.aspect = w / Math.max(h, 1)
    const tanHalf = Math.tan(((camera.fov / 2) * Math.PI) / 180)
    baseDist = Math.max(1.25 / tanHalf, 3.2 / (tanHalf * camera.aspect)) * 1.08
    camera.updateProjectionMatrix()
    renderNow()
  }
  new ResizeObserver(fit).observe(canvas)
  fit()

  const reducedMotion = matchMedia('(prefers-reduced-motion: reduce)').matches
  let targetX = 0
  let targetY = 0
  if (!reducedMotion) {
    window.addEventListener(
      'pointermove',
      (e) => {
        targetX = (e.clientX / window.innerWidth) * 2 - 1
        targetY = (e.clientY / window.innerHeight) * 2 - 1
      },
      { passive: true },
    )
  }

  const start = performance.now()
  let lastFrame = -1
  let lastStep = performance.now()
  let rafId = 0

  // 每帧推进：残影/亮态趋近目标、闪光衰减、相机视差与呼吸
  function step(dt: number, t: number): void {
    const decay = 1 - Math.exp(-dt * 12)
    for (const tube of tubes) {
      tube.flash *= Math.exp(-dt * 7)
      for (let d = 0; d < 10; ++d) {
        const m = tube.mats[d]
        m.opacity += (tube.targets[d] - m.opacity) * decay
      }
      tube.glow.opacity = 0.14 + tube.flash * 0.22 + (reducedMotion ? 0 : Math.sin(t * 1.7) * 0.02)
    }
    if (!reducedMotion) {
      const ease = 1 - Math.exp(-dt * 3)
      camera.position.x += (0.7 + targetX * 0.28 + Math.sin(t * 0.23) * 0.035 - camera.position.x) * ease
      camera.position.y += (0.5 - targetY * 0.18 - camera.position.y) * ease
    }
    camera.lookAt(0, -0.14, 0)
  }

  function renderNow(): void {
    camera.position.z = baseDist
    renderer.render(scene, camera)
  }

  function frame(now: number): void {
    rafId = requestAnimationFrame(frame)
    syncSize()
    if (now - lastFrame < 31) return // ~30fps，省电
    const dt = Math.min(0.1, (now - lastStep) / 1000)
    lastStep = now
    lastFrame = now
    step(dt, (now - start) / 1000)
    renderNow()
  }

  function syncSize(): void {
    if (canvas.clientWidth !== fittedW || canvas.clientHeight !== fittedH) fit()
  }

  function onVisibility(): void {
    if (document.hidden) {
      cancelAnimationFrame(rafId)
      rafId = 0
    } else {
      lastStep = performance.now()
      if (rafId === 0) rafId = requestAnimationFrame(frame)
    }
  }
  document.addEventListener('visibilitychange', onVisibility)

  function setTime(h: number, m: number, colonOn: boolean): void {
    syncSize()
    const digits = [Math.floor(h / 10), h % 10, Math.floor(m / 10), m % 10]
    for (let i = 0; i < 4; ++i) {
      const tube = tubes[i]
      if (tube.active !== digits[i]) {
        tube.active = digits[i]
        tube.flash = 1
      }
      for (let d = 0; d < 10; ++d) {
        const active = d === digits[i]
        tube.targets[d] = active ? 0.82 : GHOST
        tube.mats[d].opacity = active ? 0.82 : GHOST
      }
    }
    neonGlowMat.opacity = colonOn ? 1 : 0.06
    renderNow()
  }

  function setBlank(): void {
    syncSize()
    for (const tube of tubes) {
      tube.active = -1
      tube.flash = 0
      tube.targets.fill(GHOST)
      tube.mats.forEach((mat) => {
        mat.opacity = GHOST
      })
    }
    neonGlowMat.opacity = 0.06
    renderNow()
  }

  lastStep = performance.now()
  rafId = requestAnimationFrame(frame)
  return { setTime, setBlank }
}
