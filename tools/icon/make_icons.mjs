// SPDX-License-Identifier: GPL-3.0-or-later
// Draws the app's icon in every size the platforms ask for. The cube's faces are the three modes: a plan
// on top, a drawing on the left, a part on the right. Needs Playwright with Chromium, and ImageMagick for
// the .ico. The results are committed, so nobody needs to run this to build the app:
//   NODE_PATH=$(npm root -g) node tools/icon/make_icons.mjs
import { createRequire } from 'node:module';
import { execFileSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
const { chromium } = createRequire(import.meta.url)('playwright');

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');

// The cube, in a square of 1024 with its middle at 512. [small] 1: without the fine lines; 2: only its faces.
const cube = (small) => `
  <path d="M512 192 789 352 512 512 235 352Z" fill="#cfe3f7"/>
  <path d="M235 352 512 512 512 832 235 672Z" fill="#ffffff"/>
  <path d="M789 352 512 512 512 832 789 672Z" fill="#f2a33a"/>
  ${small === 2 ? '' : `<g transform="matrix(277 160 277 -160 235 352)" fill="none" stroke="#1d4a7a" stroke-width="${small ? 0.12 : 0.075}">
    <path d="M.17 .17H.83V.83H.17Z"/>${small ? '' : '<path d="M.52 .17V.38M.52 .62V.83"/>'}
  </g>
  <g transform="matrix(277 160 0 320 235 352)" fill="none" stroke="#1d4a7a" stroke-width="${small ? 0.1 : 0.05}">
    <circle cx=".5" cy="${small ? 0.5 : 0.4}" r=".22"/>
    ${small ? '' : '<path d="M.28 .47V.86M.72 .47V.86M.18 .78H.82" stroke-width=".035"/><path d="M.23 .83 .33 .73M.67 .83 .77 .73"/>'}
  </g>
  <g transform="matrix(277 -160 0 320 512 512)">
    <circle cx=".5" cy=".5" r=".24" fill="#a9620b"/>
    ${small ? '' : '<path d="M.5 .26A.24 .24 0 0 0 .5 .74A.3 .3 0 0 1 .5 .26" fill="#7c4504"/>'}
  </g>`}`;
const larger = (small) => [1, 1.18, 1.35][small];
const line = `<g fill="none" stroke="#fff" stroke-width="44" stroke-linejoin="round">
  <path d="M512 192 789 352V672L512 832 235 672V352Z"/><path d="M235 352 512 512 789 352M512 512V832"/></g>`;
const back = '<linearGradient id="b" x2="0" y2="1"><stop stop-color="#3b82c9"/><stop offset="1" stop-color="#1f558f"/></linearGradient>';
const svg = (inside) => `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024">${inside}</svg>`;
const scaled = (k, inside) => `<g transform="translate(${512 * (1 - k)} ${512 * (1 - k)}) scale(${k})">${inside}</g>`;

const full = (small) => svg(`<defs>${back}</defs><rect width="1024" height="1024" fill="url(#b)"/>${scaled(1.06 * larger(small), cube(small))}`);
const rounded = (small) => svg(`<defs>${back}</defs><rect x="24" y="24" width="976" height="976" rx="216" fill="url(#b)"/>${scaled(1.06 * larger(small), cube(small))}`);
// macOS leaves a margin around its rounded square.
const mac = (small) => svg(`<defs>${back}</defs><rect x="100" y="100" width="824" height="824" rx="185" fill="url(#b)"/>${scaled(0.9 * larger(small), cube(small))}`);

const browser = await chromium.launch();
const page = await browser.newPage();
async function png(path, picture, size) {
  await page.setViewportSize({ width: size, height: size });
  await page.setContent(`<body style="margin:0">${picture.replace('<svg ', `<svg style="display:block" width="${size}" height="${size}" `)}`);
  const file = path.startsWith('/') ? path : join(root, path);
  mkdirSync(dirname(file), { recursive: true });
  await page.screenshot({ path: file, omitBackground: true });
  return file;
}
const of = (kind, size) => kind(size <= 20 ? 2 : size <= 40 ? 1 : 0);

for (const [name, dp] of Object.entries({ mdpi: 1, hdpi: 1.5, xhdpi: 2, xxhdpi: 3, xxxhdpi: 4 })) {
  const res = `app/android/app/src/main/res/mipmap-${name}`;
  await png(`${res}/ic_launcher.png`, of(rounded, 48 * dp), 48 * dp);
  // Adaptive: 108 dp, of which the middle 66 always show.
  await png(`${res}/ic_launcher_foreground.png`, svg(scaled(0.66, cube(0))), 108 * dp);
  await png(`${res}/ic_launcher_monochrome.png`, svg(scaled(0.66, line)), 108 * dp);
  await png(`${res.replace('mipmap', 'drawable')}/launch_icon.png`, rounded(0), 160 * dp);
}
for (const [pt, scales] of [[20, [1, 2, 3]], [29, [1, 2, 3]], [40, [1, 2, 3]], [60, [2, 3]], [76, [1, 2]], [83.5, [2]], [1024, [1]]]) {
  for (const k of scales) {
    const file = await png(`app/ios/Runner/Assets.xcassets/AppIcon.appiconset/Icon-App-${pt}x${pt}@${k}x.png`, of(full, pt * k), pt * k);
    execFileSync('convert', [file, '-alpha', 'off', '-strip', `PNG24:${file}`]); // the App Store refuses transparency
  }
}
for (const [k, name] of [[1, ''], [2, '@2x'], [3, '@3x']]) {
  await png(`app/ios/Runner/Assets.xcassets/LaunchImage.imageset/LaunchImage${name}.png`, rounded(0), 160 * k);
}
for (const size of [16, 32, 64, 128, 256, 512, 1024]) {
  await png(`app/macos/Runner/Assets.xcassets/AppIcon.appiconset/app_icon_${size}.png`, of(mac, size), size);
}
const tmp = mkdtempSync(join(tmpdir(), 'aiocad-icon-'));
const ico = [];
for (const size of [16, 20, 24, 32, 40, 48, 64, 128, 256]) ico.push(await png(join(tmp, `${size}.png`), of(rounded, size), size));
execFileSync('convert', [...ico, join(root, 'app/windows/runner/resources/app_icon.ico')]);
for (const size of [16, 24, 32, 48, 64, 128, 256, 512]) await png(`packaging/linux/icons/${size}.png`, of(rounded, size), size);
writeFileSync(join(root, 'packaging/linux/icons/scalable.svg'), rounded(0).replace(/\n\s*/g, '') + '\n');
for (const [name, size] of [['StoreLogo', 50], ['Square150x150Logo', 150], ['Square44x44Logo', 44], ['Square44x44Logo.targetsize-256_altform-unplated', 256]])
  await png(`packaging/windows/assets/${name}.png`, of(rounded, size), size);
await png('app/assets/icon.png', rounded(0), 256);
await png('packaging/store/icon-512.png', full(0), 512);
await browser.close();
