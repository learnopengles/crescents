/* Numeric checks of the running page against the host references. Paste this
   file into the page's console (or load it with a <script> tag), then call
   the functions. Reference files are fetched from the page's own folder, so
   put them in platforms/web/build/ first. See docs/checks.md for the comparisons.

   The page's debug views write numbers as pixel values; these functions read
   the canvas back and decode them. */

'use strict';

var ECLIPSE_REFERENCE_PATH = 0.800656319; /* eclipse_reference_path() */

/* The canvas as it was presented on the next frame: {w, h, data (RGBA bytes)}. */
function grabCanvas() {
  /* The float canvas is display-p3: drawImage converts its codes to sRGB. */
  if (Module.floatCanvas) throw new Error('load the page with ?hdr=0 for the numeric checks');
  return new Promise(function (resolve) {
    requestAnimationFrame(function () {
      var c = Module.canvas, o = new OffscreenCanvas(c.width, c.height);
      var g = o.getContext('2d', { willReadFrequently: true });
      g.drawImage(c, 0, 0);
      resolve({ w: c.width, h: c.height, data: g.getImageData(0, 0, c.width, c.height).data });
    });
  });
}

function waitFrames(n) {
  return new Promise(function (resolve) {
    (function step() { if (n-- <= 0) resolve(); else requestAnimationFrame(step); })();
  });
}

/* A binary 16-bit PGM (P5, maxval 65535) as {w, h, v: Float64Array in 0..1}. */
async function fetchPgm(url) {
  var response = await fetch(url, { cache: 'no-store' });
  if (!response.ok) throw new Error(url + ': HTTP ' + response.status);
  var b = new Uint8Array(await response.arrayBuffer());
  var pos = 0, tok = [];
  while (pos < b.length && tok.length < 4) {
    var s = '';
    while (b[pos] > 32) s += String.fromCharCode(b[pos++]);
    pos++;
    if (s) tok.push(s);
  }
  if (tok[0] !== 'P5' || tok[3] !== '65535') throw new Error('not a 16-bit P5: ' + url);
  var w = +tok[1], h = +tok[2];
  if (!Number.isSafeInteger(w) || !Number.isSafeInteger(h) || w < 1 || h < 1 || b.length - pos !== 2 * w * h)
    throw new Error('invalid PGM dimensions or length: ' + url);
  var v = new Float64Array(w * h);
  for (var i = 0; i < w * h; i++) v[i] = (b[pos + 2 * i] * 256 + b[pos + 2 * i + 1]) / 65535;
  return { w: w, h: h, v: v };
}

/* COMPUTED SHADOW. Compares the app's lit fraction over the square of `side`
   metres in x, z centred on (cx, cz), on receiver 0 (the ground, the default)
   or 1 (the bench seat), with a reference PGM of the same square
   (tests/build/shadow_reference or tools/blender_reference.py). Uses the
   reference Path unless a different path is supplied. Turns the Wind switch
   off (the page sets the wind itself from the switch and the sample count);
   waits for the exact 1,024-sample mean. Returns the mean of each image and
   the mean absolute difference, as fractions of full sunlight. */
async function checkShadow(pgmUrl, cx, cz, side, receiver, path = ECLIPSE_REFERENCE_PATH) {
  var ref = await fetchPgm(pgmUrl);
  var wind = document.getElementById('wind');
  wind.checked = false;
  wind.dispatchEvent(new Event('change'));
  Module._platform_set_playing(0); /* the exact mean needs the eclipse to stand still */
  Module._platform_set_path(path);
  Module._platform_set_card(1);
  Module._platform_set_debug_view(cx, cz, side, receiver || 0);
  await waitFrames(2);
  while (Module._platform_shadow_samples() < 1024) await waitFrames(10);
  await waitFrames(3);
  var img = await grabCanvas();
  Module._platform_set_debug_view(0, 0, 0, 0);
  Module._platform_set_card(0);
  /* The view is the centred square of min(w, h) pixels. Average the app's
     pixels that fall into each reference pixel. */
  var n = Math.min(img.w, img.h);
  var x0 = Math.floor((img.w - n) / 2), y0 = Math.floor((img.h - n) / 2);
  var sum = new Float64Array(ref.w * ref.h), cnt = new Float64Array(ref.w * ref.h);
  for (var y = 0; y < n; y++) {
    var ry = Math.min(ref.h - 1, Math.floor((y + 0.5) * ref.h / n));
    for (var x = 0; x < n; x++) {
      var rx = Math.min(ref.w - 1, Math.floor((x + 0.5) * ref.w / n));
      sum[ry * ref.w + rx] += img.data[4 * ((y0 + y) * img.w + x0 + x)] / 255;
      cnt[ry * ref.w + rx] += 1;
    }
  }
  var meanApp = 0, meanRef = 0, diff = 0, used = 0;
  for (var i = 0; i < sum.length; i++) {
    if (!cnt[i]) continue;
    var a = sum[i] / cnt[i];
    meanApp += a; meanRef += ref.v[i]; diff += Math.abs(a - ref.v[i]); used++;
  }
  return { meanApp: meanApp / used, meanRef: meanRef / used, meanAbsDiff: diff / used,
           viewPixels: n, referencePixels: ref.w };
}

/* SKY. Reads the sky probe view (platform_set_sky_debug). mode: 1 luminance,
   2/3/4 red/green/blue. Returns {at(azDeg, elDeg) -> cd/m^2, eUp, eDown,
   eSun (lux), exposure}. Throws when the calibration block reads wrong, which
   means the canvas bytes are not exact and no number can be trusted. */
async function readSkyProbe(mode, singleOnly) {
  Module._platform_set_sky_debug(mode, singleOnly ? 1 : 0);
  await waitFrames(4);
  var img = await grabCanvas();
  Module._platform_set_sky_debug(0, 0);
  function value(i, j) {
    var p = 4 * (j * img.w + i);
    var n = img.data[p] * 65536 + img.data[p + 1] * 256 + img.data[p + 2];
    return Math.pow(2, n / 16777215 * 48 - 24);
  }
  var p0 = 4 * (3 * img.w + 3);
  if (img.data[p0] !== 0x12 || img.data[p0 + 1] !== 0x34 || img.data[p0 + 2] !== 0x56)
    throw new Error('calibration block reads ' + [img.data[p0], img.data[p0 + 1], img.data[p0 + 2]]);
  function strip(k) { return value(Math.floor((k + 0.5) * img.w / 4), img.h - 8); }
  return {
    at: function (azDeg, elDeg) {
      if (elDeg > 89) azDeg = 180; /* the zenith is every azimuth; stay off the calibration block */
      var x = ((azDeg % 360 + 360) % 360) / 360 * img.w - 0.5;
      var y = Math.max(0, Math.min(img.h - 18, (90 - elDeg) / 180 * img.h - 0.5));
      var i = Math.floor(x), j = Math.floor(y);
      var left = (i + img.w) % img.w, right = (left + 1) % img.w;
      var fx = x - i, fy = y - j;
      return (1 - fy) * ((1 - fx) * value(left, j) + fx * value(right, j)) +
             fy * ((1 - fx) * value(left, j + 1) + fx * value(right, j + 1));
    },
    eUp: strip(0), eDown: strip(1), eSun: strip(2), exposure: strip(3),
  };
}

/* Compares the app's single-scattering sky with `sky_reference single <s>`
   (its JSON saved as `url`). Returns the worst and mean relative difference
   per channel over the samples the reference puts above 0.1 cd/m^2 (darker
   ones are below what the app's half-float table resolves), and the largest
   app value among the samples left out. Set the page's eclipse to the same
   value first. */
async function checkSkySingle(url) {
  var ref = await (await fetch(url, { cache: 'no-store' })).json();
  Module._platform_set_playing(0); /* three channels, read frames apart, of one moment */
  var path = ref.path === undefined ? ECLIPSE_REFERENCE_PATH : ref.path;
  Module._platform_set_path(path);
  var out = { path: path, slider: ref.slider, used: [0, 0, 0], worst: [0, 0, 0], mean: [0, 0, 0], worstAt: [], darkMax: 0 };
  for (var c = 0; c < 3; c++) {
    var probe = await readSkyProbe(2 + c, true);
    ref.samples.forEach(function (s) {
      var app = probe.at(s.az, s.el);
      if (s.rgb[c] < 0.1) { out.darkMax = Math.max(out.darkMax, app); return; }
      var rel = Math.abs(app - s.rgb[c]) / s.rgb[c];
      out.used[c]++; out.mean[c] += rel;
      if (rel > out.worst[c]) { out.worst[c] = rel; out.worstAt[c] = [s.az, s.el, app, s.rgb[c]]; }
    });
    out.mean[c] /= Math.max(out.used[c], 1);
  }
  return out;
}

/* All scattering orders, RGB. The oracle integrates the atmosphere. Its
   cosine-weighted hemisphere estimate excludes the separately drawn corona.
   The frame's upper-hemisphere fill includes both. */
async function checkSkyAll(url) {
  var ref = await (await fetch(url, { cache: 'no-store' })).json();
  if (!ref.e_up_lux || ref.max_order !== undefined) throw new Error('expected an untruncated all-orders reference');
  Module._platform_set_playing(0);
  Module._platform_set_path(ref.path);
  Module._platform_set_eclipse(ref.travel);
  var out = { worst: [], mean: [], worstAt: [], upperRelative: [], groundRelative: [] };
  for (var c = 0; c < 3; c++) {
    var probe = await readSkyProbe(c + 2, false);
    var expected = ref.e_up_lux.rgb[c] + ref.corona_horizontal_lux;
    out.upperRelative[c] = probe.eUp / expected - 1;
    out.groundRelative[c] = (probe.eUp + probe.eSun * Math.max(0, ref.sun_y)) /
                            (expected + ref.direct_horizontal_lux[c]) - 1;
    var worst = 0, sum = 0;
    for (var sample of ref.samples) {
      var error = Math.abs(probe.at(sample.az, sample.el) / sample.rgb[c] - 1);
      sum += error;
      if (error > worst) { worst = error; out.worstAt[c] = [sample.az, sample.el]; }
    }
    out.worst[c] = worst;
    out.mean[c] = sum / ref.samples.length;
  }
  return out;
}
