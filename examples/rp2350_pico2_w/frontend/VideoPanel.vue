<script setup lang="ts">
import {computed, nextTick, onUnmounted, ref, watch} from 'vue';
import Icon from '@frontend/components/Icon.vue';
import {t} from '@frontend/state/appearance';
import {request, ui} from '@frontend/state/device';
import {commandCredentials} from '@frontend/state/access';
import {cborBody} from '@frontend/contracts/cbor';

const formats = [
  {name: 'I1', depth: 1, native: true},
  {name: 'Gray2', depth: 2, native: false},
  {name: 'RGB121', depth: 4, native: false},
  {name: 'RGB332', depth: 8, native: false},
  {name: 'L8', depth: 8, native: true},
  {name: 'RGB565', depth: 16, native: true},
  {name: 'XRGB8888', depth: 32, native: true}
];
const modes = [
  {name: 'PARTIAL', buffers: 1},
  {name: 'DIRECT', buffers: 2},
  {name: 'FULL', buffers: 2},
  {name: 'DIRECT ×1', buffers: 1}
] as const;
const modeOrder = [0, 3, 1, 2] as const;
const minW = 128, stepW = 32, minH = 64;
const plotW = 320, plotH = 180;
const sizes = [[160,120], [192,144], [256,192], [320,240], [480,320], [640,480], [704,576], [960,540], [1280,720], [960,960], [1920,480]] as const;
const clockScene = 7;
const scenes = [
  {id: 0, label: ['Авиа', 'Flight'], art: 'M3 5h22v22H3zM8 11h12m-12 5h8m-8 5h11M43 5a11 11 0 1 1 0 22 11 11 0 0 1 0-22zm0 5a6 6 0 1 1 0 12 6 6 0 0 1 0-12zm0 6 7-7'},
  {id: 1, label: ['Система', 'System'], art: 'M3 4h58v24H3zM8 16l8-5 7 4 8-8 8 6 8-3 9 4M8 22h48m-34-2v4m19-4v4'},
  {id: 3, label: ['GIF', 'GIF'], art: 'M4 4h56v24H4zM32 16c4-3 6 3 2 5-6 3-13-4-7-9 8-7 19 0 15 8-3 6-14 8-21 2'},
  {id: 4, label: ['RGB', 'RGB'], art: 'M17 5a11 11 0 1 1 0 22 11 11 0 0 1 0-22m0 0v11l10 5m-10-5-9 6'},
  {id: 5, label: ['3D', '3D'], art: 'M32 3l16 7v14l-16 6-16-6V10zM16 10l16 7 16-7m-16 7v13'},
  {id: 6, label: ['Горы', 'Mountains'], art: 'M3 27l16-22 8 12L37 4l24 23zM14 12l5 3 4-4m10-1 4 5 5-4'},
  {id: 8, label: ['Горы GNeon', 'Mountains GNeon'], art: 'M2 27l13-19 7 10 10-15 11 14 5-6 14 16zM10 15l5 3 4-4m9-3 4 5 5-4M4 27h56'},
  {id: clockScene, label: ['Часы', 'Clock'], art: 'M32 3a13 13 0 1 1 0 26 13 13 0 0 1 0-26zM32 7v2m0 14v2m-9-9h2m14 0h2M32 11v5l5 3'},
  {id: 2, label: ['Таблица', 'Test card'], art: 'M4 4h56v24H4zM4 16h56M18 4v24M46 4v24M32 7a9 9 0 1 1 0 18 9 9 0 0 1 0-18z'}
] as const;

interface Config { width: number; height: number; format: number; mode: number; scene: number; refresh_hz: number; allow_crop: boolean; cube_wire?: boolean }
type Timing = readonly [width: number, height: number, maxHz: number];
interface State extends Config {
  ready: boolean; pending: boolean; error: string;
  min_refresh_hz: number; scanout_width: number; scanout_height: number; scanout_millihz: number;
  timings: Timing[];
  scene_width_limit: number; scene_height_limit: number;
  ntp_epoch: number; ntp_utc_offset_min: number;
  neon_color: number; neon_flame: number;
  cube_frames: number; cube_fps_x10: number; frames: number; sample_us: number; video_bytes: number; arena_bytes: number; dma_bytes: number;
  sram_bytes: number; rtos_capacity: number; rtos_free: number; rtos_min: number;
  libc_capacity: number; libc_free: number;
}

interface NeonSettings { color: number; flame: number }

const actual = ref<State>();
const neon = ref<NeonSettings>({color: 0xff701c, flame: 0});
const neonColor = computed(() => '#' + neon.value.color.toString(16).padStart(6, '0'));
const neonSending = ref(false);
let neonTimer: ReturnType<typeof setTimeout> | undefined;
let queuedNeon: NeonSettings | undefined;
let confirmedNeon = neon.value;
let neonSample = -1;
let neonBoot = ui.boot;
let neonAck: {settings: NeonSettings; sample: number; until: number} | undefined;
const width = ref(640), height = ref(480), refresh = ref(60);
const busy = ref(false), sendingPickerSize = ref(false), error = ref('');
const zoom = ref<HTMLDialogElement>(), zoomBody = ref<HTMLElement>();
const zoomButton = ref<HTMLButtonElement>(), plot = ref<SVGSVGElement>();
const expanded = ref(false);
const plotSize = ref({width: plotW, height: plotH});
let plotObserver: ResizeObserver | undefined;
watch(plot, element => {
  plotObserver?.disconnect();
  if (!element) return;
  plotObserver = new ResizeObserver(([entry]) => {
    if (entry.contentRect.width && entry.contentRect.height) plotSize.value = entry.contentRect;
  });
  plotObserver.observe(element);
});
const drag = ref<{pointer: number; dx: number; dy: number}>();
let resizeQueued = false;
let initialized = false, stopped = false;
let sizeTimer: ReturnType<typeof setTimeout>;

const maxRefresh = computed(() => actual.value?.timings[0]?.[2]);
const timing = computed(() => {
  const c = actual.value;
  if (!c?.ready || !Number.isInteger(refresh.value) || refresh.value < c.min_refresh_hz) return;
  for (let i = c.timings.length - 1; i >= 0; i--) {
    const profile = c.timings[i];
    if (refresh.value <= profile[2]) return profile;
  }
});
const scanW = computed(() => timing.value?.[0] ?? (actual.value?.scanout_width || 640));
const scanH = computed(() => timing.value?.[1] ?? (actual.value?.scanout_height || 480));
const maxW = computed(() => actual.value?.allow_crop ? actual.value.scene_width_limit : scanW.value);
const maxH = computed(() => actual.value?.allow_crop ? actual.value.scene_height_limit : scanH.value);
const cropped = computed(() => !!actual.value?.allow_crop && !!actual.value.ready &&
  (actual.value.width > actual.value.scanout_width || actual.value.height > actual.value.scanout_height));
const visibleSizes = computed(() => sizes.filter(([w,h]) => w <= maxW.value && h <= maxH.value));
const valid = computed(() => !!timing.value && width.value >= minW && width.value <= maxW.value && width.value % stepW === 0
  && height.value >= minH && height.value <= maxH.value && Number.isInteger(height.value));
const configuring = computed(() => busy.value || actual.value?.pending);
const applying = computed(() => configuring.value || neonSending.value);
const activeClock = computed(() => actual.value?.ready && actual.value.scene === clockScene);
const kib = (bytes: number | undefined) => bytes === undefined ? '—' : (bytes / 1024).toFixed(1);
const selection = computed(() => {
  const c = actual.value;
  return c?.ready ? formats[c.format].name + ' / ' + modes[c.mode].name + ' / ' + c.width + '×' + c.height : '—';
});
const scanoutLabel = computed(() => {
  const c = actual.value;
  return c?.ready ? c.scanout_width + "×" + c.scanout_height + " · " +
    (c.scanout_millihz / 1000).toFixed(2) + " " + t("Гц", "Hz") : "—";
});
const ntp = computed(() => {
  const c = actual.value;
  if (!c || !c.ntp_epoch) return;
  const offset = c.ntp_utc_offset_min;
  const pad = (n: number) => String(n).padStart(2, '0');
  const zone = 'UTC' + (offset < 0 ? '−' : '+') + pad(Math.floor(Math.abs(offset) / 60)) + ':' + pad(Math.abs(offset) % 60);
  const time = new Date((c.ntp_epoch + offset * 60) * 1000).toISOString().slice(11,19);
  return {time, zone};
});
const memory = computed(() => {
  const s = actual.value;
  if (!s) return [];
  return [
    {id: 'scanout', label: t('Видеобуферы', 'Video buffers'), size: s.video_bytes},
    {id: 'reserve', label: t('Резерв видео', 'Video reserve'), size: s.arena_bytes - s.video_bytes},
    {id: 'dma', label: 'DMA', size: s.dma_bytes},
    {id: 'rtos', label: t('FreeRTOS занято', 'FreeRTOS used'), size: s.rtos_capacity - s.rtos_free},
    {id: 'rtos-free', label: t('FreeRTOS свободно', 'FreeRTOS free'), size: s.rtos_free},
    {id: 'heap', label: t('newlib занято', 'newlib used'), size: s.libc_capacity - s.libc_free},
    {id: 'heap-free', label: t('newlib свободно', 'newlib free'), size: s.libc_free},
    {id: 'static', label: t('Прочее (LVGL, lwIP, стеки, код в SRAM)', 'Other (LVGL, lwIP, stacks, code in SRAM)'),
      size: s.sram_bytes - s.arena_bytes - s.dma_bytes - s.rtos_capacity - s.libc_capacity}
  ];
});

function videoBytes(format: number, mode: number, w = width.value, h = height.value) {
  const f = formats[format];
  const frame = w * h * f.depth / 8;
  const palette = format === 0 ? 8 : 0;
  return mode === 0 ? frame + w * (f.native ? f.depth : 16) + palette : modes[mode].buffers * (frame + palette);
}

function heightLimit(format: number, mode: number, w: number, budget: number, maxHeight = maxH.value) {
  const overhead = videoBytes(format, mode, w, 0);
  const rowBytes = videoBytes(format, mode, w, 1) - overhead;
  return Math.min(maxHeight, Math.floor((budget - overhead) / rowBytes));
}

const xAt = (w: number) => w * plotW / maxW.value;
const yAt = (h: number) => h * plotH / maxH.value;
const grid = computed(() => {
  const {width: w, height: h} = plotSize.value;
  const dx = plotW / w, dy = plotH / h;
  // Use individual logical pixels where the viewport can resolve them.
  return {
    x: xAt(Math.max(1, Math.ceil(2.5 * maxW.value / w))),
    y: yAt(Math.max(1, Math.ceil(2.5 * maxH.value / h))),
    rx: dx * .48, ry: dy * .48,
    handleX: expanded.value ? dx * 8 : 7, handleY: expanded.value ? dy * 8 : 7
  };
});

const allowed = computed(() => {
  const c = actual.value;
  if (!c?.ready || !timing.value) return;
  let edge = '', lastWidth = 0;
  for (let w = minW; w <= maxW.value; w += stepW) {
    const h = heightLimit(c.format, c.mode, w, c.arena_bytes);
    if (h < minH) break;
    const right = xAt(Math.min(w + stepW / 2, maxW.value));
    edge += (edge ? 'V' : 'M' + xAt(minW) + ' ') + yAt(h) + 'H' + right;
    lastWidth = w;
  }
  if (lastWidth) return {edge, area: edge + 'V' + yAt(minH) + 'H' + xAt(minW) + 'Z', lastWidth};
});

const pickerSize = computed(() => {
  const c = actual.value;
  if (!c?.ready) return;
  const fits = valid.value && videoBytes(c.format, c.mode) <= c.arena_bytes;
  const w = fits ? width.value : c.width;
  const h = fits ? height.value : c.height;
  return {w, h, x: xAt(Math.min(w, maxW.value)), y: yAt(Math.min(h, maxH.value)), bytes: videoBytes(c.format, c.mode, w, h)};
});

function setPickerSize(w: number, h: number) {
  const c = actual.value;
  if (!c?.ready || !allowed.value) return;
  w = Math.max(minW, Math.min(allowed.value.lastWidth, Math.round(w / stepW) * stepW));
  width.value = w;
  height.value = Math.max(minH, Math.min(heightLimit(c.format, c.mode, w, c.arena_bytes), Math.round(h)));
}

const pickerLocked = computed(() => !allowed.value || (!!applying.value && !sendingPickerSize.value && !drag.value));

function flushPickerSize() {
  if (!resizeQueued || applying.value || stopped) return;
  resizeQueued = false;
  applySize(true);
}

watch(applying, active => { if (!active) flushPickerSize(); });

function pointerPosition(e: PointerEvent) {
  const matrix = (e.currentTarget as SVGSVGElement).getScreenCTM();
  return matrix && new DOMPoint(e.clientX, e.clientY).matrixTransform(matrix.inverse());
}

function movePicker(e: PointerEvent) {
  const d = drag.value;
  if (d?.pointer !== e.pointerId) return;
  const point = pointerPosition(e);
  if (!point) return;
  const previousW = width.value, previousH = height.value;
  setPickerSize((point.x - d.dx) * maxW.value / plotW, (point.y - d.dy) * maxH.value / plotH);
  if (previousW === width.value && previousH === height.value) return;
  resizeQueued = true;
  flushPickerSize();
}

function startPicker(e: PointerEvent) {
  if (e.button !== 0 || pickerLocked.value || drag.value) return;
  const point = pointerPosition(e);
  if (!point) return;
  const handle = (e.target as Element).classList.contains("rp-plot-handle") ? pickerSize.value : undefined;
  clearTimeout(sizeTimer);
  drag.value = {pointer: e.pointerId, dx: handle ? point.x - handle.x : 0, dy: handle ? point.y - handle.y : 0};
  (e.currentTarget as SVGSVGElement).setPointerCapture(e.pointerId);
  movePicker(e);
}

function finishPicker(e: PointerEvent) {
  if (drag.value?.pointer !== e.pointerId) return;
  if (e.type === "pointerup") movePicker(e);
  drag.value = undefined;
}

async function expandPicker() {
  if (!zoom.value) return;
  zoom.value.showModal();
  expanded.value = true;
  await nextTick();
  plot.value?.focus();
}

function closePicker() {
  drag.value = undefined;
  expanded.value = false;
  zoomButton.value?.focus();
}

function nudgePicker(e: KeyboardEvent) {
  const size = pickerSize.value;
  if (!size || applying.value) return;
  switch (e.key) {
    case 'ArrowLeft': setPickerSize(size.w - stepW, size.h); break;
    case 'ArrowRight': setPickerSize(size.w + stepW, size.h); break;
    case 'ArrowUp': setPickerSize(size.w, size.h - 1); break;
    case 'ArrowDown': setPickerSize(size.w, size.h + 1); break;
    default: return;
  }
  e.preventDefault();
  scheduleSize();
}

function selected(format: number, mode: number) {
  const c = actual.value;
  return !!c?.ready && c.format === format && c.mode === mode;
}

type Size = {w: number; h: number};

function fittedSize(format: number, mode: number, w: number, h: number, budget: number,
    maxWidth = maxW.value, maxHeight = maxH.value): Size | undefined {
  if (mode !== 0 && !formats[format].native) return;
  const ratio = h / w;
  let closest: Size | undefined;
  let smallestError = Infinity;
  // Start at the largest width. Prefer a proportional height rounded to a pixel.
  for (let x = Math.floor(Math.min(w, maxWidth) / stepW) * stepW; x >= minW; x -= stepW) {
    const limit = Math.min(h, heightLimit(format, mode, x, budget, maxHeight));
    if (limit < minH) continue;
    const proportional = Math.round(x * ratio);
    const y = Math.max(minH, Math.min(proportional, limit));
    if (y === proportional) return {w: x, h: y};
    const error = Math.abs(y / x - ratio);
    if (error < smallestError) {
      closest = {w: x, h: y};
      smallestError = error;
    }
  }
  return closest;
}

const modeSizes = computed(() => {
  const c = actual.value;
  if (!c?.ready || !timing.value) return [];
  const w = valid.value ? width.value : c.width;
  const h = valid.value ? height.value : c.height;
  return formats.map((_, format) => modes.map((_, mode) => {
    const size = fittedSize(format, mode, w, h, c.arena_bytes);
    return size && {...size, bytes: videoBytes(format, mode, size.w, size.h)};
  }));
});

function resizes(size: Size | undefined) {
  return !!size && (size.w !== width.value || size.h !== height.value);
}

function cellStatus(format: number, mode: number, size: Size | undefined) {
  if (mode !== 0 && !formats[format].native) return t("Только PARTIAL", "PARTIAL only");
  if (!size) return actual.value?.ready && timing.value ? t("Мало RAM", "Not enough RAM") : "—";
  if (resizes(size)) return size.w + "×" + size.h;
  return selected(format, mode) && actual.value?.width === size.w && actual.value.height === size.h
    ? t("Включён", "Active") : t("Включить", "Enable");
}

function supported(format: number, mode: number) {
  return !!actual.value?.ready && valid.value && !applying.value &&
    (mode === 0 || formats[format].native) && videoBytes(format, mode) <= actual.value.arena_bytes;
}

function neonSettings(color: unknown, flame: unknown): NeonSettings | undefined {
  if (typeof color !== 'number' || !Number.isInteger(color) || color < 0 || color > 0xffffff ||
      typeof flame !== 'number' || !Number.isInteger(flame) || flame < 0 || flame > 100) return;
  return {color, flame};
}

function sameNeon(a: NeonSettings, b: NeonSettings) {
  return a.color === b.color && a.flame === b.flame;
}

function acceptNeon(state: State) {
  const settings = neonSettings(state.neon_color, state.neon_flame);
  if (!settings) return;
  if (neonBoot !== ui.boot) {
    neonBoot = ui.boot;
    neonSample = -1;
    neonAck = undefined;
  }
  if (state.sample_us < neonSample) return;
  neonSample = state.sample_us;
  if (queuedNeon || neonSending.value) return;
  // A snapshot collected during the POST may arrive after its reply.
  if (neonAck && (state.sample_us <= neonAck.sample ||
      (!sameNeon(settings, neonAck.settings) && Date.now() < neonAck.until))) return;
  neonAck = undefined;
  confirmedNeon = settings;
  neon.value = settings;
}

function acceptStatus(value: unknown) {
  const state = value as State | undefined;
  if (!state || typeof state.frames !== 'number' || typeof state.sample_us !== 'number' ||
      typeof state.sram_bytes !== 'number' || typeof state.allow_crop !== 'boolean' || !Array.isArray(state.timings)) return;
  actual.value = state;
  acceptNeon(state);
  if (!initialized && state.ready) {
    width.value = state.width;
    height.value = state.height;
    refresh.value = state.refresh_hz;
    initialized = true;
  }
  return state;
}

watch(() => (ui.summary as {video?: State} | null)?.video, acceptStatus, {immediate: true});

async function readStatus() {
  const result = await request('/api/rp/video');
  if (!result.ok) throw Error('HTTP ' + result.status);
  const state = acceptStatus(result.data);
  if (!state) throw Error(t('Некорректный статус HDMI', 'Invalid HDMI status'));
  return state;
}

async function applyNeon() {
  if (stopped || !queuedNeon || neonSending.value || configuring.value) return;
  const settings = queuedNeon;
  queuedNeon = undefined;
  if (!activeClock.value) {
    neon.value = confirmedNeon;
    return;
  }
  const sample = neonSample;
  const boot = neonBoot;
  neonSending.value = true;
  error.value = '';
  try {
    const body = cborBody({color: settings.color, flame: settings.flame});
    const authorization = 'Basic ' + btoa(commandCredentials.user + ':' + commandCredentials.password);
    const result = await request('/api/rp/video/neon', {method: 'POST', ...body, headers: {...body.headers, Authorization: authorization}});
    if (stopped) return;
    if (result.status !== 200) throw Error(result.status + ' · ' + result.text);
    const reply = result.data as Partial<NeonSettings> | undefined;
    const applied = neonSettings(reply?.color, reply?.flame);
    if (!applied) throw Error(t('Некорректный ответ настроек часов', 'Invalid clock settings response'));
    if (boot !== neonBoot) return;
    confirmedNeon = applied;
    neonAck = {settings: applied, sample, until: Date.now() + 2500};
    if (!queuedNeon) neon.value = applied;
  } catch (e) {
    if (!stopped) {
      if (!queuedNeon) neon.value = confirmedNeon;
      error.value = String(e);
    }
  } finally {
    neonSending.value = false;
    if (!neonTimer && queuedNeon) void applyNeon();
  }
}

function queueNeon(event: Event, color: boolean) {
  const value = (event.currentTarget as HTMLInputElement).value;
  const settings = color ? {...neon.value, color: Number.parseInt(value.slice(1), 16)} : {...neon.value, flame: Number(value)};
  if (sameNeon(settings, neon.value)) return;
  neon.value = settings;
  queuedNeon = settings;
  if (neonTimer) return;
  neonTimer = setTimeout(() => {
    neonTimer = undefined;
    void applyNeon();
  }, 140);
}

watch(configuring, active => { if (!active && !neonTimer) void applyNeon(); });

async function apply(config: Config, fromPicker = false) {
  if (!actual.value?.ready || applying.value) return;
  const previousSample = actual.value.sample_us;
  error.value = '';
  sendingPickerSize.value = fromPicker;
  busy.value = true;
  try {
    const body = cborBody(config);
    const authorization = 'Basic ' + btoa(commandCredentials.user + ':' + commandCredentials.password);
    const result = await request('/api/rp/video', {method: 'POST', ...body, headers: {...body.headers, Authorization: authorization}});
    if (!result.ok) throw Error(result.status + ' · ' + result.text);
    const interval = ui.wsWanted ? 50 : 220;
    const attempts = Math.ceil(2500 / interval);
    for (let i = 0; i < attempts && !stopped; i++) {
      if (i > 0) await new Promise(resolve => setTimeout(resolve, interval));
      if (stopped) return;
      let s: State | undefined;
      try { s = ui.wsWanted ? actual.value : await readStatus(); }
      catch (e) { if (i + 1 < attempts) continue; throw e; }
      if (!s || s.pending || s.sample_us <= previousSample) continue;
      if (s.error) throw Error(s.error);
      if (s.ready && s.format === config.format && s.mode === config.mode && s.scene === config.scene &&
        s.width === config.width && s.height === config.height && s.refresh_hz === config.refresh_hz && s.allow_crop === config.allow_crop &&
        (config.cube_wire === undefined || s.cube_wire === config.cube_wire)) return true;
    }
    if (!stopped) throw Error(t('Нет подтверждения HDMI', 'HDMI change unconfirmed'));
  } catch (e) {
    resizeQueued = false;
    error.value = String(e);
  } finally {
    sendingPickerSize.value = false;
    busy.value = false;
  }
}

function applySize(fromPicker = false) {
  clearTimeout(sizeTimer);
  const c = actual.value;
  if (!c?.ready || !timing.value) return;
  if (c.refresh_hz !== refresh.value) setPickerSize(c.width, c.height);
  if (supported(c.format, c.mode) && (c.width !== width.value || c.height !== height.value || c.refresh_hz !== refresh.value))
    void apply({format: c.format, mode: c.mode, width: width.value, height: height.value, scene: c.scene, refresh_hz: refresh.value, allow_crop: c.allow_crop}, fromPicker);
}

function scheduleSize() {
  clearTimeout(sizeTimer);
  sizeTimer = setTimeout(applySize, 220);
}

function selectSize(w: number, h: number) {
  const c = actual.value;
  if (!c?.ready) return;
  const size = fittedSize(c.format, c.mode, w, h, c.arena_bytes);
  if (!size) return;
  width.value = size.w;
  height.value = size.h;
  applySize();
}

async function applyMode(format: number, mode: number, size: Size | undefined) {
  clearTimeout(sizeTimer);
  const c = actual.value;
  if (!c?.ready || applying.value || !size) return;
  if (await apply({format, mode, width: size.w, height: size.h, scene: c.scene, refresh_hz: refresh.value, allow_crop: c.allow_crop})) {
    width.value = size.w;
    height.value = size.h;
  }
}

function applyScene(scene: number) {
  clearTimeout(sizeTimer);
  const c = actual.value;
  if (c?.ready && c.scene !== scene)
    void apply({format: c.format, mode: c.mode, width: c.width, height: c.height, scene, refresh_hz: c.refresh_hz, allow_crop: c.allow_crop});
}

function applyCubeStyle(wire: boolean) {
  const c = actual.value;
  if (c?.ready && c.scene === 5 && c.cube_wire !== wire)
    void apply({format: c.format, mode: c.mode, width: c.width, height: c.height, scene: c.scene, refresh_hz: c.refresh_hz, cube_wire: wire, allow_crop: c.allow_crop});
}

async function toggleCrop(event: Event) {
  const input = event.currentTarget as HTMLInputElement;
  const c = actual.value;
  if (!c?.ready || applying.value) return;
  clearTimeout(sizeTimer);
  resizeQueued = false;
  const enabled = input.checked;
  const size = enabled || (c.width <= c.scanout_width && c.height <= c.scanout_height)
    ? {w: c.width, h: c.height}
    : fittedSize(c.format, c.mode, c.width, c.height, c.arena_bytes, c.scanout_width, c.scanout_height);
  if (size && await apply({format: c.format, mode: c.mode, scene: c.scene, width: size.w, height: size.h,
    refresh_hz: c.refresh_hz, allow_crop: enabled})) {
    width.value = size.w;
    height.value = size.h;
    refresh.value = c.refresh_hz;
  } else input.checked = c.allow_crop;
}

const sizeProblem = computed(() => {
  const c = actual.value;
  if (c?.ready && !timing.value) return t('Частота вне диапазона', 'Refresh out of range');
  if (width.value > maxW.value || height.value > maxH.value)
    return t('Размер вне диапазона', 'Size out of range');
  if (!valid.value) return t('Шаг W 32 / H 1', 'Step W 32 / H 1');
  if (c?.ready && videoBytes(c.format, c.mode) > c.arena_bytes)
    return t('Мало RAM для размера', 'Size exceeds RAM');
  return '';
});

const message = computed(() => error.value || actual.value?.error);
onUnmounted(() => { stopped = true; clearTimeout(sizeTimer); clearTimeout(neonTimer); plotObserver?.disconnect(); });
</script>

<template>
<section class="panel rp-video">
  <div class="panel-head"><h2>HDMI · {{t('Режим вывода','Video mode')}}</h2></div>
  <dialog ref="zoom" class="help-dialog rp-size-dialog" aria-labelledby="rp-zoom-title" @close="closePicker"
    @click.self="zoom?.close()">
    <header>
      <strong id="rp-zoom-title">{{t("Размер сцены","Scene size")}}</strong>
      <span class="rp-scanout">HDMI · {{scanoutLabel}}<span v-if="cropped"> · {{t('Окно сцены','Scene crop')}}</span></span>
      <button type="button" class="icon-button" :aria-label="t('Закрыть','Close')" @click="zoom?.close()">
        <Icon name="x"/>
      </button>
    </header>
    <div ref="zoomBody" class="rp-zoom-body"></div>
  </dialog>
  <div class="rp-scenes" role="group" :aria-label="t('Сцена HDMI','HDMI scene')">
    <button v-for="scene in scenes" :key="scene.id" type="button" :disabled="!actual?.ready || applying"
      :aria-pressed="actual?.ready && actual.scene === scene.id" @click="applyScene(scene.id)">
      <span>{{t(...scene.label)}}</span>
      <svg viewBox="0 0 64 32" fill="none" stroke="currentColor" stroke-width="1.6" aria-hidden="true">
        <path :d="scene.art"/>
        <g v-if="scene.id === 4" stroke-width="3">
          <path stroke="#d25a56" d="M34 8h23"/><path stroke="#2fa377" d="M34 16h23"/><path stroke="#4f8ed0" d="M34 24h23"/>
        </g>
      </svg>
    </button>
  </div>
  <div v-if="actual?.scene === 5" class="rp-scenes" role="group" :aria-label="t('Стиль 3D', '3D style')">
    <button type="button" :aria-pressed="actual.cube_wire" :disabled="applying" @click="applyCubeStyle(true)">{{t('Каркас', 'Wireframe')}}</button>
    <button type="button" :aria-pressed="!actual.cube_wire" :disabled="applying" @click="applyCubeStyle(false)">{{t('Заливка', 'Solid')}}</button>
  </div>
  <div v-if="activeClock" class="rp-controls rp-neon" role="group" :aria-label="t('Настройки часов', 'Clock settings')">
    <label>{{t('Цвет свечения', 'Glow color')}}
      <input type="color" :value="neonColor" :disabled="configuring" @input="queueNeon($event, true)"
        data-testid="video-neon-color">
    </label>
    <label>{{t('Пламя', 'Flame')}}
      <input type="range" min="0" max="100" step="1" :value="neon.flame" :disabled="configuring"
        :aria-valuetext="neon.flame + '%'" @input="queueNeon($event, false)" data-testid="video-neon-flame">
      <span class="rp-neon-percent" aria-hidden="true">{{neon.flame}}%</span>
    </label>
  </div>
  <div class="rp-setup">
    <div class="rp-controls">
      <output class="rp-active" role="status" data-testid="video-active" :title="message">
        {{t('Сейчас','Active')}} · {{selection}}
      </output>
      <span class="rp-status" :class="{'rp-error': message || sizeProblem}" role="status" :title="message || sizeProblem">
        {{message ? t('Ошибка HDMI ⓘ','HDMI error ⓘ') : applying ? t('Применение…','Applying…') : sizeProblem}}
      </span>
    </div>
    <div class="rp-controls">
      <label>W <input v-model.number="width" type="number" :min="minW" :max="maxW" :step="stepW" aria-label="Width" :aria-invalid="!valid" :disabled="applying" @input="scheduleSize" @keydown.enter="applySize()"></label>
      <label>H <input v-model.number="height" type="number" :min="minH" :max="maxH" step="1" aria-label="Height" :aria-invalid="!valid" :disabled="applying" @input="scheduleSize" @keydown.enter="applySize()"></label>
      <label>{{t("Развёртка, Гц", "Scanout, Hz")}}
        <input v-model.number="refresh" type="number" :min="actual?.min_refresh_hz" :max="maxRefresh" step="1"
          :aria-label="t('Частота развёртки', 'Scanout refresh')" :aria-invalid="!timing" :disabled="!actual?.ready || applying"
          @change="applySize()" @keydown.enter="applySize()">
      </label>
      <div class="effect-buttons rp-sizes" role="group" :aria-label="t('Размеры сцены','Scene sizes')">
        <button v-for="[w,h] in visibleSizes" :key="w + 'x' + h" type="button" :disabled="!actual?.ready || applying" :aria-pressed="width === w && height === h"
          :class="{active:width === w && height === h}" @click="selectSize(w,h)">{{w}}×{{h}}</button>
      </div>
    </div>
    <div class="rp-size-pane">
      <div class="rp-size-head">
        <output class="rp-scanout" data-testid="video-scanout">HDMI · {{scanoutLabel}}<span v-if="cropped"> · {{t('Окно сцены','Scene crop')}}</span></output>
        <button ref="zoomButton" type="button" class="icon-button" :aria-label="t('Увеличить схему','Enlarge size picker')"
          :data-tooltip="t('Увеличить схему','Enlarge size picker')" @click="expandPicker">
          <Icon name="maximize"/>
        </button>
      </div>
      <Teleport :to="zoomBody" :disabled="!expanded">
        <div class="rp-size-content">
          <svg ref="plot" class="rp-size-plot" :viewBox="'0 0 ' + plotW + ' ' + plotH" preserveAspectRatio="none" tabindex="0" role="group"
            data-testid="video-size-picker" :aria-label="t('Размер сцены. Настройка стрелками.', 'Scene size. Adjust with arrow keys.')"
            :aria-disabled="pickerLocked" @pointerdown="startPicker" @pointermove="movePicker"
            @pointerup="finishPicker" @pointercancel="finishPicker" @lostpointercapture="finishPicker" @keydown="nudgePicker">
            <title>{{t('Потяните точку. Линия учитывает развёртку и видеопамять.', 'Drag the point. The boundary includes scanout and video memory limits.')}}</title>
            <defs v-if="expanded">
              <pattern id="rp-pixel-grid" patternUnits="userSpaceOnUse" :width="grid.x" :height="grid.y">
                <ellipse :cx="grid.x / 2" :cy="grid.y / 2" :rx="grid.rx" :ry="grid.ry" class="rp-grid-dot"/>
              </pattern>
              <pattern id="rp-major-grid" patternUnits="userSpaceOnUse" :width="xAt(stepW)" :height="yAt(16)">
                <path :d="'M' + xAt(stepW) + ' 0H0V' + yAt(16)" class="rp-grid-line"/>
              </pattern>
            </defs>
            <rect :width="plotW" :height="plotH" class="rp-plot-surface"/>
            <template v-if="allowed">
              <path :d="allowed.area" class="rp-plot-allowed"/>
              <path :d="allowed.edge" class="rp-plot-edge"/>
            </template>
            <rect v-if="expanded" :width="plotW" :height="plotH" fill="url(#rp-pixel-grid)"/>
            <rect v-if="expanded" :width="plotW" :height="plotH" fill="url(#rp-major-grid)"/>
            <rect v-if="actual?.allow_crop && timing" :width="xAt(scanW)" :height="yAt(scanH)" class="rp-plot-scanout">
              <title>{{t('Граница HDMI-развёртки', 'HDMI scanout boundary')}}</title>
            </rect>
            <template v-if="pickerSize">
              <path :d="'M0 ' + pickerSize.y + 'H' + pickerSize.x + 'V0'" class="rp-plot-guides"/>
              <ellipse :cx="pickerSize.x" :cy="pickerSize.y" :rx="grid.handleX" :ry="grid.handleY" class="rp-plot-handle"/>
            </template>
          </svg>
          <div class="rp-size-readout">
            <output class="rp-dimensions" data-testid="video-size-readout">
              <span>{{pickerSize?.w ?? '—'}}</span><span>×</span><span>{{pickerSize?.h ?? '—'}}</span>
            </output>
            <span>{{kib(pickerSize?.bytes)}} KiB</span>
          </div>
          <div class="rp-size-options">
            <label class="rp-size-experiment"
              :title="t('Сцена может быть больше развёртки. На HDMI выводится центральный участок.', 'The scene can exceed scanout. HDMI shows its center.')">
              <input type="checkbox" :checked="actual?.allow_crop" :disabled="!actual?.ready || applying" @change="toggleCrop">
              {{t('Сцена больше HDMI', 'Scene larger than HDMI')}}
            </label>
            <span class="rp-budget">{{t('Бюджет видео','Video budget')}} · {{kib(actual?.arena_bytes)}} KiB</span>
          </div>
        </div>
      </Teleport>
    </div>
  </div>
  <div class="table-wrap">
    <table class="rp-matrix" data-testid="video-matrix">
      <thead><tr><th scope="col">{{t('Формат','Format')}}</th><th scope="col" class="numeric">bpp</th>
        <th scope="col" :title="t('LVGL рисует в буфер HDMI','LVGL renders into the HDMI buffer')">⚡</th>
        <th v-for="j in modeOrder" :key="j" scope="col"
          :title="j === 0 ? t('Кадр и рабочая полоса', 'Frame and draw strip') :
            j === 3 ? t('Один общий буфер LVGL и HDMI', 'One buffer shared by LVGL and HDMI') :
            t('Два полных буфера', 'Two full buffers')">{{modes[j].name}} · KiB</th></tr></thead>
      <tbody>
        <tr v-for="(f,i) in formats" :key="f.name">
          <th scope="row">{{f.name}}</th><td class="numeric">{{f.depth}}</td><td>{{f.native?'⚡':'—'}}</td>
          <td v-for="j in modeOrder" :key="j">
            <button type="button" :disabled="applying || !modeSizes[i]?.[j]" :aria-label="f.name+' '+modes[j].name"
              :aria-pressed="selected(i,j)" :class="{active:selected(i,j)}"
              :title="cellStatus(i,j,modeSizes[i]?.[j])" @click="applyMode(i,j,modeSizes[i]?.[j])">
              <span>{{kib(modeSizes[i]?.[j]?.bytes)}}</span>
              <span class="rp-action">
                <Icon v-if="resizes(modeSizes[i]?.[j])" name="arrow-right"/>{{cellStatus(i,j,modeSizes[i]?.[j])}}
              </span>
            </button>
          </td>
        </tr>
      </tbody>
    </table>
  </div>
  <dl class="details rp-status-info">
    <div><dt>NTP</dt><dd data-testid="video-ntp">
      <template v-if="ntp">{{ntp.time}} · {{ntp.zone}}</template>
      <template v-else>{{actual ? t('Ожидание синхронизации','Waiting for sync') : '—'}}</template>
    </dd></div>
    <div><dt>{{t('Кадры HDMI','HDMI frames')}}</dt><dd>{{actual?.frames??'—'}}</dd></div>
    <div><dt>{{t('Видеобуферы','Video buffers')}}</dt><dd>{{kib(actual?.video_bytes)}} / {{kib(actual?.arena_bytes)}} KiB</dd></div>
    <div><dt>{{t('Свободно FreeRTOS','FreeRTOS free')}}</dt><dd>{{kib(actual?.rtos_free)}} KiB · min {{kib(actual?.rtos_min)}} KiB</dd></div>
    <div><dt>{{t('Свободно newlib','newlib free')}}</dt><dd>{{kib(actual?.libc_free)}} / {{kib(actual?.libc_capacity)}} KiB</dd></div>
  </dl>
  <div v-if="actual" class="rp-memory" data-testid="sram-map">
    <div class="rp-memory-total"><strong>{{t('Карта SRAM','SRAM map')}}</strong><span>{{kib(actual.sram_bytes)}} KiB</span></div>
    <div class="rp-memory-bar" aria-hidden="true">
      <span v-for="part in memory" :key="part.id" :data-kind="part.id"
        :style="{width: 100 * part.size / actual.sram_bytes + '%'}"
        :title="part.label + ' · ' + kib(part.size) + ' KiB'"></span>
    </div>
    <ul class="rp-memory-legend">
      <li v-for="part in memory" :key="part.id"><span :data-kind="part.id"></span>{{part.label}} <strong>{{kib(part.size)}}</strong></li>
    </ul>
  </div>
</section>
</template>

<style scoped>
.rp-scenes{display:grid;grid-template-columns:repeat(auto-fit,minmax(5rem,1fr));gap:.35rem;padding:.35rem .65rem}
.rp-scenes button{flex-direction:column;gap:.15rem;border-color:var(--lu-border)!important;background:var(--lu-surface)}
.rp-scenes button:hover,.rp-scenes button[aria-pressed="true"]{background:var(--lu-primary-light);border-color:var(--lu-primary)!important}
.rp-scenes svg{width:4.5rem;max-width:100%;color:var(--lu-code-fg)}
.rp-controls{display:flex;align-items:center;flex-wrap:wrap;gap:.65rem;padding:.35rem .65rem;min-height:2.1rem}
.rp-controls label{display:flex;align-items:center;gap:.25rem}
.rp-controls input{width:5.25rem}
.rp-neon label{flex-direction:row}
.rp-neon input{margin:0;accent-color:var(--lu-primary)}
.rp-neon input[type="color"]{width:2.15rem;height:1.25rem;min-height:0;padding:.08rem;cursor:pointer}
.rp-neon input[type="range"]{width:7rem}
.rp-neon-percent{min-width:4ch;text-align:right;font-variant-numeric:tabular-nums}
.rp-sizes{flex-wrap:wrap;font-variant-numeric:tabular-nums}
.rp-setup{display:grid;grid-template-columns:minmax(0,1fr) minmax(13rem,17rem);grid-template-rows:auto 1fr;padding-inline-end:.65rem}
.rp-setup > .rp-controls{grid-column:1;align-self:start}
.rp-size-pane{grid-column:2;grid-row:1 / 3;display:grid;align-content:start;gap:.22rem;padding:.35rem 0}
.rp-size-head{display:flex;align-items:center;justify-content:flex-end;gap:.3rem}
.rp-size-content{display:grid;gap:.22rem;min-width:0}
.rp-size-dialog[open]{width:calc(100vw - 1.5rem);height:calc(100dvh - 1.5rem);max-width:none;max-height:none;box-sizing:border-box}
.rp-size-dialog header .rp-scanout{margin-inline-start:auto}
.rp-zoom-body{flex:1;min-height:0;padding:.55rem .7rem}
.rp-zoom-body .rp-size-content{height:100%;grid-template-rows:minmax(0,1fr) auto auto}
.rp-zoom-body .rp-size-plot{width:100%;height:100%;min-height:0;aspect-ratio:auto;box-sizing:border-box}
.rp-size-options{display:flex;justify-content:space-between;flex-wrap:wrap;gap:.2rem .65rem;align-items:center}
.rp-size-experiment{display:flex;flex-direction:row;align-items:center;gap:.28rem;white-space:nowrap}
.rp-size-experiment input{margin:0}
.rp-size-plot{display:block;width:100%;aspect-ratio:16 / 9;overflow:visible;touch-action:none;cursor:crosshair;border:1px solid var(--lu-border,#8886);border-radius:.25rem}
.rp-size-plot:focus-visible{outline:2px solid var(--lu-primary,currentColor);outline-offset:2px}
.rp-size-plot[aria-disabled="true"]{cursor:default}
.rp-plot-surface{fill:var(--lu-border,#8886);opacity:.28}
.rp-plot-allowed{fill:var(--lu-accent-soft,#d58d352d)}
.rp-grid-dot{fill:currentColor;opacity:.19}
.rp-grid-line,.rp-plot-scanout{fill:none;stroke:currentColor;stroke-width:1;vector-effect:non-scaling-stroke}
.rp-grid-line{opacity:.16}
.rp-plot-scanout{stroke-dasharray:4 3;opacity:.6}
.rp-plot-edge{fill:none;stroke:var(--lu-primary,currentColor);stroke-width:1.5;stroke-dasharray:4 3;vector-effect:non-scaling-stroke}
.rp-plot-guides{fill:none;stroke:currentColor;stroke-width:1;opacity:.75;vector-effect:non-scaling-stroke}
.rp-plot-handle{fill:var(--lu-primary,currentColor);stroke:currentColor;stroke-width:1.5;cursor:grab;vector-effect:non-scaling-stroke}
.rp-size-plot:active .rp-plot-handle{cursor:grabbing}
.rp-size-readout{display:flex;justify-content:space-between;align-items:baseline;font-variant-numeric:tabular-nums}
.rp-dimensions{display:grid;grid-template-columns:4ch auto 3ch;gap:.35ch;text-align:right;font-weight:600}
.rp-scanout,.rp-budget{text-align:right;white-space:nowrap;font-variant-numeric:tabular-nums}
@media(max-width:640px){
  .rp-setup{grid-template-columns:minmax(0,1fr);grid-template-rows:auto;padding-inline-end:0}
  .rp-size-pane{grid-column:1;grid-row:auto;width:min(17rem,calc(100% - 1.3rem));justify-self:end;margin-inline-end:.65rem}
}
.rp-active,.rp-status{font-variant-numeric:tabular-nums;white-space:nowrap}
.rp-status{margin-inline-start:auto;min-width:8rem;text-align:right}
.rp-error{color:var(--lu-error,#bf5144)}
.rp-matrix{border-collapse:collapse;min-width:48rem;width:100%;font-variant-numeric:tabular-nums}
.rp-matrix :is(th,td){border:1px solid var(--lu-border,#8886);padding:.13rem .28rem;text-align:center}
.rp-matrix th:first-child{text-align:left}
.rp-matrix td button{width:100%;display:grid;grid-template-columns:minmax(4.25rem,1fr) minmax(5.5rem,1.1fr);align-items:center;gap:.4rem;padding:.12rem .4rem;min-height:1.65rem}
.rp-matrix td button>span:first-child{text-align:right}
.rp-action .ti{font-size:1em;margin-inline-end:.2em}
.rp-action{display:block;text-align:left;white-space:nowrap;font-size:.9em;overflow:hidden;text-overflow:ellipsis}
.rp-matrix td button[aria-pressed="true"]{outline:2px solid var(--lu-primary,currentColor);outline-offset:-2px;background:var(--lu-accent-soft,#d58d352d);font-weight:bold}
.rp-status-info dd,.rp-memory{font-variant-numeric:tabular-nums}
.rp-memory{border-top:1px solid var(--lu-border,#8886);padding:.45rem .65rem}
.rp-memory-total{display:flex;justify-content:space-between;margin-bottom:.25rem}
.rp-memory-bar{display:flex;height:1rem;overflow:hidden;border:1px solid var(--lu-border,#8886)}
.rp-memory-bar span,.rp-memory-legend li span{background:var(--segment)}
.rp-memory-legend{display:flex;flex-wrap:wrap;gap:.2rem .85rem;list-style:none;margin:.3rem 0 0;padding:0}
.rp-memory-legend li{display:flex;align-items:center;gap:.3rem;white-space:nowrap}
.rp-memory-legend li span{width:.65rem;height:.65rem}
[data-kind="scanout"]{--segment:#cd812d}
[data-kind="reserve"]{--segment:#f1c68a}
[data-kind="dma"]{--segment:#9a689f}
[data-kind="rtos"]{--segment:#307baf}
[data-kind="rtos-free"]{--segment:#8fbcd5}
[data-kind="heap"]{--segment:#357a69}
[data-kind="heap-free"]{--segment:#97c4a6}
[data-kind="static"]{--segment:#8c8d8b}
</style>
