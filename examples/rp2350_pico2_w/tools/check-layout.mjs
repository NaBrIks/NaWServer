import {stat} from 'node:fs/promises';
const file = process.argv[2].replace(/\.elf\.bin$/, '.bin');
const limit = Number(process.argv[3] ?? 0x200000);
const filesystem = Number(process.argv[4] ?? 0x1c0000);
const size = (await stat(file)).size;
if (!Number.isSafeInteger(limit) || limit <= 0 || size > limit) {
  throw new Error("Firmware exceeds the application partition");
}
console.log("Flash: firmware " + size + " / " + limit + " bytes; LittleFS " + filesystem + " bytes");