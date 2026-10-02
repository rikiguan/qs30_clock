// three.js 立体辉光管时钟，按实机 QS30 球形泡照片建模：
// 透明亚克力整板（无开孔）前挂 4 只球形玻璃泡，泡内是按景深
// 堆叠的线材数字，中缝两只氖泡作冒号，底壳为阳极氧化铝合金。
import {
  AdditiveBlending,
  AmbientLight,
  BoxGeometry,
  BufferGeometry,
  CanvasTexture,
  Color,
  CurvePath,
  CylinderGeometry,
  DirectionalLight,
  DoubleSide,
  EdgesGeometry,
  ExtrudeGeometry,
  Group,
  LineBasicMaterial,
  LineCurve3,
  LineSegments,
  Mesh,
  MeshBasicMaterial,
  MeshPhysicalMaterial,
  MeshStandardMaterial,
  Path,
  PerspectiveCamera,
  PlaneGeometry,
  PointLight,
  PMREMGenerator,
  Scene,
  ShaderMaterial,
  Shape,
  SphereGeometry,
  SRGBColorSpace,
  TubeGeometry,
  Vector3,
  WebGLRenderer,
} from 'three'
import { RoomEnvironment } from 'three/examples/jsm/environments/RoomEnvironment.js'
import { mergeGeometries } from 'three/examples/jsm/utils/BufferGeometryUtils.js'

// The real QS-30 has four bulbs in two pairs with the neon colon between
// them; the wider middle gap keeps the colon from feeling squeezed.
const TUBE_X = [-2.05, -0.75, 0.75, 2.05]
// 点亮时数字丝的自发光强度
const LIT = 6.5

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

// ── 立体线材数字：每只数字由若干条折线弯成金属丝（TubeGeometry）──

function ellipseStroke(cx: number, cy: number, rx: number, ry: number, n = 16): number[][] {
  const pts: number[][] = []
  for (let i = 0; i <= n; ++i) {
    const a = (i / n) * Math.PI * 2 - Math.PI / 2
    pts.push([cx + Math.cos(a) * rx, cy + Math.sin(a) * ry])
  }
  return pts
}

// 单位字形空间（x/y 约 ±0.5），每个数字是一组折线，经 Catmull-Rom 平滑成弯丝
const DIGIT_STROKES: number[][][][] = [
  [ellipseStroke(0, 0, 0.3, 0.44)], // 0
  [
    [[-0.14, 0.36], [0.04, 0.3]],
    [[0.04, 0.3], [0.04, -0.46]],
  ], // 1
  [
    [
      [-0.26, 0.3], [-0.16, 0.44], [0.04, 0.46], [0.22, 0.36], [0.26, 0.2],
      [0.18, 0.04], [-0.16, -0.22], [-0.26, -0.36], [-0.12, -0.46], [0.14, -0.46], [0.26, -0.4],
    ],
  ], // 2
  [
    [
      [-0.24, 0.44], [0.08, 0.46], [0.24, 0.32], [0.24, 0.14], [0.1, 0.02],
      [0.26, -0.08], [0.26, -0.3], [0.08, -0.46], [-0.24, -0.44],
    ],
  ], // 3
  [
    [[0.16, 0.46], [-0.26, -0.08]],
    [[-0.3, -0.12], [0.3, -0.12]],
    [[0.18, 0.1], [0.18, -0.46]],
  ], // 4
  [
    [
      [0.24, 0.44], [-0.18, 0.46], [-0.26, 0.2], [-0.1, 0.08], [0.12, 0.06],
      [0.24, -0.06], [0.24, -0.28], [0.12, -0.44], [-0.12, -0.46], [-0.26, -0.38],
    ],
  ], // 5
  [
    [
      [0.22, 0.42], [0.04, 0.46], [-0.16, 0.38], [-0.26, 0.18], [-0.26, -0.2],
      [-0.16, -0.4], [0.04, -0.46], [0.2, -0.38], [0.24, -0.22], [0.14, -0.06],
      [-0.08, -0.12], [-0.24, -0.28],
    ],
  ], // 6
  [[[-0.28, 0.44], [0.26, 0.44], [0.04, -0.12], [-0.04, -0.46]]], // 7
  [ellipseStroke(0, 0.24, 0.2, 0.22), ellipseStroke(0, -0.22, 0.24, 0.24)], // 8
  [
    [
      [-0.22, -0.42], [-0.04, -0.46], [0.16, -0.38], [0.26, -0.18], [0.26, 0.2],
      [0.16, 0.38], [-0.04, 0.46], [-0.18, 0.38], [-0.24, 0.22], [-0.12, 0.06],
      [0.1, 0.12], [0.24, 0.28],
    ],
  ], // 9
]

// 折线按最大段长细分，让弯丝由短直段组成——顺滑但没有样条过冲的歪扭感
function subdivided(points: number[][], maxLen: number): Vector3[] {
  const out: Vector3[] = []
  for (let i = 0; i < points.length - 1; ++i) {
    const ax = points[i][0] * 0.44
    const ay = points[i][1] * 0.66
    const bx = points[i + 1][0] * 0.44
    const by = points[i + 1][1] * 0.66
    const steps = Math.max(1, Math.ceil(Math.hypot(bx - ax, by - ay) / maxLen))
    for (let s = 0; s < steps; ++s) {
      out.push(new Vector3(ax + ((bx - ax) * s) / steps, ay + ((by - ay) * s) / steps, 0))
    }
  }
  const last = points[points.length - 1]
  out.push(new Vector3(last[0] * 0.44, last[1] * 0.66, 0))
  return out
}

function buildDigitGeometry(strokes: number[][][]): BufferGeometry {
  const parts: BufferGeometry[] = []
  for (const stroke of strokes) {
    const pts = subdivided(stroke, 0.12)
    const path = new CurvePath<Vector3>()
    for (let i = 0; i < pts.length - 1; ++i) {
      path.add(new LineCurve3(pts[i], pts[i + 1]))
    }
    parts.push(new TubeGeometry(path, pts.length * 2, 0.022, 6, false))
  }
  const merged = mergeGeometries(parts)
  parts.forEach((g) => g.dispose())
  return merged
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
  // A small pool of orange light under each bulb gives the aluminium face the
  // reflected warmth visible in the physical clock.
  for (const x of TUBE_X) {
    const tubeLight = new PointLight(0xff5b1a, 1.25, 1.65, 2)
    tubeLight.position.set(x, -0.08, 0.72)
    scene.add(tubeLight)
  }

  const digitGeos = DIGIT_STROKES.map(buildDigitGeometry)
  const glowTex = makeGlowTexture()
  const streakTex = makeStreakTexture()

  // 共享几何体与材质
  // 玻璃泡 = 短圆柱侧壁 + 前端圆弧顶盖，是有厚度的玻璃柱体
  const BULB_R = 0.51
  const WALL_LEN = 0.42
  const bulbWallGeo = new CylinderGeometry(BULB_R, BULB_R, WALL_LEN, 48, 1, true)
  const bulbDomeGeo = new SphereGeometry(BULB_R, 48, 24, 0, Math.PI * 2, 0, Math.PI / 2)
  const bulbBackRingGeo = new CylinderGeometry(BULB_R - 0.018, BULB_R - 0.018, 0.03, 48, 1, true)
  const glowPlaneGeo = new PlaneGeometry(1.2, 1.2)
  const streakPlaneGeo = new PlaneGeometry(0.54, 0.22)
  const streakMat = new MeshBasicMaterial({
    map: streakTex,
    transparent: true,
    blending: AdditiveBlending,
    depthWrite: false,
    opacity: 0.42,
  })
  // 数字丝：未点亮是暗色金属，点亮时自发光
  const wireBase = { color: 0x2b1c12, roughness: 0.5, metalness: 0.55, emissive: 0xff6a1a }
  // 玻璃：真实 PBR 透明玻璃，高透亮，环境反射给体积感但不发雾
  const glassMat = new MeshPhysicalMaterial({
    color: 0xf4f8fa,
    metalness: 0,
    roughness: 0.05,
    transparent: true,
    opacity: 0.07,
    envMapIntensity: 0.65,
    clearcoat: 1,
    clearcoatRoughness: 0.05,
    depthWrite: false,
  })
  // 玻璃打光描边：套在柱体外的菲涅尔壳，与亚克力板同款边缘光
  const glassRimMat = new ShaderMaterial({
    uniforms: {
      uColor: { value: new Color(1.0, 0.72, 0.4) },
      uAlpha: { value: 0.65 },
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
  // 描边统一用琥珀暖色，与辉光主题一致
  const edgeOutlineMat = new LineBasicMaterial({
    color: 0xffbf80,
    transparent: true,
    opacity: 0.5,
    blending: AdditiveBlending,
    depthWrite: false,
  })

  // ── 透明亚克力立板（整块无开孔）+ 阳极氧化铝底壳 ──
  const panelShape = new Shape()
  panelShape.moveTo(-3.1, -0.75)
  panelShape.lineTo(3.1, -0.75)
  panelShape.lineTo(3.1, 0.75)
  panelShape.lineTo(-3.1, 0.75)
  panelShape.closePath()
  const panelGeo = new ExtrudeGeometry(panelShape, {
    depth: 0.18,
    bevelEnabled: true,
    bevelThickness: 0.02,
    bevelSize: 0.02,
    bevelSegments: 2,
  })
  // 立板是透明亚克力：正面近乎全透但保留一层薄薄的乳白存在感，
  // 斜视角与切边泛出淡青色边缘光，管座和底壳会透过板身隐约可见。
  const acrylicMat = new ShaderMaterial({
    uniforms: {
      uColor: { value: new Color(0.9, 0.8, 0.66) },
      uAlpha: { value: 0.85 },
    },
    vertexShader: GLASS_VERT,
    fragmentShader: GLASS_FRAG,
    transparent: true,
    depthWrite: false,
    side: DoubleSide,
  })
  const panel = new Mesh(panelGeo, acrylicMat)
  panel.position.z = -0.2
  scene.add(panel)
  const panelOutline = new LineSegments(new EdgesGeometry(panelGeo, 18), edgeOutlineMat)
  panelOutline.position.copy(panel.position)
  panelOutline.renderOrder = 5
  scene.add(panelOutline)

  // 底壳是阳极氧化铝合金：哑光银灰，轻薄一整条，前脸四周带倒角边。
  const caseMat = new MeshStandardMaterial({ color: 0x878d95, roughness: 0.48, metalness: 0.82, envMapIntensity: 0.5 })
  const baseShape = new Shape()
  baseShape.moveTo(-3.1, -0.125)
  baseShape.lineTo(3.1, -0.125)
  baseShape.lineTo(3.1, 0.125)
  baseShape.lineTo(-3.1, 0.125)
  baseShape.closePath()
  const baseDepth = 1.16
  const baseChannelGeo = new ExtrudeGeometry(baseShape, {
    depth: baseDepth,
    bevelEnabled: true,
    bevelThickness: 0.045,
    bevelSize: 0.045,
    bevelSegments: 2,
  })
  const baseChannel = new Mesh(baseChannelGeo, caseMat)
  baseChannel.position.set(0, -1.01, 0.06 - baseDepth / 2)
  scene.add(baseChannel)
  const baseOutline = new LineSegments(new EdgesGeometry(baseChannelGeo, 25), warmOutlineMat)
  baseOutline.position.copy(baseChannel.position)
  baseOutline.renderOrder = 5
  scene.add(baseOutline)

  // ── 每只管子：只显示当前数字的一根线材 + 辉光 + 玻璃泡 + 高光 ──
  const tubes: {
    mats: MeshStandardMaterial[]
    digits: Mesh[]
    glowNear: Mesh
    glowFar: Mesh
    flash: number
    active: number
  }[] = []
  for (let i = 0; i < 4; ++i) {
    const group = new Group()
    group.position.set(TUBE_X[i], 0, 0)

    const mats: MeshStandardMaterial[] = []
    const digits: Mesh[] = []
    for (let d = 0; d < 10; ++d) {
      const mat = new MeshStandardMaterial({
        color: wireBase.color,
        roughness: wireBase.roughness,
        metalness: wireBase.metalness,
        emissive: wireBase.emissive,
        emissiveIntensity: LIT,
      })
      const digit = new Mesh(digitGeos[d], mat)
      // 数字丝沿管轴略有景深错落；只显示当前数字，其余隐藏。
      digit.position.set(0, 0, 0.3 + (d / 9) * 0.16)
      digit.visible = false
      group.add(digit)
      mats.push(mat)
      digits.push(digit)
    }

    // 双层辉光光晕：贴身亮晕 + 大范围柔晕，跟随点亮的数字位置
    const glowNearMat = new MeshBasicMaterial({
      map: glowTex,
      transparent: true,
      blending: AdditiveBlending,
      depthWrite: false,
      opacity: 0.04,
    })
    const glowFarMat = new MeshBasicMaterial({
      map: glowTex,
      transparent: true,
      blending: AdditiveBlending,
      depthWrite: false,
      opacity: 0.03,
    })
    const glowNear = new Mesh(glowPlaneGeo, glowNearMat)
    glowNear.scale.set(0.62, 0.8, 1)
    glowNear.position.z = 0.36
    glowNear.renderOrder = 1
    const glowFar = new Mesh(glowPlaneGeo, glowFarMat)
    glowFar.scale.set(1.35, 1.35, 1)
    glowFar.position.z = 0.34
    glowFar.renderOrder = 1
    group.add(glowFar, glowNear)

    // 玻璃柱体：侧壁 + 前端圆顶，背口一圈细环表示玻璃壁厚
    const bulbBackZ = 0.14
    const wall = new Mesh(bulbWallGeo, glassMat)
    wall.rotation.x = Math.PI / 2
    wall.position.z = bulbBackZ + WALL_LEN / 2
    wall.renderOrder = 3
    const dome = new Mesh(bulbDomeGeo, glassMat)
    dome.rotation.x = Math.PI / 2
    dome.position.z = bulbBackZ + WALL_LEN
    dome.renderOrder = 3
    group.add(wall, dome)

    // 打光描边：略放大的菲涅尔壳勾出玻璃轮廓，柱顶结合缘与背口各一道圆环
    const rimWall = new Mesh(bulbWallGeo, glassRimMat)
    rimWall.rotation.x = Math.PI / 2
    rimWall.position.z = wall.position.z
    rimWall.scale.set(1.015, 1.015, 1.02)
    rimWall.renderOrder = 4
    const rimDome = new Mesh(bulbDomeGeo, glassRimMat)
    rimDome.rotation.x = Math.PI / 2
    rimDome.position.z = dome.position.z
    rimDome.scale.set(1.015, 1.015, 1.02)
    rimDome.renderOrder = 4
    group.add(rimWall, rimDome)

    const bulbOutline = new LineSegments(new EdgesGeometry(bulbBackRingGeo, 30), edgeOutlineMat)
    bulbOutline.rotation.x = Math.PI / 2
    bulbOutline.position.z = bulbBackZ + 0.03
    bulbOutline.renderOrder = 5
    group.add(bulbOutline)
    const frontRim = new LineSegments(new EdgesGeometry(bulbBackRingGeo, 30), edgeOutlineMat)
    frontRim.rotation.x = Math.PI / 2
    frontRim.position.z = bulbBackZ + WALL_LEN
    frontRim.renderOrder = 5
    group.add(frontRim)

    const streak = new Mesh(streakPlaneGeo, streakMat)
    streak.position.set(-0.24, 0.3, 0.9)
    streak.rotation.z = -0.2
    streak.renderOrder = 4
    group.add(streak)

    scene.add(group)
    tubes.push({ mats, digits, glowNear, glowFar, flash: 0, active: -1 })
  }

  // ── 中缝氖泡冒号（与管子同款 PBR 玻璃，正圆泡体）──
  const neonGlassGeo = new SphereGeometry(0.09, 24, 16)
  const neonGlassMat = new MeshPhysicalMaterial({
    color: 0xf4f8fa,
    metalness: 0,
    roughness: 0.05,
    transparent: true,
    opacity: 0.1,
    envMapIntensity: 0.65,
    clearcoat: 1,
    clearcoatRoughness: 0.05,
    depthWrite: false,
  })
  const neonGlowMat = new MeshBasicMaterial({
    map: glowTex,
    transparent: true,
    depthWrite: false,
    opacity: 0.06,
  })
  const neonElectrodeMat = new MeshBasicMaterial({ color: 0x464c55 })
  // 点亮时的炽热灯丝芯：光晕贴图 alpha 有上限，实心亮芯保证足够的亮度
  const neonCoreMat = new MeshBasicMaterial({ color: 0xffd9a0 })
  const neonCoreGeo = new SphereGeometry(0.038, 14, 10)
  const neonCores: Mesh[] = []
  for (const y of [0.2, -0.2]) {
    const glass = new Mesh(neonGlassGeo, neonGlassMat)
    glass.position.set(0, y, 0.36)
    glass.scale.set(1, 1.1, 1)
    glass.renderOrder = 3
    const core = new Mesh(neonCoreGeo, neonCoreMat)
    core.position.set(0, y, 0.34)
    core.scale.set(1, 1.15, 1)
    core.visible = false
    const glow = new Mesh(glowPlaneGeo, neonGlowMat)
    glow.position.set(0, y, 0.32)
    glow.scale.set(0.26, 0.26, 1)
    glow.renderOrder = 2
    const electrode = new Mesh(new PlaneGeometry(0.016, 0.1), neonElectrodeMat)
    electrode.position.set(0, y, 0.3)
    electrode.renderOrder = 2
    neonCores.push(core)
    scene.add(glass, core, glow, electrode)
  }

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
    baseDist = Math.max(1.35 / tanHalf, 3.3 / (tanHalf * camera.aspect)) * 1.08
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

  // 每帧推进：换位闪灼衰减、光晕呼吸、相机视差与呼吸
  function step(dt: number, t: number): void {
    const flicker = reducedMotion ? 0 : Math.sin(t * 1.7) * 0.02
    for (const tube of tubes) {
      tube.flash *= Math.exp(-dt * 7)
      const m = tube.mats[tube.active]
      if (m !== undefined) m.emissiveIntensity = LIT + tube.flash * 2.2
      tube.glowNear.material as MeshBasicMaterial
      ;(tube.glowNear.material as MeshBasicMaterial).opacity =
        0.4 + tube.flash * 0.45 + flicker
      ;(tube.glowFar.material as MeshBasicMaterial).opacity =
        0.2 + tube.flash * 0.28 + flicker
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
      // 只显示当前数字，其余全部隐藏
      tube.digits.forEach((mesh, d) => {
        mesh.visible = d === digits[i]
      })
      // 光晕跟随点亮的数字所在景深
      const z = 0.3 + (digits[i] / 9) * 0.16
      tube.glowNear.position.z = z
      tube.glowFar.position.z = z - 0.02
      tube.mats[digits[i]].emissiveIntensity = LIT + tube.flash * 2.2
    }
    neonGlowMat.opacity = colonOn ? 1 : 0.06
    neonCores.forEach((core) => {
      core.visible = colonOn
    })
    renderNow()
  }

  function setBlank(): void {
    syncSize()
    for (const tube of tubes) {
      tube.active = -1
      tube.flash = 0
      tube.digits.forEach((mesh) => {
        mesh.visible = false
      })
      ;(tube.glowNear.material as MeshBasicMaterial).opacity = 0.04
      ;(tube.glowFar.material as MeshBasicMaterial).opacity = 0.03
    }
    neonGlowMat.opacity = 0.06
    neonCores.forEach((core) => {
      core.visible = false
    })
    renderNow()
  }

  lastStep = performance.now()
  rafId = requestAnimationFrame(frame)
  return { setTime, setBlank }
}
