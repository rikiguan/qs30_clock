// Procedural QS–30: round glass envelopes, wire cathodes and brushed aluminium.
// Shared geometry and canvas textures keep the complete offline page small.
import {
  AdditiveBlending, AmbientLight, BoxGeometry, BufferGeometry, CanvasTexture,
  CatmullRomCurve3, CircleGeometry, Color, CylinderGeometry, DirectionalLight,
  ExtrudeGeometry, Float32BufferAttribute, Group, LineBasicMaterial, LineCurve3,
  LineSegments, Mesh, MeshBasicMaterial, MeshPhysicalMaterial, MeshStandardMaterial,
  PerspectiveCamera, PlaneGeometry, PMREMGenerator, PointLight, Scene, ShaderMaterial,
  Shape, SphereGeometry, SRGBColorSpace, TorusGeometry, TubeGeometry, Vector3, WebGLRenderer,
} from 'three'
import { RoomEnvironment } from 'three/examples/jsm/environments/RoomEnvironment.js'
import { mergeGeometries } from 'three/examples/jsm/utils/BufferGeometryUtils.js'

export interface TubeClock {
  setTime(h: number, m: number, colonOn: boolean): void
  setBlank(): void
  resetView(): void
}

const TUBE_X = [-2.19, -0.79, 0.79, 2.19]
const DEFAULT_YAW = -0.12
const DEFAULT_PITCH = 0.16

function ellipseStroke(cx: number, cy: number, rx: number, ry: number, n = 16): number[][] {
  const pts: number[][] = []
  for (let i = 0; i <= n; ++i) {
    const a = (i / n) * Math.PI * 2 - Math.PI / 2
    pts.push([cx + Math.cos(a) * rx, cy + Math.sin(a) * ry])
  }
  return pts
}

// Each digit is bent wire, with gently rounded corners rather than seven segments.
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


function canvasTexture(w: number, h: number, draw: (ctx: CanvasRenderingContext2D) => void): CanvasTexture {
  const canvas = document.createElement('canvas')
  canvas.width = w
  canvas.height = h
  const ctx = canvas.getContext('2d')
  if (!ctx) throw new Error('2d canvas unavailable')
  draw(ctx)
  const texture = new CanvasTexture(canvas)
  texture.colorSpace = SRGBColorSpace
  return texture
}

function wireGeometry(strokes: number[][][]): BufferGeometry {
  const parts = strokes.map((stroke) => {
    const points = stroke.map(([x, y]) => new Vector3(x * 0.83, y * 0.96, 0))
    const path = points.length === 2
      ? new LineCurve3(points[0], points[1])
      : new CatmullRomCurve3(points, false, 'centripetal')
    return new TubeGeometry(path, Math.max(8, points.length * 6), 0.011, 6, false)
  })
  const geometry = mergeGeometries(parts)
  parts.forEach((part) => part.dispose())
  return geometry
}

// A halo follows each wire, so the centre of the bulb never becomes a solid flare.
function digitGlow(strokes: number[][][]): CanvasTexture {
  return canvasTexture(192, 256, (ctx) => {
    ctx.lineCap = 'round'
    ctx.lineJoin = 'round'
    ctx.strokeStyle = '#ff6b20'
    for (const [blur, alpha, width] of [[15, 0.6, 6], [5, 0.85, 4]]) {
      ctx.shadowColor = '#ff6416'
      ctx.shadowBlur = blur
      ctx.globalAlpha = alpha
      ctx.lineWidth = width
      for (const stroke of strokes) {
        ctx.beginPath()
        stroke.forEach(([x, y], i) => {
          const px = 96 + x * 0.83 / 0.95 * 192
          const py = 128 - y * 0.96 / 1.22 * 256
          if (i === 0) ctx.moveTo(px, py)
          else ctx.lineTo(px, py)
        })
        ctx.stroke()
      }
    }
  })
}

function radialTexture(color: string): CanvasTexture {
  return canvasTexture(128, 128, (ctx) => {
    const gradient = ctx.createRadialGradient(64, 64, 0, 64, 64, 64)
    gradient.addColorStop(0, color)
    gradient.addColorStop(1, 'transparent')
    ctx.fillStyle = gradient
    ctx.fillRect(0, 0, 128, 128)
  })
}

function bevelBox(w: number, h: number, d: number, bevel: number): BufferGeometry {
  const shape = new Shape()
  const x = w / 2 - bevel
  const y = h / 2 - bevel
  shape.moveTo(-x, -y)
  shape.lineTo(x, -y)
  shape.lineTo(x, y)
  shape.lineTo(-x, y)
  shape.closePath()
  const geometry = new ExtrudeGeometry(shape, {
    depth: d - bevel * 2, bevelEnabled: true, bevelSize: bevel,
    bevelThickness: bevel, bevelSegments: 3, steps: 1,
  })
  geometry.translate(0, 0, -d / 2 + bevel)
  return geometry
}

function honeycombGeometry(): BufferGeometry {
  const positions: number[] = []
  const radius = 0.048
  // Three unique edges per hexagon form a continuous, fine anode mesh.
  for (let col = -8; col <= 8; col++) {
    for (let row = -8; row <= 8; row++) {
      const cx = col * radius * 1.5
      const cy = (row + (col & 1) / 2) * radius * Math.sqrt(3)
      for (let side = 0; side < 3; side++) {
        const a = side * Math.PI / 3
        const b = (side + 1) * Math.PI / 3
        const x1 = cx + Math.cos(a) * radius
        const y1 = cy + Math.sin(a) * radius
        const x2 = cx + Math.cos(b) * radius
        const y2 = cy + Math.sin(b) * radius
        if (Math.hypot(x1, y1) < 0.50 && Math.hypot(x2, y2) < 0.50) {
          positions.push(x1, y1, 0, x2, y2, 0)
        }
      }
    }
  }
  return new BufferGeometry().setAttribute('position', new Float32BufferAttribute(positions, 3))
}

export function startTubeClock(canvas: HTMLCanvasElement): TubeClock | null {
  let renderer: WebGLRenderer
  try {
    renderer = new WebGLRenderer({ canvas, alpha: true, antialias: true, powerPreference: 'low-power' })
  } catch {
    canvas.hidden = true
    return null
  }
  renderer.setClearColor(0x000000, 0)
  renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 1.75))
  const scene = new Scene()
  const camera = new PerspectiveCamera(30, 1, 0.1, 80)
  const model = new Group()
  scene.add(model)
  const environment = new RoomEnvironment()
  const pmrem = new PMREMGenerator(renderer)
  scene.environment = pmrem.fromScene(environment, 0.06).texture
  environment.dispose()
  pmrem.dispose()
  scene.add(new AmbientLight(0xe9eadc, 0.85))
  const key = new DirectionalLight(0xffefd7, 2.2)
  key.position.set(-3, 6, 5)
  const fill = new DirectionalLight(0xc4e1e9, 1.4)
  fill.position.set(4, 2, -1)
  scene.add(key, fill)

  const aluminium = new MeshStandardMaterial({ color: 0x9a9c95, metalness: 0.84, roughness: 0.31, envMapIntensity: 0.85 })
  const darkMetal = new MeshStandardMaterial({ color: 0x333b38, metalness: 0.72, roughness: 0.38 })
  const polished = new MeshStandardMaterial({ color: 0xa5aca3, metalness: 0.94, roughness: 0.2 })
  const rubber = new MeshStandardMaterial({ color: 0x151a16, roughness: 0.88 })
  const glass = new MeshPhysicalMaterial({
    color: 0xdbe4e0, metalness: 0, roughness: 0.08, transparent: true,
    opacity: 0.075, clearcoat: 1, clearcoatRoughness: 0.12, envMapIntensity: 0.85, depthWrite: false,
  })
  const glassRim = new ShaderMaterial({
    uniforms: { tint: { value: new Color(0xbed4d1) } },
    vertexShader: 'varying vec3 n; varying vec3 v; void main() { vec4 p = modelViewMatrix * vec4(position, 1.0); n = normalMatrix * normal; v = -p.xyz; gl_Position = projectionMatrix * p; }',
    fragmentShader: 'uniform vec3 tint; varying vec3 n; varying vec3 v; void main() { float f = pow(1.0 - abs(dot(normalize(n), normalize(v))), 3.5); gl_FragColor = vec4(tint, f * 0.18); }',
    transparent: true, depthWrite: false,
  })

  function addMesh(geometry: BufferGeometry, material: MeshStandardMaterial | MeshBasicMaterial | ShaderMaterial, x: number, y: number, z: number, parent: Group = model): Mesh {
    const mesh = new Mesh(geometry, material)
    mesh.position.set(x, y, z)
    parent.add(mesh)
    return mesh
  }

  // A low, substantial aluminium plinth, recessed seam and cyan underglow.
  addMesh(bevelBox(6.32, 0.32, 1.55, 0.06), aluminium, 0, -0.98, 0.12)
  addMesh(bevelBox(6.08, 0.045, 1.34, 0.012), polished, 0, -0.805, 0.12)
  addMesh(bevelBox(6.05, 0.08, 1.35, 0.022), darkMetal, 0, -1.165, 0.12)
  addMesh(new BoxGeometry(5.7, 0.012, 0.014), new MeshBasicMaterial({ color: 0x477f88 }), 0, -1.188, 0.80)
  for (const x of [-2.5, 2.5]) {
    addMesh(bevelBox(0.58, 0.13, 0.64, 0.025), rubber, x, -1.25, 0.05)
  }
  const floor = addMesh(new PlaneGeometry(8.3, 3), new MeshBasicMaterial({ map: radialTexture('#000000'), transparent: true, opacity: 0.55, depthWrite: false }), 0, -1.33, 0.2)
  floor.rotation.x = -Math.PI / 2
  const underlight = addMesh(new PlaneGeometry(5.8, 1.9), new MeshBasicMaterial({ map: radialTexture('#4793a7'), transparent: true, blending: AdditiveBlending, opacity: 0.19, depthWrite: false }), 0, -1.32, 0.5)
  underlight.rotation.x = -Math.PI / 2

  // A single smoked acrylic backplate and four front-facing tube sockets.
  const acrylic = new MeshPhysicalMaterial({ color: 0x818c7f, metalness: 0.08, roughness: 0.22, transparent: true, opacity: 0.2, depthWrite: false, clearcoat: 1 })
  const panel = addMesh(bevelBox(6.02, 1.63, 0.105, 0.035), acrylic, 0, 0.025, -0.31)
  panel.renderOrder = 1
  addMesh(new BoxGeometry(5.91, 0.026, 0.026), polished, 0, 0.836, -0.31)
  addMesh(new BoxGeometry(5.93, 0.034, 0.15), darkMetal, 0, -0.778, -0.31)
  const boltGeo = new CylinderGeometry(0.038, 0.038, 0.025, 12)
  for (const x of [-2.85, 2.85]) {
    for (const y of [-0.63, 0.68]) {
      const bolt = addMesh(boltGeo, polished, x, y, -0.238)
      bolt.rotation.x = Math.PI / 2
      addMesh(new BoxGeometry(0.04, 0.007, 0.002), darkMetal, x, y, -0.222)
    }
  }
  const labelTexture = canvasTexture(2048, 64, (ctx) => {
    ctx.fillStyle = '#42473f'
    ctx.font = '500 32px monospace'
    ctx.textAlign = 'left'
    ctx.fillText('QS–30', 44, 43)
    ctx.textAlign = 'right'
    ctx.font = '24px monospace'
    ctx.fillText('N I X I E   C L O C K', 2004, 40)
  })
  addMesh(new PlaneGeometry(5.78, 0.17), new MeshBasicMaterial({ map: labelTexture, transparent: true, depthWrite: false }), 0, -0.978, 0.901)

  const wireGeometries = DIGIT_STROKES.map(wireGeometry)
  const glowTextures = DIGIT_STROKES.map(digitGlow)
  const sphereGeo = new SphereGeometry(0.615, 48, 32)
  const socketGeo = new CylinderGeometry(0.385, 0.385, 0.26, 40)
  const anodeGeo = honeycombGeometry()
  const anodeMat = new LineBasicMaterial({ color: 0xae8d62, transparent: true, opacity: 0.16, depthWrite: false })
  const ringGeo = new TorusGeometry(0.504, 0.017, 8, 64)
  const faceGeo = new CircleGeometry(0.50, 64)
  const faceMat = new MeshStandardMaterial({ color: 0x0d110c, roughness: 0.62, metalness: 0.5 })
  const wireMaterial = new MeshBasicMaterial({ color: 0xffa054, toneMapped: false })
  const sleepingMaterial = new MeshBasicMaterial({ color: 0x9c7451, transparent: true, opacity: 0.055, depthWrite: false })
  const glowGeometry = new PlaneGeometry(0.95, 1.22)
  const poolTexture = radialTexture('#ff7b28')
  const tubes: { wires: Mesh[]; ghosts: Mesh[]; halo: Mesh<PlaneGeometry, MeshBasicMaterial>; pool: Mesh<PlaneGeometry, MeshBasicMaterial>; light: PointLight; active: number; flash: number }[] = []

  for (const x of TUBE_X) {
    const tube = new Group()
    tube.position.set(x, 0.02, 0)
    model.add(tube)
    const socket = addMesh(socketGeo, darkMetal, 0, 0, -0.14, tube)
    socket.rotation.x = Math.PI / 2
    for (const z of [-0.21, -0.03]) {
      addMesh(new TorusGeometry(0.385, 0.022, 8, 48), polished, 0, 0, z, tube)
    }
    addMesh(faceGeo, faceMat, 0, 0, 0.18, tube)
    addMesh(ringGeo, darkMetal, 0, 0, 0.255, tube)
    // Fine metal mesh and electrode posts give depth behind the glowing glyph.
    const anode = new LineSegments(anodeGeo, anodeMat)
    anode.position.z = 0.28
    tube.add(anode)
    for (const dx of [-0.39, 0.39]) {
      addMesh(new CylinderGeometry(0.008, 0.008, 0.69, 6), polished, dx, 0, 0.34, tube)
    }
    const wires: Mesh[] = []
    const ghosts: Mesh[] = []
    for (let d = 0; d < 10; d++) {
      const wire = addMesh(wireGeometries[d], wireMaterial, 0, 0, 0.49, tube)
      wire.visible = false
      wires.push(wire)
      const ghost = addMesh(wireGeometries[d], sleepingMaterial, 0, 0, 0.32 + d * 0.011, tube)
      ghosts.push(ghost)
    }
    const halo = new Mesh(glowGeometry, new MeshBasicMaterial({ map: glowTextures[0], transparent: true, depthWrite: false, blending: AdditiveBlending, opacity: 0 }))
    halo.position.z = 0.50
    halo.renderOrder = 2
    tube.add(halo)
    const bulb = addMesh(sphereGeo, glass, 0, 0, 0.28, tube)
    bulb.scale.z = 0.95
    bulb.renderOrder = 3
    const rim = addMesh(sphereGeo, glassRim, 0, 0, 0.28, tube)
    rim.scale.set(1.002, 1.002, 0.952)
    rim.renderOrder = 4
    // Softbox reflection sits on the glass surface instead of crossing the face.
    const reflectionGeo = new TorusGeometry(0.57, 0.012, 6, 40, 0.76)
    const reflectionMat = new MeshBasicMaterial({ color: 0xe4e9de, transparent: true, opacity: 0.62, depthWrite: false })
    const reflection = addMesh(reflectionGeo, reflectionMat, 0, 0, 0.55, tube)
    reflection.rotation.z = 1.6
    reflection.scale.set(0.96, 0.96, 1)
    reflection.renderOrder = 5
    const reflectionSmall = addMesh(new TorusGeometry(0.58, 0.006, 6, 20, 0.30), reflectionMat, 0, 0, 0.50, tube)
    reflectionSmall.rotation.z = -0.52
    reflectionSmall.renderOrder = 5
    const pool = new Mesh(new PlaneGeometry(1.3, 0.95), new MeshBasicMaterial({ map: poolTexture, transparent: true, blending: AdditiveBlending, opacity: 0, depthWrite: false }))
    pool.position.set(x, -0.774, 0.48)
    pool.rotation.x = -Math.PI / 2
    model.add(pool)
    const light = new PointLight(0xff782b, 0, 1.7, 2)
    light.position.set(x, -0.32, 0.61)
    model.add(light)
    tubes.push({ wires, ghosts, halo, pool, light, active: -1, flash: 0 })
  }

  const colonMaterial = new MeshBasicMaterial({ color: 0xffb878 })
  const colonCore: Mesh[] = []
  const colonGlowMaterial = new MeshBasicMaterial({ map: poolTexture, transparent: true, depthWrite: false, blending: AdditiveBlending, opacity: 0 })
  for (const y of [-0.19, 0.22]) {
    addMesh(new TorusGeometry(0.065, 0.009, 6, 20), darkMetal, 0, y, -0.13)
    addMesh(new CylinderGeometry(0.007, 0.007, 0.15, 6), polished, 0, y - 0.035, 0.31)
    const bulb = addMesh(new SphereGeometry(0.068, 20, 16), glass, 0, y, 0.44)
    bulb.scale.y = 1.4
    bulb.renderOrder = 3
    const core = addMesh(new SphereGeometry(0.022, 12, 8), colonMaterial, 0, y, 0.45)
    core.scale.y = 1.65
    core.visible = false
    colonCore.push(core)
    addMesh(new PlaneGeometry(0.24, 0.3), colonGlowMaterial, 0, y, 0.47)
  }

  const motionQuery = matchMedia('(prefers-reduced-motion: reduce)')
  let yaw = DEFAULT_YAW
  let pitch = DEFAULT_PITCH
  let desiredYaw = yaw
  let desiredPitch = pitch
  let distance = 9
  let rafId = 0
  let lastFrame = 0
  let inView = true
  let contextLost = false
  let disposed = false
  let pointer: { id: number; x: number; y: number; yaw: number; pitch: number } | null = null

  function render(): void {
    if (disposed || document.hidden || !inView || contextLost) return
    camera.position.set(Math.sin(yaw) * Math.cos(pitch) * distance, Math.sin(pitch) * distance - 0.14, Math.cos(yaw) * Math.cos(pitch) * distance)
    camera.lookAt(0, -0.14, 0.1)
    renderer.render(scene, camera)
  }
  function frame(now: number): void {
    rafId = 0
    if (disposed || document.hidden || !inView || contextLost) return
    if (now - lastFrame < 32) { requestRender(); return }
    const dt = Math.min((now - lastFrame) / 1000, 0.1)
    lastFrame = now
    const ease = motionQuery.matches ? 1 : 1 - Math.exp(-dt * 9)
    yaw += (desiredYaw - yaw) * ease
    pitch += (desiredPitch - pitch) * ease
    let animating = Math.abs(yaw - desiredYaw) + Math.abs(pitch - desiredPitch) > 0.0005
    if (!animating) { yaw = desiredYaw; pitch = desiredPitch }
    for (const tube of tubes) {
      tube.flash = motionQuery.matches ? 0 : tube.flash * Math.exp(-dt * 9)
      if (tube.flash < 0.01) tube.flash = 0
      tube.halo.material.opacity = tube.active < 0 ? 0 : 0.68 + tube.flash * 0.22
      tube.pool.material.opacity = tube.active < 0 ? 0 : 0.2 + tube.flash * 0.05
      tube.light.intensity = tube.active < 0 ? 0 : 0.7 + tube.flash * 0.1
      animating ||= tube.flash > 0.01
    }
    render()
    if (animating) requestRender()
  }
  function requestRender(): void {
    if (!rafId && !disposed && !document.hidden && inView && !contextLost) rafId = requestAnimationFrame(frame)
  }
  function fit(): void {
    if (disposed) return
    const width = canvas.clientWidth || 340
    const height = canvas.clientHeight || 280
    renderer.setSize(width, height, false)
    camera.aspect = width / height
    const tan = Math.tan(camera.fov * Math.PI / 360)
    // Leave breathing room above the panel and below the feet at any aspect ratio.
    distance = Math.max(1.48 / tan, 3.62 / (tan * camera.aspect)) + 0.45
    camera.updateProjectionMatrix()
    requestRender()
  }
  const resizeObserver = new ResizeObserver(fit)
  resizeObserver.observe(canvas)
  const intersectionObserver = new IntersectionObserver(([entry]) => {
    inView = entry.isIntersecting
    if (inView) requestRender()
    else { cancelAnimationFrame(rafId); rafId = 0 }
  })
  intersectionObserver.observe(canvas)
  fit()

  canvas.tabIndex = 0
  canvas.style.cursor = 'grab'
  canvas.addEventListener('pointerdown', (event) => {
    if (!event.isPrimary || event.button !== 0) return
    pointer = { id: event.pointerId, x: event.clientX, y: event.clientY, yaw: desiredYaw, pitch: desiredPitch }
    canvas.setPointerCapture(event.pointerId)
    canvas.style.cursor = 'grabbing'
  })
  canvas.addEventListener('pointermove', (event) => {
    if (!pointer || pointer.id !== event.pointerId) return
    desiredYaw = Math.max(-0.52, Math.min(0.52, pointer.yaw - (event.clientX - pointer.x) / canvas.clientWidth * 1.5))
    desiredPitch = Math.max(0.03, Math.min(0.38, pointer.pitch + (event.clientY - pointer.y) / canvas.clientHeight * 0.6))
    requestRender()
  })
  const release = (event: PointerEvent): void => {
    if (pointer?.id !== event.pointerId) return
    pointer = null
    if (canvas.hasPointerCapture(event.pointerId)) canvas.releasePointerCapture(event.pointerId)
    canvas.style.cursor = 'grab'
  }
  canvas.addEventListener('pointerup', release)
  canvas.addEventListener('pointercancel', release)
  canvas.addEventListener('lostpointercapture', release)
  function resetView(): void { desiredYaw = DEFAULT_YAW; desiredPitch = DEFAULT_PITCH; requestRender() }
  canvas.addEventListener('dblclick', resetView)
  canvas.addEventListener('keydown', (event) => {
    if (!['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Home'].includes(event.key)) return
    event.preventDefault()
    if (event.key === 'Home') { resetView(); return }
    if (event.key === 'ArrowLeft') desiredYaw = Math.min(0.52, desiredYaw + 0.08)
    if (event.key === 'ArrowRight') desiredYaw = Math.max(-0.52, desiredYaw - 0.08)
    if (event.key === 'ArrowUp') desiredPitch = Math.min(0.38, desiredPitch + 0.05)
    if (event.key === 'ArrowDown') desiredPitch = Math.max(0.03, desiredPitch - 0.05)
    requestRender()
  })
  document.addEventListener('visibilitychange', () => {
    cancelAnimationFrame(rafId)
    rafId = 0
    if (!document.hidden) requestRender()
  })
  motionQuery.addEventListener('change', requestRender)
  canvas.addEventListener('webglcontextlost', (event) => {
    event.preventDefault()
    contextLost = true
    cancelAnimationFrame(rafId)
    rafId = 0
  })
  canvas.addEventListener('webglcontextrestored', () => { contextLost = false; requestRender() })

  let previousColon = false
  function setTime(h: number, m: number, colonOn: boolean): void {
    const digits = [Math.floor(h / 10), h % 10, Math.floor(m / 10), m % 10]
    if (!digits.every((digit) => Number.isInteger(digit) && digit >= 0 && digit <= 9)) { setBlank(); return }
    let changed = colonOn !== previousColon
    tubes.forEach((tube, index) => {
      const digit = digits[index]
      if (tube.active === digit) return
      changed = true
      tube.active = digit
      tube.flash = motionQuery.matches ? 0 : 1
      tube.wires.forEach((wire, d) => { wire.visible = d === digit })
      tube.ghosts.forEach((wire, d) => { wire.visible = d !== digit })
      tube.halo.material.map = glowTextures[digit]
      tube.halo.material.opacity = 0.68
      tube.pool.material.opacity = 0.2
      tube.light.intensity = 0.7
    })
    previousColon = colonOn
    colonCore.forEach((core) => { core.visible = colonOn })
    colonGlowMaterial.opacity = colonOn ? 0.65 : 0
    if (changed) requestRender()
  }
  function setBlank(): void {
    if (tubes.every((tube) => tube.active < 0) && !previousColon) return
    tubes.forEach((tube) => {
      tube.active = -1
      tube.flash = 0
      tube.wires.forEach((wire) => { wire.visible = false })
      tube.ghosts.forEach((wire) => { wire.visible = true })
      tube.halo.material.opacity = 0
      tube.pool.material.opacity = 0
      tube.light.intensity = 0
    })
    previousColon = false
    colonCore.forEach((core) => { core.visible = false })
    colonGlowMaterial.opacity = 0
    requestRender()
  }
  // BFCache keeps the renderer; a real unload releases observers and GPU objects.
  window.addEventListener('pagehide', (event) => {
    if (event.persisted) return
    disposed = true
    cancelAnimationFrame(rafId)
    resizeObserver.disconnect()
    intersectionObserver.disconnect()
    renderer.dispose()
  })
  window.addEventListener('pageshow', requestRender)
  return { setTime, setBlank, resetView }
}
