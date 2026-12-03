<script setup lang="ts">
import {onMounted,ref} from 'vue';
import {request} from '@frontend/state/device';
import {t} from '@frontend/state/appearance';
const state=ref<Record<string,number|string|boolean>>({}),name=ref(''),result=ref(''),busy=ref(false);
async function load(){const r=await request('/api/storage');if(!r.ok)throw Error(r.text);state.value=JSON.parse(r.text);name.value=String(state.value.name??'');}
async function save(){busy.value=true;try{const r=await request('/api/settings?'+new URLSearchParams({name:name.value}),{method:'POST'});if(!r.ok)throw Error(r.text);await load();result.value=t('Сохранено','Saved');}catch(e){result.value=String(e);}finally{busy.value=false;}}
onMounted(()=>load().catch(e=>result.value=String(e)));
const updateKey = ref(''), opening = ref(false), bootloaderStatus = ref('');
async function openBootloader() {
  opening.value = true;
  bootloaderStatus.value = '';
  try {
    const response = await fetch('/api/bootloader/enter', {
      method: 'POST', headers: {'X-Update-Key': updateKey.value}, cache: 'no-store'
    });
    if (response.status !== 202) throw Error(await response.text());
    if (updateKey.value) sessionStorage.setItem('nabootloader.update-key', updateKey.value);
    bootloaderStatus.value = t('Загрузчик запускается…', 'Starting bootloader…');
    const until = Date.now() + 90000;
    while (Date.now() < until) {
      await new Promise(resolve => setTimeout(resolve, 600));
      try {
        const status = await fetch('/api/bootloader/status', {
          cache: 'no-store', signal: AbortSignal.timeout(1500)
        });
        if (status.ok && await status.text() === 'NaBootloader') {
          location.assign('/bootloader');
          return;
        }
      } catch { /* The Pico reconnects to Wi-Fi after reset. */ }
    }
    throw Error(t('Загрузчик не ответил', 'Bootloader did not respond'));
  } catch (error) {
    sessionStorage.removeItem('nabootloader.update-key');
    bootloaderStatus.value = String(error);
  } finally {
    opening.value = false;
  }
}
</script>
<template><section class="panel"><div class="panel-head"><h2>Flash · LittleFS / NVS</h2></div><div class="table-wrap"><table><thead><tr><th>{{t('Раздел','Partition')}}</th><th>{{t('Начало','Offset')}}</th><th class="numeric">KiB</th><th>{{t('Назначение','Purpose')}}</th></tr></thead><tbody><template v-if="state.bootloader"><tr><td>NaBootloader</td><td class="mono">0x001000</td><td class="numeric">456</td><td>{{t('Обновление','Firmware update')}}</td></tr>
<tr><td>NaWFstore NVS</td><td class="mono">0x073000</td><td class="numeric">32</td><td>{{t('Профили Wi-Fi','Wi-Fi profiles')}}</td></tr>
<tr><td>{{t('Приложение','Application')}}</td><td class="mono">0x080000</td><td class="numeric">3 084</td><td>HDMI / NaWServer</td></tr></template><tr v-else><td>Firmware</td><td class="mono">0x000000</td><td class="numeric">2048</td><td>C++ / Pico SDK / FreeRTOS / NaWServer</td></tr><tr><td>LittleFS</td><td class="mono">{{state.bootloader ? '0x383000' : '0x200000'}}</td><td class="numeric">{{state.fs_bytes === undefined ? '—' : Number(state.fs_bytes)/1024}}</td><td>Vue UI / assets</td></tr>
<tr v-if="!state.bootloader"><td>NVS</td><td class="mono">0x3C0000</td><td class="numeric">256</td><td>{{t('Настройки · CRC / две банки','Settings · CRC / two banks')}}</td></tr></tbody></table></div></section>
<section v-if="!state.bootloader" class="panel"><div class="panel-head"><h2>{{t('Сохранённые настройки платы','Persisted device settings')}}</h2><span>{{state.fs_mounted?'LittleFS online':'LittleFS offline'}}</span></div><form class="input-row" @submit.prevent="save"><label for="rp-name">{{t('Имя','Name')}}</label><input id="rp-name" v-model="name" maxlength="47" required><button class="primary" :disabled="busy">{{t('Сохранить в NVS','Save to NVS')}}</button><span class="rp-save-result" role="status" :data-tooltip="result">{{result}}</span></form><dl class="details"><div><dt>NVS generation</dt><dd>{{state.nvs_generation??'—'}}</dd></div><div><dt>{{t('Запусков / сохранений','Boots / saves')}}</dt><dd>{{state.boot_count??'—'}} / {{state.save_count??'—'}}</dd></div><div><dt>LittleFS {{t('занято, КиБ','used, KiB')}}</dt><dd>{{Number(state.fs_used_bytes??0)/1024}}</dd></div></dl></section><section v-if="state.bootloader" class="panel">
  <div class="panel-head"><h2>LittleFS</h2><span>{{state.fs_mounted ? 'online' : 'offline'}}</span></div>
  <dl class="details">
    <div><dt>{{t('Занято, КиБ','Used, KiB')}}</dt><dd>{{state.fs_mounted ? Number(state.fs_used_bytes)/1024 : '—'}}</dd></div>
    <div><dt>{{t('Свободно, КиБ','Free, KiB')}}</dt><dd>{{state.fs_mounted ? Number(state.fs_free_bytes)/1024 : '—'}}</dd></div>
  </dl>
</section>
<section v-if="state.bootloader" class="panel"><div class="panel-head"><h2>{{t('Обновление прошивки','Firmware update')}}</h2></div>
  <form class="input-row" @submit.prevent="openBootloader">
    <label for="rp-update-key">{{t('Ключ обновления','Update key')}}</label>
    <input id="rp-update-key" v-model="updateKey" type="password" autocomplete="off" :disabled="opening"
      :required="state.bootloader_key_required === true">
    <button class="primary" :disabled="opening">{{t('Открыть загрузчик','Open bootloader')}}</button>
    <span class="rp-save-result" role="status" :data-tooltip="bootloaderStatus">{{bootloaderStatus}}</span>
  </form>
</section>
</template>
<style scoped>.rp-save-result{display:inline-block;width:130px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}</style>
