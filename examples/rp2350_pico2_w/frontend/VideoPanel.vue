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
const minW = 160, stepW = 32, minH = 96;
const plotW = 320, plotH = 180;
const sizes = [[160,120], [192,144], [256,192], [320,240], [480,320], [640,480], [704,576], [960,540], [1280,720]] as const;
const scenes = [
  {id: 0, label: ['Авиа', 'Flight']},
  {id: 1, label: ['Система', 'System']},
  {id: 3, label: ['GIF', 'GIF']},
  {id: 4, label: ['RGB', 'RGB']},
  {id: 2, label: ['Таблица', 'Test card']}
] as const;

interface Config { width: number; height: number; format: number; mode: number; scene: number; refresh_hz: number }
type Timing = readonly [width: number, height: number, maxHz: number];
interface State extends Config {
  ready: boolean; pending: boolean; error: string;
  min_refresh_hz: number; scanout_width: number; scanout_height: number; scanout_millihz: number;
  timings: Timing[];
  frames: number; sample_us: number; video_bytes: number; arena_bytes: number; dma_bytes: number;
  sram_bytes: number; rtos_capacity: number; rtos_free: number; rtos_min: number;
  libc_capacity: number; libc_free: number;
}

const actual = ref<State>();
const width = ref(640), height = ref(480), refresh = ref(60);
const busy = ref(false), sendingPickerSize = ref(false), error = ref('');
const zoom = ref<HTMLDialogElement>(), zoomBody = ref<HTMLElement>();
const zoomButton = ref<HTMLButtonElement>(), plot = ref<SVGSVGElement>();
const expanded = ref(false);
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
const maxW = computed(() => timing.value?.[0] ?? (actual.value?.scanout_width || 640));
const maxH = computed(() => timing.value?.[1] ?? (actual.value?.scanout_height || 480));
const visibleSizes = computed(() => sizes.filter(([w,h]) => w <= maxW.value && h <= maxH.value));
const valid = computed(() => !!timing.value && width.value >= minW && width.value <= maxW.value && width.value % stepW === 0
  && height.value >= minH && height.value <= maxH.value && Number.isInteger(height.value));
const applying = computed(() => busy.value || actual.value?.pending);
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

function heightLimit(c: State, w: number) {
  const overhead = videoBytes(c.format, c.mode, w, 0);
  const rowBytes = videoBytes(c.format, c.mode, w, 1) - overhead;
  return Math.min(maxH.value, Math.floor((c.arena_bytes - overhead) / rowBytes));
}

const xAt = (w: number) => w * plotW / maxW.value;
const yAt = (h: number) => h * plotH / maxH.value;

const allowed = computed(() => {
  const c = actual.value;
  if (!c?.ready || !timing.value) return;
  let edge = '', lastWidth = 0;
  for (let w = minW; w <= maxW.value; w += stepW) {
    const h = heightLimit(c, w);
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
  height.value = Math.max(minH, Math.min(heightLimit(c, w), Math.round(h)));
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

function cellStatus(format: number, mode: number) {
  if (mode > 0 && !formats[format].native) return t('Только PARTIAL', 'PARTIAL only');
  if (!valid.value || !actual.value) return '—';
  const deficit = videoBytes(format, mode) - actual.value.arena_bytes;
  if (deficit > 0) return t('Не хватает ', 'Short by ') + kib(deficit);
  return selected(format, mode) && actual.value.width === width.value && actual.value.height === height.value
    ? t('Включён', 'Active') : t('Включить', 'Enable');
}

function supported(format: number, mode: number) {
  return !!actual.value?.ready && valid.value && !applying.value &&
    (mode === 0 || formats[format].native) && videoBytes(format, mode) <= actual.value.arena_bytes;
}

function acceptStatus(value: unknown) {
  const state = value as State | undefined;
  if (!state || typeof state.frames !== 'number' || typeof state.sample_us !== 'number' ||
      typeof state.sram_bytes !== 'number' || !Array.isArray(state.timings)) return;
  actual.value = state;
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
        s.width === config.width && s.height === config.height && s.refresh_hz === config.refresh_hz) return;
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
    void apply({format: c.format, mode: c.mode, width: width.value, height: height.value, scene: c.scene, refresh_hz: refresh.value}, fromPicker);
}

function scheduleSize() {
  clearTimeout(sizeTimer);
  sizeTimer = setTimeout(applySize, 220);
}

function selectSize(w: number, h: number) {
  width.value = w;
  height.value = h;
  applySize();
}

function applyMode(format: number, mode: number) {
  clearTimeout(sizeTimer);
  if (actual.value && supported(format, mode))
    void apply({format, mode, width: width.value, height: height.value, scene: actual.value.scene, refresh_hz: refresh.value});
}

function applyScene(scene: number) {
  clearTimeout(sizeTimer);
  const c = actual.value;
  if (c?.ready && c.scene !== scene)
    void apply({format: c.format, mode: c.mode, width: c.width, height: c.height, scene, refresh_hz: c.refresh_hz});
}

const sizeProblem = computed(() => {
  const c = actual.value;
  if (c?.ready && !timing.value) return t('Частота вне диапазона', 'Refresh out of range');
  if (!valid.value) return t('Шаг W 32 / H 1', 'Step W 32 / H 1');
  if (c?.ready && videoBytes(c.format, c.mode) > c.arena_bytes)
    return t('Мало RAM для размера', 'Size exceeds RAM');
  return '';
});

const message = computed(() => error.value || actual.value?.error);
onUnmounted(() => { stopped = true; clearTimeout(sizeTimer); });
</script>

<template>
<section class="panel rp-video">
  <div class="panel-head"><h2>HDMI · {{t('Режим вывода','Video mode')}}</h2></div>
  <dialog ref="zoom" class="help-dialog rp-size-dialog" aria-labelledby="rp-zoom-title" @close="closePicker"
    @click.self="zoom?.close()">
    <header>
      <strong id="rp-zoom-title">{{t("Размер сцены","Scene size")}}</strong>
      <span class="rp-scanout">HDMI · {{scanoutLabel}}</span>
      <button type="button" class="icon-button" :aria-label="t('Закрыть','Close')" @click="zoom?.close()">
        <Icon name="x"/>
      </button>
    </header>
    <div ref="zoomBody" class="rp-zoom-body"></div>
  </dialog>
  <div class="rp-setup">
    <div class="rp-controls">
      <div class="effect-buttons" role="group" :aria-label="t('Сцена HDMI','HDMI scene')">
        <button v-for="scene in scenes" :key="scene.id" type="button" :disabled="!actual?.ready || applying"
          :aria-pressed="actual?.ready && actual.scene === scene.id" :class="{active:actual?.ready && actual.scene === scene.id}"
          @click="applyScene(scene.id)">{{t(...scene.label)}}</button>
      </div>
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
        <button v-for="[w,h] in visibleSizes" :key="w" type="button" :disabled="!actual?.ready || applying" :aria-pressed="width === w && height === h"
          :class="{active:width === w && height === h}" @click="selectSize(w,h)">{{w}}×{{h}}</button>
      </div>
    </div>
    <div class="rp-size-pane">
      <div class="rp-size-head">
        <output class="rp-scanout" data-testid="video-scanout">HDMI · {{scanoutLabel}}</output>
        <button ref="zoomButton" type="button" class="icon-button" :aria-label="t('Увеличить схему','Enlarge size picker')"
          :data-tooltip="t('Увеличить схему','Enlarge size picker')" @click="expandPicker">
          <Icon name="maximize"/>
        </button>
      </div>
      <Teleport :to="zoomBody" :disabled="!expanded">
        <div class="rp-size-content">
          <svg ref="plot" class="rp-size-plot" :viewBox="'0 0 ' + plotW + ' ' + plotH" tabindex="0" role="group"
            data-testid="video-size-picker" :aria-label="t('Размер сцены. Настройка стрелками.', 'Scene size. Adjust with arrow keys.')"
            :aria-disabled="pickerLocked" @pointerdown="startPicker" @pointermove="movePicker"
            @pointerup="finishPicker" @pointercancel="finishPicker" @lostpointercapture="finishPicker" @keydown="nudgePicker">
            <title>{{t('Потяните точку. Линия учитывает развёртку и видеопамять.', 'Drag the point. The boundary includes scanout and video memory limits.')}}</title>
            <rect :width="plotW" :height="plotH" class="rp-plot-surface"/>
            <template v-if="allowed">
              <path :d="allowed.area" class="rp-plot-allowed"/>
              <path :d="allowed.edge" class="rp-plot-edge"/>
            </template>
            <template v-if="pickerSize">
              <path :d="'M0 ' + pickerSize.y + 'H' + pickerSize.x + 'V0'" class="rp-plot-guides"/>
              <circle :cx="pickerSize.x" :cy="pickerSize.y" :r="expanded ? 3.4 : 7" class="rp-plot-handle"/>
            </template>
          </svg>
          <div class="rp-size-readout">
            <output class="rp-dimensions" data-testid="video-size-readout">
              <span>{{pickerSize?.w ?? '—'}}</span><span>×</span><span>{{pickerSize?.h ?? '—'}}</span>
            </output>
            <span>{{kib(pickerSize?.bytes)}} KiB</span>
          </div>
          <span class="rp-budget">{{t('Бюджет видео','Video budget')}} · {{kib(actual?.arena_bytes)}} KiB</span>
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
            <button type="button" :disabled="!supported(i,j)" :aria-label="f.name+' '+modes[j].name"
              :aria-pressed="selected(i,j)" :class="{active:selected(i,j)}"
              :title="cellStatus(i,j) + (valid && (j === 0 || f.native) ? ' · ' + kib(videoBytes(i,j)) + ' KiB' : '')" @click="applyMode(i,j)">
              <span>{{valid && (j===0 || f.native) ? kib(videoBytes(i,j)) : '—'}}</span>
              <span class="rp-action">{{cellStatus(i,j)}}</span>
            </button>
          </td>
        </tr>
      </tbody>
    </table>
  </div>
  <dl class="details rp-status-info">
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
.rp-controls{display:flex;align-items:center;flex-wrap:wrap;gap:.65rem;padding:.35rem .65rem;min-height:2.1rem}
.rp-controls label{display:flex;align-items:center;gap:.25rem}
.rp-controls input{width:5.25rem}
.rp-sizes{flex-wrap:wrap;font-variant-numeric:tabular-nums}
.rp-setup{display:grid;grid-template-columns:minmax(0,1fr) minmax(13rem,17rem);grid-template-rows:auto 1fr;padding-inline-end:.65rem}
.rp-setup > .rp-controls{grid-column:1;align-self:start}
.rp-size-pane{grid-column:2;grid-row:1 / 3;display:grid;align-content:start;gap:.22rem;padding:.35rem 0}
.rp-size-head{display:flex;align-items:center;justify-content:flex-end;gap:.3rem}
.rp-size-content{display:grid;gap:.22rem;min-width:0}
.rp-size-dialog{width:min(94vw,84rem,calc(176dvh - 10rem));max-width:none;max-height:94dvh}
.rp-size-dialog header .rp-scanout{margin-inline-start:auto}
.rp-zoom-body{padding:.55rem .7rem}
.rp-size-plot{display:block;width:100%;aspect-ratio:16 / 9;overflow:visible;touch-action:none;cursor:crosshair;border:1px solid var(--lu-border,#8886);border-radius:.25rem}
.rp-size-plot:focus-visible{outline:2px solid var(--lu-primary,currentColor);outline-offset:2px}
.rp-size-plot[aria-disabled="true"]{cursor:default}
.rp-plot-surface{fill:var(--lu-border,#8886);opacity:.28}
.rp-plot-allowed{fill:var(--lu-accent-soft,#d58d352d)}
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
.rp-matrix td button span:first-child{text-align:right}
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
