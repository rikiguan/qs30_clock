// three.js 辉光尘埃背景：暖橙粒子缓慢上浮闪烁 + 透视地网，鼠标视差。
// 仅使用 tree-shaking 友好的具名导入，控制固件体积。
import {
  AdditiveBlending,
  BufferGeometry,
  Float32BufferAttribute,
  Fog,
  GridHelper,
  PerspectiveCamera,
  Points,
  Scene,
  ShaderMaterial,
  WebGLRenderer,
} from 'three'

const PARTICLE_COUNT = 220
const VERT = /* glsl */ `
attribute float aSize;
attribute vec3 aSeed;   // x: 相位, y: 速度, z: 闪烁频率
attribute float aHeat;  // 0 冷橙 - 1 亮琥珀
uniform float uTime;
uniform float uPixelRatio;
varying float vHeat;
varying float vTwinkle;
varying float vFade;
void main() {
  vec3 p = position;
  float t = uTime;
  p.x += sin(t * aSeed.y + aSeed.x) * 0.9;
  p.y = mod(p.y + 9.0 + t * (0.10 + aSeed.y * 0.06), 18.0) - 9.0;
  p.z += cos(t * aSeed.y * 0.8 + aSeed.x * 2.0) * 0.6;
  vec4 mv = modelViewMatrix * vec4(p, 1.0);
  float tw = 0.72 + 0.28 * sin(t * aSeed.z + aSeed.x * 5.0);
  gl_PointSize = aSize * tw * uPixelRatio * (45.0 / -mv.z);
  // 离相机越近的点越大，按面积稀释亮度，避免大光斑糊住页面
  vFade = clamp(16.0 * uPixelRatio / gl_PointSize, 0.18, 1.0);
  gl_Position = projectionMatrix * mv;
  vHeat = aHeat;
  vTwinkle = tw;
}
`

const FRAG = /* glsl */ `
varying float vHeat;
varying float vTwinkle;
varying float vFade;
void main() {
  vec2 uv = gl_PointCoord - 0.5;
  float d = length(uv) * 2.0;
  float glow = exp(-d * d * 4.5) * smoothstep(1.0, 0.55, d);
  // The cool teal points keep the amber dust from turning the whole page into
  // one hue, while the hotter points still echo the tube filaments.
  vec3 col = mix(vec3(0.27, 0.78, 0.73), vec3(1.0, 0.58, 0.20), vHeat);
  gl_FragColor = vec4(col * (0.55 + 0.35 * vTwinkle), glow * (0.18 + 0.42 * vHeat) * vFade);
}
`

export function startGlowScene(canvas: HTMLCanvasElement): void {
  let renderer: WebGLRenderer
  try {
    renderer = new WebGLRenderer({
      canvas,
      alpha: true,
      antialias: false,
      powerPreference: 'low-power',
    })
  } catch {
    // 无 WebGL 时静默降级：保持页面原样
    canvas.style.display = 'none'
    return
  }

  const reducedMotion = matchMedia('(prefers-reduced-motion: reduce)').matches
  const scene = new Scene()
  scene.fog = new Fog(0x0c0a07, 16, 40)

  const camera = new PerspectiveCamera(62, 1, 0.1, 80)
  camera.position.set(0, 1.5, 14)
  camera.lookAt(0, 0.5, 0)

  // 辉光尘埃
  const base = new Float32Array(PARTICLE_COUNT * 3)
  const seed = new Float32Array(PARTICLE_COUNT * 3)
  const size = new Float32Array(PARTICLE_COUNT)
  const heat = new Float32Array(PARTICLE_COUNT)
  for (let i = 0; i < PARTICLE_COUNT; ++i) {
    base[i * 3] = (Math.random() - 0.5) * 28
    base[i * 3 + 1] = (Math.random() - 0.5) * 18
    base[i * 3 + 2] = -12 + Math.random() * 18
    seed[i * 3] = Math.random() * Math.PI * 2
    seed[i * 3 + 1] = 0.2 + Math.random() * 0.8
    seed[i * 3 + 2] = 0.6 + Math.random() * 1.8
    size[i] = 1.5 + Math.random() * 5.5
    heat[i] = Math.random()
  }
  const geometry = new BufferGeometry()
  geometry.setAttribute('position', new Float32BufferAttribute(base, 3))
  geometry.setAttribute('aSeed', new Float32BufferAttribute(seed, 3))
  geometry.setAttribute('aSize', new Float32BufferAttribute(size, 1))
  geometry.setAttribute('aHeat', new Float32BufferAttribute(heat, 1))
  const material = new ShaderMaterial({
    vertexShader: VERT,
    fragmentShader: FRAG,
    transparent: true,
    depthWrite: false,
    blending: AdditiveBlending,
    uniforms: {
      uTime: { value: 0 },
      uPixelRatio: { value: 1 },
    },
  })
  const dust = new Points(geometry, material)
  dust.frustumCulled = false
  scene.add(dust)

  // 地平线透视网格，随距离雾化
  const grid = new GridHelper(70, 28, 0x397b77, 0x1d3c3d)
  grid.position.y = -7.5
  const gridMaterial = grid.material
  gridMaterial.transparent = true
  gridMaterial.opacity = 0.28
  scene.add(grid)

  const pixelRatio = Math.min(window.devicePixelRatio || 1, 2)
  material.uniforms.uPixelRatio.value = pixelRatio
  renderer.setPixelRatio(pixelRatio)

  function resize(): void {
    renderer.setSize(window.innerWidth, window.innerHeight, false)
    camera.aspect = window.innerWidth / Math.max(window.innerHeight, 1)
    camera.updateProjectionMatrix()
  }
  resize()
  window.addEventListener('resize', resize, { passive: true })

  // 鼠标视差（惯性跟随）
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
  function frame(now: number): void {
    rafId = requestAnimationFrame(frame)
    const t = (now - start) / 1000
    if (now - lastFrame < 31) return // 约 30fps，省电
    lastFrame = now
    material.uniforms.uTime.value = t
    dust.rotation.y = t * 0.02
    camera.position.x += (targetX * 1.6 - camera.position.x) * 0.04
    camera.position.y += (1.5 - targetY * 0.9 - camera.position.y) * 0.04
    camera.lookAt(0, 0.5, 0)
    renderer.render(scene, camera)
  }
  let rafId = 0

  if (reducedMotion) {
    // 减少动态偏好：只渲染一帧静态辉光
    material.uniforms.uTime.value = 3
    renderer.render(scene, camera)
    return
  }

  function onVisibility(): void {
    if (document.hidden) {
      cancelAnimationFrame(rafId)
      rafId = 0
    } else if (rafId === 0) {
      rafId = requestAnimationFrame(frame)
    }
  }
  document.addEventListener('visibilitychange', onVisibility)
  rafId = requestAnimationFrame(frame)
}
