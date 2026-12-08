// SPDX-License-Identifier: MIT
import {readFile, writeFile} from 'node:fs/promises';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';

const [library, output] = process.argv.slice(2);
const {encodeScreen} = await import(pathToFileURL(resolve(library, 'packages/screen-codec/index.js')));
let text = '#pragma once\n#include <cstdint>\nnamespace rp_demo::scenes::packets {\n';
for (const name of ['flight', 'system', 'colors', 'animation', 'color_range', 'cube', 'mountains', 'neon', 'mountains_gneon']) {
  const source = new URL('../scenes/' + name + '.json', import.meta.url);
  const bytes = encodeScreen(JSON.parse(await readFile(source, 'utf8')), name);
  text += 'inline constexpr std::uint8_t ' + name + '[] = {' + bytes.join(',') + '};\n';
}
const spiral = await readFile(new URL('../scenes/magic-spiral.rgb565', import.meta.url));
text += 'alignas(4) inline constexpr std::uint8_t spiral[] = {' + [...spiral].join(',') + '};\n';
const wheelSize = 64;
const wheel = Buffer.alloc(wheelSize * wheelSize * 3);
const radius = (wheelSize - 1) / 2;
for (let y = 0; y < wheelSize; y++) {
  for (let x = 0; x < wheelSize; x++) {
    const dx = x - radius, dy = radius - y;
    const distance = Math.hypot(dx, dy);
    const coverage = Math.max(0, Math.min(1, radius + 0.5 - distance));
    if (coverage === 0) continue;

    const saturation = Math.min(1, distance / radius);
    const hue = (Math.atan2(dy, dx) * 3 / Math.PI + 6) % 6;
    const channel = offset => {
      const sector = (offset + hue) % 6;
      const strength = Math.max(0, Math.min(sector, 4 - sector, 1));
      return Math.round(coverage * 255 * (1 - saturation * strength));
    };
    // LVGL RGB888 uses B, G, R byte order.
    const pixel = (y * wheelSize + x) * 3;
    wheel[pixel] = channel(1);
    wheel[pixel + 1] = channel(3);
    wheel[pixel + 2] = channel(5);
  }
}
text += 'inline constexpr unsigned wheel_size = ' + wheelSize + ';\n';
text += 'alignas(4) inline constexpr std::uint8_t wheel[] = {' + [...wheel].join(',') + '};\n';
await writeFile(output, text + '}\n');
