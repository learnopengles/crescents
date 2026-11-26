// Captures the poster: the one still used as the page's share image and as its
// no-WebGPU background (platforms/web/assets/poster.jpg). It drives a running
// headless Chromium-family browser over the DevTools protocol, at 1200 x 630
// CSS pixels and device pixel ratio 2 (2400 x 1260), on the 8-bit canvas
// (?hdr=0), with the page's own text and buttons hidden and the wind off, so
// the shadow is its exact still mean.
//
//   node tools/capture_poster.mjs <devtools-port> <page-url> <out.jpg> [title|path|ring]
//
//   title  (default, the poster) the title's view of the whole diorama, first contact
//   path   a walker's view along the path at 85%, crescents on the flags
//   ring   the diamond ring over the garden, just before second contact
//
// Set BROWSER to the path of a Chromium-family executable, then run:
//   "$BROWSER" --headless=new --user-data-dir="$(mktemp -d)" \
//     --remote-debugging-port=9345 --enable-unsafe-webgpu --mute-audio about:blank

import { writeFileSync } from 'node:fs';

const [port, pageUrl, out, shot = 'title'] = process.argv.slice(2);
const ECLIPSE_REFERENCE_PATH = 0.800656319; // eclipse_reference_path()
/* Each view: what to call on the page before the capture (travel: see ECLIPSE_TRAVEL_* in
   src/world/eclipse.h; camera: x, y, z in metres, yaw and pitch in degrees, as
   platform_set_debug_camera takes them). */
const SHOTS = {
  title: [],
  path: ['_platform_set_eclipse(0.85 * 0.40 / 0.99)', '_platform_set_fov(60)',
         '_platform_set_debug_camera(1, -0.7, 1.65, 3.2, -22, -26)'],
  ring: ['_platform_set_eclipse(0.4735)', '_platform_set_fov(60)',
         '_platform_set_debug_camera(1, 0.4, 1.65, 1.2, -30, 32)'],
};
if (!port || !pageUrl || !out || !SHOTS[shot]) {
  console.error('usage: node tools/capture_poster.mjs <devtools-port> <page-url> <out.jpg> [title|path|ring]');
  process.exit(2);
}

const target = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find(t => t.type === 'page');
const ws = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((resolve, reject) => { ws.onopen = resolve; ws.onerror = reject; });
let nextId = 0;
const pending = new Map();
ws.onmessage = e => {
  const m = JSON.parse(e.data);
  if (!pending.has(m.id)) return;
  const { resolve, reject } = pending.get(m.id);
  pending.delete(m.id);
  if (m.error) reject(new Error(m.error.message)); else resolve(m.result);
};
const send = (method, params = {}) => new Promise((resolve, reject) => {
  pending.set(++nextId, { resolve, reject });
  ws.send(JSON.stringify({ id: nextId, method, params }));
});
const evaluate = async expression =>
  (await send('Runtime.evaluate', { expression, returnByValue: true })).result.value;
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
async function until(expression, what, seconds) {
  for (let t = 0; !(await evaluate(expression)); t += 0.5) {
    if (t > seconds) throw new Error('timed out waiting for ' + what);
    await sleep(500);
  }
}

await send('Network.enable');
await send('Network.setCacheDisabled', { cacheDisabled: true });
await send('Emulation.setDeviceMetricsOverride', { width: 1200, height: 630, deviceScaleFactor: 2, mobile: false });
const url = new URL(pageUrl);
url.searchParams.set('hdr', '0');
await send('Page.navigate', { url: url.href });
await until(`document.body && document.body.dataset.state === 'title'`, 'the title', 180);
await evaluate(`document.head.insertAdjacentHTML('beforeend',
  '<style>body > :not(canvas) { display: none !important; }</style>')`);
/* The Wind switch, not _platform_set_wind: the page sets the wind itself from
   the switch whenever the sample count recovers. */
await evaluate(`(function () { var w = document.getElementById('wind');
  w.checked = false; w.dispatchEvent(new Event('change')); })()`);
for (const call of [`_platform_set_path(${ECLIPSE_REFERENCE_PATH})`, ...SHOTS[shot]])
  await evaluate('Module.' + call);
/* The still mean is complete at 1,024 sun points; the canvas has faded in long before. */
await sleep(1000);
await until('Module._platform_shadow_samples() >= 1024', 'the shadow', 60);
await sleep(500);
const { data } = await send('Page.captureScreenshot', { format: 'jpeg', quality: 90 });
writeFileSync(out, Buffer.from(data, 'base64'));
console.log(`${shot}: ${out}`);
ws.close();
