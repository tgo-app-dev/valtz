// The page a PROGRAM runs in (DESIGN §4t): what valtz-procedural hands
// WebKit -- the document, the script run before anything of the
// page's, the module that loads the program -- as text, filled in with
// a render's values.

#ifndef VALTZ_PROCEDURAL_HARNESS_H
#define VALTZ_PROCEDURAL_HARNESS_H

#include <string_view>

namespace valtz::procedural {

// The scheme the page and everything it may load are served under: the
// only one its content rules, its CSP and its navigations allow.
inline constexpr std::string_view kScheme = "valtz-proc";
inline constexpr std::string_view kOrigin = "valtz-proc://local";

// What the page may load, and from where: its own scheme's -- the
// harness, the program, Valtz's copies of three.js and Babylon.js, the
// project's assets it was given -- and data in data: and blob: URLs the
// program makes itself. Nothing else: no network, no file, no frame, no
// worker.
inline constexpr std::string_view kContentSecurityPolicy =
    "default-src 'none'; "
    "script-src valtz-proc: 'unsafe-inline' 'unsafe-eval' "
    "'wasm-unsafe-eval' blob: data:; "
    "style-src valtz-proc: 'unsafe-inline' data: blob:; "
    "img-src valtz-proc: data: blob:; "
    "font-src data: blob:; "
    "media-src valtz-proc: data: blob:; "
    "connect-src valtz-proc: data: blob:; "
    "worker-src 'none'; child-src 'none'; frame-src 'none'; "
    "object-src 'none'; form-action 'none'; base-uri 'none'; "
    "manifest-src 'none'";

// WebKit's content rules, a layer under the CSP: every load blocked but
// the page's own scheme's and the data a program makes.
inline constexpr std::string_view kContentRules = R"JSON([
  {"trigger": {"url-filter": ".*"}, "action": {"type": "block"}},
  {"trigger": {"url-filter": "^valtz-proc:"},
   "action": {"type": "ignore-previous-rules"}},
  {"trigger": {"url-filter": "^data:"},
   "action": {"type": "ignore-previous-rules"}},
  {"trigger": {"url-filter": "^blob:"},
   "action": {"type": "ignore-previous-rules"}},
  {"trigger": {"url-filter": "^about:"},
   "action": {"type": "ignore-previous-rules"}}
])JSON";

// The document: @CSP@, @BABYLON@ (a script tag, or nothing), @WEBGPU@
// (three.webgpu.js, or in scene mode kWebGpuShim's file).
inline constexpr std::string_view kPage = R"HTML(<!doctype html>
<html><head><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="@CSP@">
<style>
html, body { margin: 0; padding: 0; width: 100%; height: 100%;
             overflow: hidden; background: transparent; }
</style>
<script type="importmap">
{"imports": {
  "three": "valtz-proc://local/lib/three/three.module.js",
  "three/webgpu": "valtz-proc://local/lib/three/@WEBGPU@",
  "three/tsl": "valtz-proc://local/lib/three/three.tsl.js",
  "three/addons/": "valtz-proc://local/lib/three/addons/",
  "three/examples/jsm/": "valtz-proc://local/lib/three/addons/"
}}
</script>
@BABYLON@<script type="module" src="valtz-proc://local/valtz.js"></script>
</head><body></body></html>
)HTML";

// SCENE MODE's three/webgpu: WebGPURenderer on three's own WebGL 2 back
// end (forceWebGL), so a node material's shaders are GLSL WebGL compiles
// -- what the capture reads (kSceneModule) and the core makes Metal
// (media/shader-msl.h). Everything else is three.webgpu.js's own.
inline constexpr std::string_view kWebGpuShimFile = "three.webgpu.scene.js";
inline constexpr std::string_view kWebGpuShim = R"JS(
import { WebGPURenderer as Real } from './three.webgpu.js';
export * from './three.webgpu.js';
export class WebGPURenderer extends Real {
  constructor(parameters = {}) {
    super({...parameters, forceWebGL: true});
  }
}
)JS";

inline constexpr std::string_view kBabylonTag =
    "<script src=\"valtz-proc://local/lib/babylon.js\"></script>\n";

// The module that loads the program, and says when it has: its errors
// reported, then whatever it asked to be waited for (valtz.ready).
inline constexpr std::string_view kLoader = R"JS(
const told = (m) => {
  try { window.webkit.messageHandlers.valtz.postMessage(m); } catch (e) {}
};
let ok = true;
// A 3-D scene asked for: three.js intercepted before the program runs.
if (window.__valtz_scene_on) {
  try {
    await import('valtz-proc://local/scene.js');
  } catch (e) {
    ok = false;
    window.__valtz_report(e, 'error');
  }
}
try {
  await import('valtz-proc://local/program.js');
} catch (e) {
  ok = false;
  window.__valtz_report(e, 'error');
}
try {
  await window.__valtz_waited();
} catch (e) {
  window.__valtz_report(e, 'error');
}
// Babylon.js compiles its shaders in parallel and draws a mesh only once
// its material is ready -- frames on the render's clock come faster than
// that, and the first ones would show nothing: each scene waited for.
const B = window.BABYLON;
if (B && B.EngineStore && B.EngineStore.Instances) {
  const late = new Promise((r) => setTimeout(r, 20000, 'late'));
  for (const engine of B.EngineStore.Instances) {
    for (const scene of engine.scenes || []) {
      try {
        if (await Promise.race([scene.whenReadyAsync(), late]) === 'late') {
          window.__valtz_report(
              new Error('a Babylon.js scene was not ready in 20 s'), 'warn');
        }
      } catch (e) {
        window.__valtz_report(e, 'error');
      }
    }
  }
}
told({event: 'loaded', ok});
)JS";

// Run before anything of the page's, in every frame: what could reach
// a network, a device or the person's data taken away; the CLOCK made
// the render's -- performance.now, Date, requestAnimationFrame -- and
// Math.random seeded; the console and every error told to Valtz; the
// program's `valtz` object. @PARAMS@: {"width", "height", "fps",
// "frames", "seed", "epoch", "rate" (the soundtrack's sample rate),
// "scene" (a 3-D scene taken, not pictures: kSceneModule), "webgpu" (the
// program imports three/webgpu),
// "assets": [{"name", "id", "kind", "type", "width", "height", "seconds",
// "url", "data" (small ones)}]}.
inline constexpr std::string_view kBootstrap = R"JS((() => {
'use strict';
const P = @PARAMS@;
const W = window;
const handler = W.webkit && W.webkit.messageHandlers &&
                W.webkit.messageHandlers.valtz;
let told = 0;
const post = (m) => {
  if (m.event === 'log' && ++told > 400) return;
  try { handler.postMessage(m); } catch (e) {}
};
const fixed = (o, k, v) => {
  try {
    Object.defineProperty(o, k, {value: v, writable: false,
                                 configurable: false});
  } catch (e) {}
};
const kept = (o, k, v) => {
  try {
    Object.defineProperty(o, k, {value: v, writable: true,
                                 configurable: false});
  } catch (e) {}
};
const getter = (o, k, g) => {
  try { Object.defineProperty(o, k, {get: g, configurable: false}); }
  catch (e) {}
};

// ---- nothing leaves the page --------------------------------------------
for (const k of [
    'RTCPeerConnection', 'webkitRTCPeerConnection', 'RTCDataChannel',
    'RTCRtpSender', 'RTCRtpReceiver', 'RTCRtpTransceiver',
    'RTCSessionDescription', 'RTCIceCandidate', 'RTCIceTransport',
    'RTCDtlsTransport', 'RTCSctpTransport', 'RTCCertificate',
    'RTCDTMFSender', 'RTCRtpScriptTransform', 'WebSocket', 'WebTransport',
    'EventSource', 'Worker', 'SharedWorker', 'ServiceWorker',
    'ServiceWorkerContainer', 'ServiceWorkerRegistration',
    'BroadcastChannel', 'Notification', 'PaymentRequest',
    'ApplePaySession', 'PushManager', 'MediaRecorder', 'MediaStream',
    'SpeechRecognition', 'webkitSpeechRecognition', 'speechSynthesis',
    'SpeechSynthesisUtterance', 'PublicKeyCredential',
    'IdentityCredential', 'showOpenFilePicker', 'showSaveFilePicker',
    'showDirectoryPicker', 'cookieStore']) {
  fixed(W, k, undefined);
}
fixed(W, 'open', () => null);
for (const k of [
    'mediaDevices', 'geolocation', 'clipboard', 'serviceWorker',
    'credentials', 'share', 'canShare', 'sendBeacon', 'bluetooth', 'usb',
    'hid', 'serial', 'xr', 'wakeLock', 'mediaSession', 'contacts',
    'getUserMedia', 'webkitGetUserMedia', 'requestMediaKeySystemAccess']) {
  fixed(navigator, k, undefined);
}

// ---- the render's clock -------------------------------------------------
let now = 0;
const RealDate = Date;
function VDate(...a) {
  if (!new.target) return new RealDate(P.epoch + now).toString();
  return a.length ? new RealDate(...a) : new RealDate(P.epoch + now);
}
VDate.prototype = RealDate.prototype;
VDate.now = () => P.epoch + now;
VDate.parse = RealDate.parse;
VDate.UTC = RealDate.UTC;
kept(W, 'Date', VDate);
kept(performance, 'now', () => now);
const frames = new Map();
let frameId = 0;
const raf = (cb) => { frames.set(++frameId, cb); return frameId; };
const caf = (id) => { frames.delete(id); };
kept(W, 'requestAnimationFrame', raf);
kept(W, 'cancelAnimationFrame', caf);
kept(W, 'webkitRequestAnimationFrame', raf);
kept(W, 'webkitCancelAnimationFrame', caf);

// Math.random, seeded: the same seed draws the same picture.
let a = P.seed >>> 0, b = Math.floor(P.seed / 4294967296) >>> 0;
let c = 0x9e3779b9, d = 0x243f6a88;
const random = () => {
  a |= 0; b |= 0; c |= 0; d |= 0;
  const t = (((a + b) | 0) + d) | 0;
  d = (d + 1) | 0;
  a = b ^ (b >>> 9);
  b = (c + (c << 3)) | 0;
  c = (c << 21) | (c >>> 11);
  c = (c + t) | 0;
  return (t >>> 0) / 4294967296;
};
for (let i = 0; i < 16; i++) random();
kept(Math, 'random', random);

// Drawn as nobody sees it, one pixel a CSS pixel, the page in view.
getter(W, 'devicePixelRatio', () => 1);
getter(document, 'hidden', () => false);
getter(document, 'visibilityState', () => 'visible');
getter(screen, 'width', () => P.width);
getter(screen, 'height', () => P.height);

// ---- told to Valtz ------------------------------------------------------
const text = (x) => {
  if (x instanceof Error) return `${x.name}: ${x.message}`;
  if (x && typeof x === 'object') {
    try { return JSON.stringify(x).slice(0, 400); } catch (e) {}
  }
  return String(x);
};
const where = (e) => {
  const at = {};
  if (e && typeof e === 'object') {
    if (e.sourceURL) at.source = String(e.sourceURL);
    if (e.line) at.line = e.line;
    if (e.column) at.column = e.column;
  }
  return at;
};
const report = (e, level) => {
  post(Object.assign({event: 'log', level: level || 'error',
                      text: text(e).slice(0, 2000)}, where(e)));
};
fixed(W, '__valtz_report', report);
for (const [k, level] of [['error', 'error'], ['warn', 'warn'],
                          ['log', 'log'], ['info', 'log'],
                          ['debug', 'log']]) {
  kept(console, k, (...args) => {
    post({event: 'log', level,
          text: args.map(text).join(' ').slice(0, 2000)});
  });
}
W.addEventListener('error', (e) => {
  const t = e.target;
  if (t && t !== W && (t.src || t.href)) {
    post({event: 'log', level: 'error',
          text: `could not load ${t.src || t.href}`});
    return;
  }
  post({event: 'log', level: 'error',
        text: e.message || text(e.error), source: e.filename,
        line: e.lineno, column: e.colno});
}, true);
W.addEventListener('unhandledrejection', (e) => {
  const r = e.reason;
  post(Object.assign({event: 'log', level: 'error',
                      text: 'unhandled rejection: ' + text(r)}, where(r)));
});
document.addEventListener('securitypolicyviolation', (e) => {
  post({event: 'log', level: 'warn',
        text: `refused: ${e.blockedURI || 'an inline resource'} ` +
              `(${e.effectiveDirective}): the page reaches nothing ` +
              `outside itself`});
});

// What it drew on, for a page left clear: canvases and their contexts.
const made = {};
const gpuCanvases = new Set();
const realContext = HTMLCanvasElement.prototype.getContext;
HTMLCanvasElement.prototype.getContext = function (type, ...rest) {
  const c = realContext.call(this, type, ...rest);
  if (c) made[type] = (made[type] || 0) + 1;
  if (c && type === 'webgpu') gpuCanvases.add(this);
  return c;
};

// WebGPU: WebKit's snapshot leaves a WebGPU canvas out -- so each is
// copied, right after the work that drew it is submitted, into a 2D
// canvas laid over it, which the snapshot takes.
const mirrors = new Map();
const mirror = () => {
  for (const cv of gpuCanvases) {
    if (!cv.isConnected || !cv.width || !cv.height) continue;
    let m = mirrors.get(cv);
    if (!m) {
      m = realCreate.call(document, 'canvas');
      m.dataset.valtzMirror = '';
      m.style.cssText = 'position:fixed;pointer-events:none;margin:0;' +
                        'padding:0;border:0';
      mirrors.set(cv, m);
    }
    if (m.previousSibling !== cv) cv.after(m);
    const r = cv.getBoundingClientRect();
    m.style.left = r.left + 'px';
    m.style.top = r.top + 'px';
    m.style.width = r.width + 'px';
    m.style.height = r.height + 'px';
    if (m.width !== cv.width) m.width = cv.width;
    if (m.height !== cv.height) m.height = cv.height;
    const g = realContext.call(m, '2d');
    g.clearRect(0, 0, m.width, m.height);
    g.drawImage(cv, 0, 0);
  }
};
if (W.GPUQueue) {
  const realSubmit = GPUQueue.prototype.submit;
  GPUQueue.prototype.submit = function (...args) {
    const r = realSubmit.apply(this, args);
    try { mirror(); } catch (e) {}
    return r;
  };
}

// <video>: held to the clip's clock -- never played, sought to each
// frame's time (its loop wrapping it; `data-valtz-start` seconds later)
// before that frame is drawn -- muted. Those made by the program but not
// on the page too (a texture's).
const videos = new Set();
const realCreate = Document.prototype.createElement;
Document.prototype.createElement = function (tag, ...rest) {
  const el = realCreate.call(this, tag, ...rest);
  if (String(tag).toLowerCase() === 'video') videos.add(el);
  return el;
};
HTMLMediaElement.prototype.play = function () {
  this.muted = true;
  return Promise.resolve();
};
// three.js's VideoTexture then updates every frame, not on a callback a
// held video may never call.
try { delete HTMLVideoElement.prototype.requestVideoFrameCallback; }
catch (e) {}
const once = (el, ev, ms) => new Promise((resolve) => {
  const done = () => { el.removeEventListener(ev, done); resolve(); };
  el.addEventListener(ev, done);
  setTimeout(done, ms);
});
const holdVideo = async (v, t) => {
  if (!v.currentSrc && !v.src && !v.querySelector('source')) return;
  v.muted = true;
  if (!v.paused) v.pause();
  if (v.readyState < 1) await once(v, 'loadedmetadata', 10000);
  const d = v.duration;
  if (!(d > 0) || !isFinite(d)) return;
  let at = Math.max(0, t - (Number(v.dataset.valtzStart) || 0));
  at = v.loop ? at % d : Math.min(at, Math.max(0, d - 0.001));
  if (Math.abs(v.currentTime - at) > 0.0005) {
    const sought = once(v, 'seeked', 10000);
    v.currentTime = at;
    await sought;
  }
  if (v.readyState < 2) await once(v, 'loadeddata', 10000);
};

// ---- the project's assets, read-only ------------------------------------
const assets = Object.freeze((P.assets || []).map((a) => Object.freeze(a)));
const find = (key) => {
  if (typeof key === 'number') return assets[key];
  const k = String(key);
  return assets.find((a) => a.name === k) || assets.find((a) => a.id === k) ||
         assets.find((a) => a.name.toLowerCase() === k.toLowerCase());
};
const need = (key, kinds) => {
  const a = find(key);
  if (!a) {
    throw new Error(`no asset "${key}": the program reads ` +
                    (assets.map((x) => `"${x.name}"`).join(', ') || 'none'));
  }
  if (kinds && !kinds.includes(a.kind)) {
    throw new Error(`"${a.name}" is a ${a.kind}, not a ${kinds.join(' or ')}`);
  }
  return a;
};
const picture = (src, what) => new Promise((resolve, reject) => {
  const img = new Image();
  img.onload = () => resolve(img);
  img.onerror = () => reject(new Error(`could not read ${what}`));
  img.src = src;
});
const read = async (a) => {
  const r = await fetch(a.data || a.url);
  if (!r.ok) throw new Error(`could not read "${a.name}"`);
  return r;
};

// ---- sound --------------------------------------------------------------
// A clip's SOUNDTRACK: an OfflineAudioContext the clip's length, rendered
// once its frames are drawn -- what is connected to its destination,
// scheduled on its own clock from 0. A program's `new AudioContext()` is
// it too: nothing plays aloud.
const RealOffline = W.OfflineAudioContext;
let soundtrack = null;
const audio = () => {
  if (!soundtrack) {
    const secs = P.frames > 0 ? P.frames / P.fps : 1;
    soundtrack = new RealOffline(2, Math.max(1, Math.round(secs * P.rate)),
                                 P.rate);
  }
  return soundtrack;
};
const sameContext = function () { return audio(); };
kept(W, 'AudioContext', sameContext);
kept(W, 'webkitAudioContext', sameContext);
fixed(W, '__valtz_sound', async () => {
  if (!soundtrack || P.frames <= 0) return null;
  const buf = await soundtrack.startRendering();
  const ch = buf.numberOfChannels;
  const n = buf.length;
  const chans = [];
  for (let c = 0; c < ch; c++) chans.push(buf.getChannelData(c));
  const pcm = new Int16Array(n * ch);
  let peak = 0;
  for (let i = 0; i < n; i++) {
    for (let c = 0; c < ch; c++) {
      const s = Math.max(-1, Math.min(1, chans[c][i]));
      peak = Math.max(peak, Math.abs(s));
      pcm[i * ch + c] = s < 0 ? s * 32768 : s * 32767;
    }
  }
  if (peak === 0) return {peak: 0};
  const bytes = new Uint8Array(pcm.buffer);
  let bin = '';
  for (let i = 0; i < bytes.length; i += 0x8000) {
    bin += String.fromCharCode.apply(null, bytes.subarray(i, i + 0x8000));
  }
  return {peak, rate: buf.sampleRate, channels: ch, frames: n,
          data: btoa(bin)};
});

// ---- the program's `valtz` ----------------------------------------------
const onFrame = [];
const waits = [];
let canvas = null;
const api = {
  width: P.width,
  height: P.height,
  fps: P.fps,
  frames: P.frames,
  duration: P.frames > 0 ? P.frames / P.fps : 0,
  still: P.frames === 0,
  seed: P.seed,
  get time() { return now / 1000; },
  get frame() { return Math.round(now * P.fps / 1000); },
  random,
  onFrame(fn) { if (typeof fn === 'function') onFrame.push(fn); },
  ready(p) { waits.push(Promise.resolve(p)); },
  // The assets it was given: by name (or id, or place), their files at
  // `url`, small ones at `data` too, read at once.
  assets,
  asset(key) { return need(key); },
  // A picture -- an image asset, a clip's frame at `t` seconds -- loaded
  // as an <img>: for drawImage, a texture.
  image(key, t) {
    const a = need(key, ['image', 'video']);
    if (a.kind === 'video') return api.frame(key, t || 0);
    return picture(a.data || a.url, `"${a.name}"`);
  },
  frame(key, t) {
    const a = need(key, ['video', 'image']);
    if (a.kind === 'image') return picture(a.data || a.url, `"${a.name}"`);
    const at = Math.max(0, Math.min(Number(t) || 0, a.seconds || 0));
    return picture(`${a.url}/frame/${at.toFixed(4)}`,
                   `"${a.name}" at ${at.toFixed(2)} s`);
  },
  async text(key) { return (await read(need(key))).text(); },
  async bytes(key) { return (await read(need(key))).arrayBuffer(); },
  // A sound -- or a clip's -- decoded: an AudioBuffer, to play into the
  // soundtrack or to read (valtz.level).
  async sound(key) {
    const a = need(key, ['audio', 'video']);
    const bytes = await (await read(a)).arrayBuffer();
    return new RealOffline(2, 1, P.rate).decodeAudioData(bytes);
  },
  // How loud a sound is about `t` seconds -- the RMS of its channels over
  // `span` seconds (a frame's by default), 0 ... 1: what moves with it.
  level(buffer, t, span) {
    if (!buffer || !buffer.getChannelData) return 0;
    const w = Math.max(1, Math.round((span || 1 / P.fps) *
                                     buffer.sampleRate));
    const from = Math.max(0, Math.round(t * buffer.sampleRate - w / 2));
    const to = Math.min(buffer.length, from + w);
    if (to <= from) return 0;
    let sum = 0;
    for (let c = 0; c < buffer.numberOfChannels; c++) {
      const d = buffer.getChannelData(c);
      for (let i = from; i < to; i++) sum += d[i] * d[i];
    }
    return Math.sqrt(sum / ((to - from) * buffer.numberOfChannels));
  },
  // The clip's soundtrack (an OfflineAudioContext the clip's length):
  // connect to valtz.audio.destination, schedule from 0.
  get audio() { return audio(); },
  // The three.js scene -- and the camera it is seen through -- a 3-D
  // composition is made of, where the program renders none itself (one
  // it renders is taken by itself). Elsewhere, nothing.
  scene(scene, camera) {
    if (W.__valtz_pick) W.__valtz_pick(scene, camera);
  },
  // A material's own Metal for the 3-D viewport (DESIGN §6c): its vertex
  // and fragment functions -- valtz_vertex, valtz_fragment -- after the
  // header Valtz writes (media/shader-msl.h); three.js draws its own.
  metal(material, src) {
    if (!material || !material.isMaterial) return material;
    const s = typeof src === 'string' ? {vertex: src, fragment: ''}
                                      : (src || {});
    material.userData = material.userData || {};
    material.userData.valtzMetal = {vertex: String(s.vertex || ''),
                                    fragment: String(s.fragment || '')};
    return material;
  },
  get canvas() {
    if (!canvas) {
      canvas = document.createElement('canvas');
      canvas.width = P.width;
      canvas.height = P.height;
      canvas.style.cssText =
          'position:fixed;left:0;top:0;width:100%;height:100%;' +
          'display:block';
      (document.body || document.documentElement).appendChild(canvas);
    }
    return canvas;
  },
};
fixed(W, 'valtz', Object.freeze(api));
fixed(W, '__valtz_scene_on', !!P.scene);
fixed(W, '__valtz_scene_params', Object.freeze({webgpu: !!P.webgpu,
                                                 frames: P.frames}));
fixed(W, '__valtz_waited', () => Promise.all(waits));
// The page as it is: what a clear one held.
fixed(W, '__valtz_inspect', () => ({
  canvases: document.querySelectorAll('canvas').length,
  contexts: Object.keys(made).reduce((n, k) => n + made[k], 0),
  svgs: document.querySelectorAll('svg').length,
  elements: document.body ? document.body.querySelectorAll('*').length : 0,
  on_frame: onFrame.length,
  waiting: frames.size,
  valtz_canvas: !!canvas,
}));

// A frame: the clock at it, what was waiting for it run -- the frame
// callbacks requestAnimationFrame queued, valtz.onFrame's -- and the
// page's own animations held there.
fixed(W, '__valtz_step', async (i) => {
  now = i * 1000 / P.fps;
  try {
    for (const an of document.getAnimations()) {
      an.pause();
      an.currentTime = now;
    }
  } catch (e) {}
  for (const s of document.querySelectorAll('svg')) {
    try { s.pauseAnimations(); s.setCurrentTime(now / 1000); } catch (e) {}
  }
  // Its videos at the frame's time, first: what draws them reads them.
  const held = new Set([...videos, ...document.querySelectorAll('video')]);
  await Promise.all([...held].map((v) => holdVideo(v, now / 1000)
                                         .catch(() => {})));
  const due = [...frames.values()];
  frames.clear();
  for (const cb of due) {
    try { cb(now); } catch (e) { report(e); }
  }
  for (const fn of onFrame) {
    try { await fn(now / 1000, i); } catch (e) { report(e); }
  }
  await new Promise((r) => setTimeout(r, 0));
  return true;
});
})();
)JS";

// SCENE MODE (media/program-scene.h): loaded before the program, it
// intercepts three.js -- WebGLRenderer's render (WebGPURenderer's too
// where the program imports it) notes the scene and camera it is given
// and draws nothing but on a frame a look is taken -- and after each
// frame walks the scene: each object's world matrix when it changed, its
// visibility; what an object is, the first time. Then its geometries'
// and textures' bytes, a chunk at a time. The capture's layout is
// program-scene.cc's.
inline constexpr std::string_view kSceneModule = R"JS(
import * as THREE from 'three';
const W = window;
const P = W.__valtz_scene_params || {};
let picked = null;          // valtz.scene's
let calls = [];             // this frame's render calls
let current = null;         // the scene and camera taken
let drawing = false;
const note = (scene, camera, offscreen) => {
  if (scene && scene.isObject3D) {
    calls.push({scene, camera: camera && camera.isCamera ? camera : null,
                offscreen});
  }
};
let shaded = false;           // a shader seen: three draws every frame
let renderOf = null;          // the render call drawing now
const wrapped = (real, k) => function (scene, camera, ...rest) {
  // Into a render target (a texture a shader samples): not the scene.
  let offscreen = false;
  try {
    offscreen = typeof this.getRenderTarget === 'function' &&
                !!this.getRenderTarget();
  } catch (e) {}
  note(scene, camera, offscreen);
  if (drawing || shaded) {
    if (this.backend) hookBackend(this.backend);
    renderOf = {scene, camera};
    return real.call(this, scene, camera, ...rest);
  }
  return k === 'renderAsync' ? Promise.resolve() : undefined;
};
// A method on the prototype wrapped there; one a constructor assigns to
// each renderer (WebGLRenderer's `this.render = ...`) caught as it is
// assigned, by a setter on the prototype, and wrapped on the instance.
const wrap = (proto, k, make = wrapped) => {
  if (!proto) return;
  const real = proto[k];
  if (typeof real === 'function') {
    proto[k] = make(real, k);
    return;
  }
  Object.defineProperty(proto, k, {
    configurable: true,
    get() { return undefined; },
    set(fn) {
      Object.defineProperty(this, k, {
        value: typeof fn === 'function' ? make(fn, k) : fn,
        writable: true, configurable: true, enumerable: true});
    },
  });
};
wrap(THREE.WebGLRenderer.prototype, 'render');
// Each object WebGLRenderer draws, and what it drew it with.
wrap(THREE.WebGLRenderer.prototype, 'renderBufferDirect', (real) =>
  function (camera, scene, geometry, material, object, group) {
    const r = real.call(this, camera, scene, geometry, material, object,
                        group);
    drew(this.getContext(), object, material, camera);
    return r;
  });
// ... and three's WebGL 2 back end (WebGPURenderer, forced onto it).
const hooked = new WeakSet();
const hookBackend = (b) => {
  const proto = Object.getPrototypeOf(b);
  if (!proto || hooked.has(proto) || typeof proto.draw !== 'function' ||
      !b.gl) return;
  hooked.add(proto);
  const real = proto.draw;
  proto.draw = function (ro, ...rest) {
    const out = real.call(this, ro, ...rest);
    // Its colour linear, made sRGB by three's output pass (left out):
    // the viewport encodes it where the renderer's output is sRGB.
    const r = this.renderer;
    const linear = !!(r && r.outputColorSpace === THREE.SRGBColorSpace);
    if (ro && this.gl) {
      drew(this.gl, ro.object, ro.material, ro.camera, linear);
    }
    return out;
  };
};
if (P.webgpu) {
  try {
    const G = await import('three/webgpu');
    wrap(G.WebGPURenderer.prototype, 'render');
    wrap(G.WebGPURenderer.prototype, 'renderAsync');
  } catch (e) {}
}
W.__valtz_pick = (scene, camera) => {
  if (scene && scene.isObject3D) {
    picked = {scene, camera: camera && camera.isCamera ? camera : null};
  }
};
W.__valtz_scene_draw = (on) => { drawing = !!on; };

// ---- shaders: what WebGL compiles, and each draw's uniforms ------------
// (media/shader-msl.h). A shaded object -- a ShaderMaterial, a raw one, a
// node material with nodes of its own, a material changed by
// onBeforeCompile, a valtz.metal one; Points and Lines -- is drawn by the
// viewport with the program three.js compiled for it: its GLSL as WebGL
// was given it, its attributes raw, and at each frame the values its
// uniforms held when it was drawn. Once one is seen three draws every
// frame (else only the looks), so those values are there to read.
const GL = W.WebGL2RenderingContext && W.WebGL2RenderingContext.prototype;
const srcOf = new WeakMap(), kindOf = new WeakMap(), attached = new WeakMap();
const glTex = new WeakMap();      // WebGLTexture -> its upload and sampling
const boundTex = new Map();       // unit -> {2d: tex, cube: tex}
let unit = 0;
let flipY = false;
const uboData = new WeakMap();    // WebGLBuffer -> Uint8Array copy
const uboAt = [];                 // binding index -> {buffer, offset}
let uboBound = null;              // UNIFORM_BUFFER's generic binding
const hook = (k, after) => {
  if (!GL || typeof GL[k] !== 'function') return;
  const real = GL[k];
  GL[k] = function (...a) {
    const r = real.apply(this, a);
    try { after.call(this, a, r); } catch (e) {}
    return r;
  };
};
hook('createShader', function (a, r) { if (r) kindOf.set(r, a[0]); });
hook('shaderSource', function (a) { srcOf.set(a[0], String(a[1])); });
hook('attachShader', function (a) {
  const l = attached.get(a[0]) || [];
  l.push(a[1]);
  attached.set(a[0], l);
});
hook('activeTexture', function (a) { unit = a[0] - this.TEXTURE0; });
hook('bindTexture', function (a) {
  const b = boundTex.get(unit) || {};
  b[a[0] === this.TEXTURE_CUBE_MAP ? 'cube' : 'tex'] = a[1];
  boundTex.set(unit, b);
});
hook('pixelStorei', function (a) {
  if (a[0] === this.UNPACK_FLIP_Y_WEBGL) flipY = !!a[1];
});
// The texture a target names on the active unit, and its face: a cube's
// faces 0-5 (+x -x +y -y +z -z), -1 the cube as a whole.
const FACE0 = 0x8515;
const texHere = (gl, target) => {
  const b = boundTex.get(unit) || {};
  if (target === gl.TEXTURE_2D) return b.tex ? {tex: b.tex, face: 0} : null;
  if (target === gl.TEXTURE_CUBE_MAP) {
    return b.cube ? {tex: b.cube, face: -1} : null;
  }
  if (target >= FACE0 && target < FACE0 + 6) {
    return b.cube ? {tex: b.cube, face: target - FACE0} : null;
  }
  return null;
};
const texOf = (tex) => {
  let t = glTex.get(tex);
  if (!t) glTex.set(tex, t = {faces: [], ver: 0});
  return t;
};
const upload = (gl, a, sub) => {
  const at = texHere(gl, a[0]);
  if (!at || at.face < 0 || a[1] !== 0) return;
  const t = texOf(at.tex);
  if (a[0] !== gl.TEXTURE_2D) t.cube = true;
  let up = null;
  if (!sub && a.length >= 9) {           // (t, l, if, w, h, b, f, ty, data)
    t.internal = a[2];
    t.w = a[3];
    t.h = a[4];
    if (!ArrayBuffer.isView(a[8])) return;   // storage alone: a target's
    up = {w: a[3], h: a[4], format: a[6], type: a[7], data: a[8]};
  } else if (!sub && a.length === 6) {   // (t, l, if, f, ty, source)
    t.internal = a[2];
    up = {source: a[5], format: a[3], type: a[4]};
  } else if (sub && a.length >= 9) {     // (t, l, x, y, w, h, f, ty, data)
    if (a[2] !== 0 || a[3] !== 0) return;
    up = {w: a[4], h: a[5], format: a[6], type: a[7],
          data: ArrayBuffer.isView(a[8]) ? a[8] : null};
  } else if (sub && a.length === 7) {    // (t, l, x, y, f, ty, source)
    if (a[2] !== 0 || a[3] !== 0) return;
    up = {source: a[6], format: a[4], type: a[5]};
  }
  if (!up) return;
  up.flip = flipY;
  t.faces[at.face] = up;
  if (at.face === 0) t.up = up;
  t.ver++;
};
hook('texImage2D', function (a) { upload(this, a, false); });
hook('texSubImage2D', function (a) { upload(this, a, true); });
hook('texStorage2D', function (a) {      // (t, levels, internal, w, h)
  const at = texHere(this, a[0]);
  if (!at) return;
  const t = texOf(at.tex);
  t.cube = a[0] === this.TEXTURE_CUBE_MAP;
  t.internal = a[2];
  t.w = a[3];
  t.h = a[4];
});
hook('texParameteri', function (a) {
  const at = texHere(this, a[0]);
  const tex = at && at.tex;
  if (!tex) return;
  const t = texOf(tex);
  t.p = t.p || {};
  t.p[a[1]] = a[2];
});

// What a program draws INTO a texture (a render target: a reflection, a
// mirror, a cube camera's six faces, a ping-pong simulation's state): its
// draws counted, so a shader sampling it reads it back as it is then.
const fbTex = new WeakMap();      // WebGLFramebuffer -> its colour texture
let drawFb = null, ours = false;
hook('bindFramebuffer', function (a) {
  if (ours) return;
  if (a[0] === this.FRAMEBUFFER || a[0] === this.DRAW_FRAMEBUFFER) {
    drawFb = a[1];
  }
});
hook('framebufferTexture2D', function (a) {
  if (ours || a[1] !== this.COLOR_ATTACHMENT0) return;
  if (a[0] === this.READ_FRAMEBUFFER || !drawFb) return;
  if (a[3]) fbTex.set(drawFb, a[3]);
  else fbTex.delete(drawFb);
});
const drawnInto = function () {
  if (ours || !drawFb) return;
  const tex = fbTex.get(drawFb);
  if (!tex) return;
  const t = texOf(tex);
  t.rt = true;
  t.drawn = (t.drawn || 0) + 1;
};
for (const k of ['clear', 'drawArrays', 'drawElements',
                 'drawArraysInstanced', 'drawElementsInstanced',
                 'drawRangeElements', 'blitFramebuffer']) {
  hook(k, drawnInto);
}
const keepUbo = (gl, buf, bytes, at) => {
  if (!buf) return;
  let d = uboData.get(buf);
  if (typeof bytes === 'number') {
    uboData.set(buf, new Uint8Array(bytes));
    return;
  }
  const src = ArrayBuffer.isView(bytes)
      ? new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength)
      : bytes instanceof ArrayBuffer ? new Uint8Array(bytes) : null;
  if (!src) return;
  if (at === undefined) {
    uboData.set(buf, src.slice());
    return;
  }
  if (!d || d.length < at + src.length) {
    const n = new Uint8Array(at + src.length);
    if (d) n.set(d);
    d = n;
    uboData.set(buf, d);
  }
  d.set(src, at);
};
hook('bindBuffer', function (a) {
  if (a[0] === this.UNIFORM_BUFFER) uboBound = a[1];
});
hook('bindBufferBase', function (a) {
  if (a[0] !== this.UNIFORM_BUFFER) return;
  uboBound = a[2];
  uboAt[a[1]] = {buffer: a[2], offset: 0};
});
hook('bindBufferRange', function (a) {
  if (a[0] !== this.UNIFORM_BUFFER) return;
  uboBound = a[2];
  uboAt[a[1]] = {buffer: a[2], offset: a[3]};
});
hook('bufferData', function (a) {
  if (a[0] === this.UNIFORM_BUFFER) keepUbo(this, uboBound, a[1]);
});
hook('bufferSubData', function (a) {
  if (a[0] !== this.UNIFORM_BUFFER) return;
  let src = a[2];
  if (ArrayBuffer.isView(src) && a.length > 3) {
    const per = src.BYTES_PER_ELEMENT || 1;
    const from = (a[3] || 0) * per;
    const len = a.length > 4 && a[4] ? a[4] * per : src.byteLength - from;
    src = new Uint8Array(src.buffer, src.byteOffset + from, len);
  }
  keepUbo(this, uboBound, src, a[1]);
});

// WebGL's uniform types: components, columns, kind.
const T = {
  0x1406: [1, 1, 'f'], 0x8B50: [2, 1, 'f'], 0x8B51: [3, 1, 'f'],
  0x8B52: [4, 1, 'f'], 0x1404: [1, 1, 'i'], 0x8B53: [2, 1, 'i'],
  0x8B54: [3, 1, 'i'], 0x8B55: [4, 1, 'i'], 0x8B56: [1, 1, 'b'],
  0x8B57: [2, 1, 'b'], 0x8B58: [3, 1, 'b'], 0x8B59: [4, 1, 'b'],
  0x1405: [1, 1, 'u'], 0x8DC6: [2, 1, 'u'], 0x8DC7: [3, 1, 'u'],
  0x8DC8: [4, 1, 'u'], 0x8B5A: [2, 2, 'f'], 0x8B5B: [3, 3, 'f'],
  0x8B5C: [4, 4, 'f'], 0x8B65: [3, 2, 'f'], 0x8B66: [4, 2, 'f'],
  0x8B67: [2, 3, 'f'], 0x8B68: [4, 3, 'f'], 0x8B69: [2, 4, 'f'],
  0x8B6A: [3, 4, 'f'],
};
const SAMPLER = {0x8B5E: '2d', 0x8B60: 'cube', 0x8B5F: '3d',
                 0x8DC1: '2darray', 0x8B62: '2d', 0x8DCA: '2d',
                 0x8DD2: '2d', 0x8DCF: '2d'};
const flat = (v) => {
  if (v == null) return null;
  if (typeof v === 'number') return [v];
  if (typeof v === 'boolean') return [v ? 1 : 0];
  return Array.from(v, (x) => (typeof x === 'boolean' ? (x ? 1 : 0) : x));
};

let progN = 0;
const progs = new Map();          // WebGLProgram -> its record
const progList = [];
const glProgram = (gl, prog) => {
  let r = progs.get(prog);
  if (r) return r;
  let vertex = '', fragment = '';
  for (const sh of attached.get(prog) || []) {
    const src = srcOf.get(sh) || '';
    if (kindOf.get(sh) === gl.VERTEX_SHADER) vertex = src;
    else fragment = src;
  }
  r = {id: 'p' + (progN++), vertex, fragment, loose: [], blocks: [],
       roles: {}, seen: {}};
  const n = gl.getProgramParameter(prog, gl.ACTIVE_UNIFORMS) || 0;
  const idx = Array.from({length: n}, (_, i) => i);
  const block = n ? gl.getActiveUniforms(prog, idx, gl.UNIFORM_BLOCK_INDEX)
                  : [];
  const off = n ? gl.getActiveUniforms(prog, idx, gl.UNIFORM_OFFSET) : [];
  const ast = n ? gl.getActiveUniforms(prog, idx, gl.UNIFORM_ARRAY_STRIDE)
                : [];
  const mst = n ? gl.getActiveUniforms(prog, idx, gl.UNIFORM_MATRIX_STRIDE)
                : [];
  const nb = gl.getProgramParameter(prog, gl.ACTIVE_UNIFORM_BLOCKS) || 0;
  for (let b = 0; b < nb; b++) {
    r.blocks.push({name: gl.getActiveUniformBlockName(prog, b), index: b,
                   members: []});
  }
  for (let i = 0; i < n; i++) {
    const info = gl.getActiveUniform(prog, i);
    if (!info) continue;
    let name = info.name.replace(/\[0\]$/, '');
    if (block[i] >= 0 && r.blocks[block[i]]) {
      const bl = r.blocks[block[i]];
      if (name.startsWith(bl.name + '.')) name = name.slice(bl.name.length + 1);
      bl.members.push({name, type: info.type, size: info.size,
                       offset: off[i], array_stride: ast[i],
                       matrix_stride: mst[i]});
      continue;
    }
    const locs = [];
    if (info.size > 1 && /\[0\]$/.test(info.name)) {
      for (let k = 0; k < info.size; k++) {
        locs.push(gl.getUniformLocation(prog, `${name}[${k}]`));
      }
    } else {
      locs.push(gl.getUniformLocation(prog, info.name));
    }
    r.loose.push({name, type: info.type, size: info.size, locs,
                  sampler: SAMPLER[info.type] || null});
  }
  progs.set(prog, r);
  progList.push(r);
  return r;
};

// A block member's value out of its buffer's bytes.
const fromBlock = (dv, base, m) => {
  const t = T[m.type];
  if (!t) return null;
  const [rows, cols, kind] = t;
  const out = [];
  const count = Math.max(1, m.size);
  for (let e = 0; e < count; e++) {
    for (let c = 0; c < cols; c++) {
      for (let k = 0; k < rows; k++) {
        const at = base + m.offset + e * (m.array_stride || 0) +
                   c * (m.matrix_stride || 16) + k * 4;
        if (at + 4 > dv.byteLength) return null;
        out.push(kind === 'f' ? dv.getFloat32(at, true)
               : kind === 'u' ? dv.getUint32(at, true)
               : dv.getInt32(at, true));
      }
    }
  }
  return out;
};

// What a role's value is at this draw, three.js's frame.
const m4 = new THREE.Matrix4(), n3 = new THREE.Matrix3();
const ROLES = ['modelView', 'projection', 'model', 'view', 'normal',
               'modelNormal', 'cameraPosition', 'viewInverse',
               'projectionInverse'];
const n3m = new THREE.Matrix3();
const roleValues = (object, camera) => {
  m4.multiplyMatrices(camera.matrixWorldInverse, object.matrixWorld);
  n3.getNormalMatrix(m4);
  const e = camera.matrixWorld.elements;
  return {modelView: Array.from(m4.elements),
          projection: Array.from(camera.projectionMatrix.elements),
          model: Array.from(object.matrixWorld.elements),
          view: Array.from(camera.matrixWorldInverse.elements),
          normal: Array.from(n3.elements),
          modelNormal: Array.from(n3m.getNormalMatrix(object.matrixWorld)
                                      .elements),
          cameraPosition: [e[12], e[13], e[14]],
          viewInverse: Array.from(e),
          projectionInverse: Array.from(camera.projectionMatrixInverse
                                            .elements)};
};
const same = (a, b) => {
  if (!a || !b || a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) {
    if (Math.abs(a[i] - b[i]) > 1e-4 * Math.max(1, Math.abs(b[i]))) {
      return false;
    }
  }
  return true;
};
// A uniform's roles: those its value has matched at every draw.
const NO_ROLE = new Set(['bindMatrix', 'bindMatrixInverse']);
const noteRoles = (r, name, v, rv) => {
  const now = NO_ROLE.has(name) ? []
      : ROLES.filter((k) => same(v, rv[k]));
  const was = r.seen[name];
  r.seen[name] = was === undefined ? now : was.filter((k) => now.includes(k));
};

// A texture a shader samples, as it is at this draw: an id a VERSION (an
// upload, or a render target's draws since it was read), its pixels made
// then -- a picture uploaded a PNG; data, a cube's faces, what was drawn
// into it raw (rgba8, rgba16f, rgba32f) -- and a version the same as the
// one before it the same id.
let texGN = 0;
const SRGB8_A8 = 0x8C43;
const FLOATS = new Set([0x881A /* RGBA16F */, 0x8814 /* RGBA32F */,
                        0x8C3A /* R11F_G11F_B10F */, 0x881B, 0x8815,
                        0x822D, 0x822E, 0x822F, 0x8230, 0x8D62]);
const sameBytes = (a, b) => {
  if (!a || !b || a.byteLength !== b.byteLength) return false;
  const x = new Uint8Array(a), y = new Uint8Array(b);
  for (let i = 0; i < x.length; i++) if (x[i] !== y[i]) return false;
  return true;
};
const toHalf = (() => {
  const f = new Float32Array(1), u = new Uint32Array(f.buffer);
  return (v) => {
    f[0] = v;
    const x = u[0], sgn = (x >>> 16) & 0x8000;
    let e = ((x >>> 23) & 0xff) - 127 + 15, m = x & 0x7fffff;
    if (e >= 31) return sgn | (((x >>> 23) & 0xff) === 0xff && m ? 0x7e00
                                                                : 0x7c00);
    if (e <= 0) {
      if (e < -10) return sgn;
      m = (m | 0x800000) >> (1 - e);
      return sgn | ((m + 0x1000) >> 13);
    }
    return sgn | (e << 10) | ((m + 0x1000) >> 13);
  };
})();
let readFb = null;
const readBack = (gl, tex, t) => {
  const w = t.w, h = t.h, faces = t.cube ? 6 : 1;
  if (!w || !h || w * h > 4096 * 4096) return null;
  const float = FLOATS.has(t.internal);
  const prevDraw = gl.getParameter(gl.DRAW_FRAMEBUFFER_BINDING);
  const prevRead = gl.getParameter(gl.READ_FRAMEBUFFER_BINDING);
  const n = w * h * 4;
  const out = float ? new Uint16Array(n * faces) : new Uint8Array(n * faces);
  const tmp = float ? new Float32Array(n) : null;
  ours = true;
  try {
    readFb = readFb || gl.createFramebuffer();
    gl.bindFramebuffer(gl.FRAMEBUFFER, readFb);
    for (let f = 0; f < faces; f++) {
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0,
                              t.cube ? FACE0 + f : gl.TEXTURE_2D, tex, 0);
      if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !==
          gl.FRAMEBUFFER_COMPLETE) {
        return null;
      }
      if (float) {
        gl.readPixels(0, 0, w, h, gl.RGBA, gl.FLOAT, tmp);
        for (let i = 0; i < n; i++) out[f * n + i] = toHalf(tmp[i]);
      } else {
        gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE,
                      out.subarray(f * n, (f + 1) * n));
      }
    }
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0,
                            gl.TEXTURE_2D, null, 0);
  } finally {
    gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, prevDraw);
    gl.bindFramebuffer(gl.READ_FRAMEBUFFER, prevRead);
    ours = false;
  }
  return {format: float ? 'rgba16f' : 'rgba8', width: w, height: h, faces,
          srgb: !float && t.internal === SRGB8_A8, bytes: out.buffer};
};
// An upload's pixels as RGBA, WebGL's rows (flipped where it went in so):
// 8-bit, half or full floats as it was given them; a picture's drawn.
const CHANNELS = {0x1908: 'rgba', 0x1907: 'rgb', 0x8227: 'rg', 0x1903: 'r',
                  0x8D99: 'rgba', 0x8D98: 'rgb', 0x8228: 'rg', 0x8D94: 'r',
                  0x1909: 'l', 0x190A: 'la', 0x1906: 'a'};
const rawFace = (up) => {
  let w, h, src, kind, ch;
  if (up.source) {
    const img = up.source;
    w = img.width || img.videoWidth || 0;
    h = img.height || img.videoHeight || 0;
    if (!w || !h) return null;
    const cv = canvasOf(w, h), g = cv.getContext('2d');
    try {
      if (img instanceof ImageData) g.putImageData(img, 0, 0);
      else g.drawImage(img, 0, 0, w, h);
      src = g.getImageData(0, 0, w, h).data;
    } catch (e) { return null; }
    kind = 'rgba8';
    ch = 'rgba';
  } else if (up.data) {
    w = up.w;
    h = up.h;
    src = up.data;
    ch = CHANNELS[up.format] || 'rgba';
    kind = up.type === 0x140B ? 'rgba16f' : up.type === 0x1406 ? 'rgba32f'
         : up.type === 0x1401 ? 'rgba8' : null;
    if (!kind) return null;
  } else {
    return null;
  }
  const k = ch.length, n = w * h;
  if (!w || !h || src.length < n * k) return null;
  const T = kind === 'rgba8' ? Uint8Array : kind === 'rgba16f' ? Uint16Array
          : Float32Array;
  const one = kind === 'rgba8' ? 255 : kind === 'rgba16f' ? 0x3C00 : 1;
  const out = new T(n * 4);
  for (let y = 0; y < h; y++) {
    const sy = up.flip ? h - 1 - y : y;
    for (let x = 0; x < w; x++) {
      const i = sy * w + x, o = (y * w + x) * 4;
      const c = (j) => src[i * k + j];
      let r = 0, g = 0, b = 0, a = one;
      if (ch === 'rgba' || ch === 'rgb') {
        r = c(0); g = c(1); b = c(2);
        if (ch === 'rgba') a = c(3);
      } else if (ch === 'rg') { r = c(0); g = c(1); }
      else if (ch === 'r') { r = c(0); }
      else if (ch === 'l') { r = g = b = c(0); }
      else if (ch === 'la') { r = g = b = c(0); a = c(1); }
      else if (ch === 'a') { a = c(0); }
      out[o] = r; out[o + 1] = g; out[o + 2] = b; out[o + 3] = a;
    }
  }
  return {kind, w, h, out};
};
const fromUploads = (t) => {
  if (!t.cube) {
    const up = t.faces[0];
    if (!up) return null;
    if (up.source) {
      const png = glPicture(up);
      return png ? {format: 'png', width: 0, height: 0, faces: 1,
                    srgb: t.internal === SRGB8_A8, bytes: png} : null;
    }
    const f = rawFace(up);
    return f ? {format: f.kind, width: f.w, height: f.h, faces: 1,
                srgb: f.kind === 'rgba8' && t.internal === SRGB8_A8,
                bytes: f.out.buffer} : null;
  }
  const fs = [];
  for (let i = 0; i < 6; i++) {
    const f = t.faces[i] && rawFace(t.faces[i]);
    if (!f) return null;
    if (fs.length && (f.kind !== fs[0].kind || f.w !== fs[0].w ||
                      f.h !== fs[0].h)) {
      return null;
    }
    fs.push(f);
  }
  const per = fs[0].out.byteLength;
  const all = new Uint8Array(per * 6);
  fs.forEach((f, i) => all.set(new Uint8Array(f.out.buffer), i * per));
  return {format: fs[0].kind, width: fs[0].w, height: fs[0].h, faces: 6,
          srgb: fs[0].kind === 'rgba8' && t.internal === SRGB8_A8,
          bytes: all.buffer};
};
const glTexId = (gl, tex) => {
  const t = glTex.get(tex);
  if (!t) return null;
  const stamp = t.rt ? 'd' + (t.drawn || 0) : 'v' + t.ver;
  if (t.kept && t.kept.stamp === stamp) return t.kept.id;
  let made = null;
  try { made = t.rt ? readBack(gl, tex, t) : fromUploads(t); }
  catch (e) { made = null; }
  if (!made) return t.kept ? t.kept.id : null;
  if (t.kept && t.kept.id && sameBytes(t.kept.bytes, made.bytes)) {
    t.kept.stamp = stamp;
    return t.kept.id;
  }
  const id = 'gt' + (texGN++);
  const file = id + (made.format === 'png' ? '.png' : '.bin');
  const P = t.p || {};
  texList.push({id, file, matrix: [1, 0, 0, 0, 1, 0, 0, 0, 1],
                flip_y: false, gl: true,
                wrap: [P[0x2802] || 0x2901, P[0x2803] || 0x2901],
                filter: [P[0x2801] || 0x2601, P[0x2800] || 0x2601],
                format: made.format, width: made.width,
                height: made.height, faces: made.faces, srgb: made.srgb});
  const bytes = made.bytes;
  files.set(file, () => bytes);
  t.kept = {stamp, id, bytes};
  return id;
};

const samples = [];               // this frame's shaded draws
const drew = (gl, object, material, camera, linear = false) => {
  if (!object || !material || !camera || !shadedObject(object)) return;
  const prog = gl.getParameter(gl.CURRENT_PROGRAM);
  if (!prog) return;
  const r = glProgram(gl, prog);
  if (linear) r.linear = true;
  // The pixels it was drawn at (a point's size is in them).
  if (!r.height) r.height = gl.getParameter(gl.VIEWPORT)[3] || 0;
  const rv = roleValues(object, camera);
  const values = {}, textures = {};
  for (const u of r.loose) {
    if (u.sampler) {
      const un = gl.getUniform(prog, u.locs[0]);
      const b = boundTex.get(un) || {};
      const tex = u.sampler === 'cube' ? b.cube
                : u.sampler === '2d' ? b.tex : null;
      const id = tex ? glTexId(gl, tex) : null;
      if (id) textures[u.name] = id;
      continue;
    }
    let v = [];
    for (const l of u.locs) {
      const x = flat(l ? gl.getUniform(prog, l) : null);
      if (!x) { v = null; break; }
      v.push(...x);
    }
    if (!v) continue;
    values[u.name] = v;
    noteRoles(r, u.name, v, rv);
  }
  for (const bl of r.blocks) {
    const binding = gl.getActiveUniformBlockParameter(
        prog, bl.index, gl.UNIFORM_BLOCK_BINDING);
    const at = uboAt[binding];
    const d = at && uboData.get(at.buffer);
    if (!d) continue;
    const dv = new DataView(d.buffer, d.byteOffset, d.byteLength);
    for (const m of bl.members) {
      const v = fromBlock(dv, at.offset || 0, m);
      if (!v) continue;
      values[m.name] = v;
      noteRoles(r, m.name, v, rv);
    }
  }
  samples.push({scene: renderOf && renderOf.scene, object, material,
                program: r.id, values, textures});
};

// Which objects the viewport draws with their programs.
const BASE_COMPILE = THREE.Material.prototype.onBeforeCompile;
const NODE_KEYS = ['positionNode', 'colorNode', 'fragmentNode',
                   'vertexNode', 'outputNode', 'normalNode', 'emissiveNode',
                   'opacityNode', 'geometryNode', 'depthNode', 'maskNode',
                   'alphaTestNode', 'metalnessNode', 'roughnessNode'];
const shadedMaterial = (m) => !!m && m.isMaterial && (
    m.isShaderMaterial || m.isRawShaderMaterial ||
    (m.isNodeMaterial && NODE_KEYS.some((k) => m[k])) ||
    (typeof m.onBeforeCompile === 'function' &&
     m.onBeforeCompile !== BASE_COMPILE) ||
    !!(m.userData && m.userData.valtzMetal));
const materialsOf = (o) => Array.isArray(o.material) ? o.material
                                                     : [o.material];
const shadedObject = (o) => !!o && o.geometry && o.geometry.attributes &&
    o.geometry.attributes.position &&
    (o.isPoints || o.isLine || o.isLineSegments ||
     (o.isMesh && materialsOf(o).some(shadedMaterial)));

// A shaded object's attributes raw -- every one of its geometry's, its
// instances' -- and its indices: s<n>.bin, float32 each, then the
// indices as uint32.
let streamN = 0;
const streams = new Map();        // geometry (or instanced object) -> id
const streamList = [];
const comp = (a, i, k) => typeof a.getComponent === 'function'
    ? a.getComponent(i, k)
    : [a.getX, a.getY, a.getZ, a.getW][k].call(a, i);
const streamId = (o) => {
  const g = o.geometry;
  const key = o.isInstancedMesh ? o : g;
  let id = streams.get(key);
  if (id) return id;
  id = 's' + (streamN++);
  streams.set(key, id);
  const list = [];
  for (const [name, a] of Object.entries(g.attributes)) {
    list.push({name, a, instanced: !!a.isInstancedBufferAttribute});
  }
  if (o.isInstancedMesh) {
    list.push({name: 'instanceMatrix', a: o.instanceMatrix,
               instanced: true});
    if (o.instanceColor) {
      list.push({name: 'instanceColor', a: o.instanceColor,
                 instanced: true});
    }
  }
  const attrs = [];
  let floats = 0;
  for (const l of list) {
    const n = l.a.count, k = l.a.itemSize;
    attrs.push({name: l.name, size: k, count: n, instanced: l.instanced,
                offset: floats * 4});
    floats += n * k;
  }
  const ni = g.index ? g.index.count : 0;
  const instances = o.isInstancedMesh ? o.count
      : g.isInstancedBufferGeometry
          ? (Number.isFinite(g.instanceCount) ? g.instanceCount : 0) : 0;
  const file = id + '.bin';
  streamList.push({id, file, attributes: attrs, indices: ni,
                   index_offset: floats * 4, instances,
                   draw_range: [g.drawRange.start,
                                Number.isFinite(g.drawRange.count)
                                    ? g.drawRange.count : -1],
                   groups: (g.groups || []).map(
                       (r) => [r.start, r.count, r.materialIndex || 0])});
  files.set(file, () => {
    const buf = new ArrayBuffer(floats * 4 + ni * 4);
    const f = new Float32Array(buf, 0, floats);
    let at = 0;
    for (const l of list) {
      const a = l.a, n = a.count, k = a.itemSize;
      if (!a.isInterleavedBufferAttribute && a.array && !a.normalized &&
          a.array instanceof Float32Array && a.array.length >= n * k) {
        f.set(a.array.subarray(0, n * k), at);
        at += n * k;
        continue;
      }
      for (let i = 0; i < n; i++) {
        for (let c = 0; c < k; c++) f[at++] = comp(a, i, c);
      }
    }
    if (ni) {
      const ix = new Uint32Array(buf, floats * 4, ni);
      for (let i = 0; i < ni; i++) ix[i] = g.index.getX(i);
    }
    return buf;
  });
  return id;
};

// A shaded draw's values, kept where they change: per object, per
// material, per name, [[frame, ...values]].
const shading = {};
const tooMany = {objects: 0};
const keepSample = (frame, s) => {
  const oid = idOf(s.object);
  const mid = matId(s.material);
  let o = shading[oid];
  if (!o) {
    if (Object.keys(shading).length >= 4000) { tooMany.objects++; return; }
    o = shading[oid] = {};
  }
  let x = o[mid];
  if (!x) x = o[mid] = {program: s.program, u: {}, t: {}, last: {}};
  x.program = s.program;
  for (const [k, v] of Object.entries(s.values)) {
    const text = v.join(',');
    if (x.last[k] === text) continue;
    x.last[k] = text;
    (x.u[k] = x.u[k] || []).push([frame, ...v]);
  }
  for (const [k, id] of Object.entries(s.textures)) {
    const key = '#' + k;
    if (x.last[key] === id) continue;
    x.last[key] = id;
    (x.t[k] = x.t[k] || []).push([frame, id]);
  }
};

// The frame's scene: the one named, else the largest rendered (a
// composer's full-screen passes are small), seen through its last
// camera; none rendered, the frame before's.
const size = (o) => { let n = 0; o.traverse(() => { n++; }); return n; };
const take = () => {
  if (picked) {
    current = {scene: picked.scene,
               camera: picked.camera || (current && current.camera)};
  } else if (calls.length) {
    let best = null, most = -1;
    const sizes = new Map();
    const shown = calls.filter((c) => !c.offscreen);
    for (const c of shown.length ? shown : calls) {
      if (!sizes.has(c.scene)) sizes.set(c.scene, size(c.scene));
      const n = sizes.get(c.scene);
      if (n > most || (n === most && c.scene === best.scene)) {
        most = n;
        best = c;
      }
    }
    current = best;
  }
  calls = [];
  return current;
};

let next = 0;
const ids = new WeakMap();
const idOf = (o) => {
  let id = ids.get(o);
  if (!id) { id = 'o' + (next++); ids.set(o, id); }
  return id;
};
const objects = [];
const known = new Map();      // id -> {m, v}
const tracks = {};
const left = {};
let geoN = 0, matN = 0, texN = 0, instN = 0;
const geos = new Map(), mats = new Map(), texs = new Map();
const geoList = [], matList = [], texList = [], instList = [];
let cameraId = '';
const files = new Map();      // name -> () => ArrayBuffer
const made = new Map();       // name -> its bytes, once asked

const rgb = (c) => c ? [c.r, c.g, c.b] : null;
const plain = (v) => {
  if (v == null) return null;
  if (typeof v === 'number' || typeof v === 'boolean' ||
      typeof v === 'string') return v;
  if (v.isColor) return [v.r, v.g, v.b];
  if (v.isVector2) return [v.x, v.y];
  if (v.isVector3) return [v.x, v.y, v.z];
  if (v.isVector4 || v.isQuaternion) return [v.x, v.y, v.z, v.w];
  if (v.isMatrix3 || v.isMatrix4) return Array.from(v.elements);
  if (Array.isArray(v)) return v.map(plain);
  return null;
};

const texId = (t) => {
  if (!t || !t.isTexture) return null;
  let id = texs.get(t);
  if (id) return id;
  id = 't' + (texN++);
  texs.set(t, id);
  t.updateMatrix();
  const file = id + '.png';
  texList.push({id, file, matrix: Array.from(t.matrix.elements),
                flip_y: !!t.flipY});
  files.set(file, () => picture(t));
  return id;
};

const matId = (m) => {
  if (!m || !m.isMaterial) return '';
  let id = mats.get(m);
  if (id) return id;
  id = 'm' + (matN++);
  mats.set(m, id);
  const ei = m.emissiveIntensity != null ? m.emissiveIntensity : 1;
  const x = {id, name: m.name || '', type: m.type,
             color: rgb(m.color), opacity: m.opacity,
             metalness: m.metalness, roughness: m.roughness,
             emissive: m.emissive ? [m.emissive.r * ei, m.emissive.g * ei,
                                     m.emissive.b * ei] : null,
             shininess: m.shininess, map: texId(m.map), side: m.side,
             vertex_colors: !!m.vertexColors, flat: !!m.flatShading,
             transparent: !!m.transparent, blending: m.blending,
             depth_write: m.depthWrite !== false,
             depth_test: m.depthTest !== false};
  if (m.userData && m.userData.valtzMetal) {
    const u = {};
    for (const [k, v] of Object.entries(m.uniforms || {})) {
      const val = v && v.value;
      if (val && val.isTexture) { u[k] = 'texture'; continue; }
      const p = plain(val);
      if (p !== null) u[k] = p;
    }
    x.metal = {vertex: m.userData.valtzMetal.vertex,
               fragment: m.userData.valtzMetal.fragment, uniforms: u};
  }
  if (m.isShaderMaterial) {
    const u = {};
    for (const [k, v] of Object.entries(m.uniforms || {})) {
      const p = plain(v && v.value);
      if (p !== null) u[k] = p;
      if (!x.color && v && v.value && v.value.isColor &&
          /colou?r|diffuse/i.test(k)) x.color = rgb(v.value);
    }
    x.program = {language: 'glsl', vertex: m.vertexShader || '',
                 fragment: m.fragmentShader || '', uniforms: u};
  }
  matList.push(x);
  return id;
};

const geoId = (g) => {
  let id = geos.get(g);
  if (id) return id;
  id = 'g' + (geoN++);
  geos.set(g, id);
  const a = g.attributes;
  const pos = a.position;
  const col = a.color ? (a.color.itemSize >= 4 ? 4 : 3) : 0;
  const params = {};
  for (const [k, v] of Object.entries(g.parameters || {})) {
    if (typeof v === 'number' || typeof v === 'boolean') params[k] = v;
  }
  const file = id + '.bin';
  geoList.push({id, type: g.type, file, vertices: pos.count,
                indices: g.index ? g.index.count : 0, normals: !!a.normal,
                uvs: !!a.uv, colors: col,
                groups: (g.groups || []).map(
                    (r) => [r.start, r.count, r.materialIndex || 0]),
                parameters: params});
  files.set(file, () => {
    const n = pos.count;
    const per = 3 + (a.normal ? 3 : 0) + (a.uv ? 2 : 0) + col;
    const ni = g.index ? g.index.count : 0;
    const buf = new ArrayBuffer(n * per * 4 + ni * 4);
    const f = new Float32Array(buf, 0, n * per);
    let at = 0;
    const put = (attr, k) => {
      for (let i = 0; i < n; i++) {
        f[at++] = attr.getX(i);
        if (k > 1) f[at++] = attr.getY(i);
        if (k > 2) f[at++] = attr.getZ(i);
        if (k > 3) f[at++] = attr.itemSize > 3 ? attr.getW(i) : 1;
      }
    };
    put(pos, 3);
    if (a.normal) put(a.normal, 3);
    if (a.uv) put(a.uv, 2);
    if (col) put(a.color, col);
    if (ni) {
      const ix = new Uint32Array(buf, n * per * 4, ni);
      for (let i = 0; i < ni; i++) ix[i] = g.index.getX(i);
    }
    return buf;
  });
  return id;
};

const LEFT = {Sprite: 'sprites'};
const describe = (o, id, parent, first) => {
  const d = {id, name: o.name || '', parent, type: o.type || 'Object3D',
             kind: 'group', first};
  if (shadedObject(o)) {
    shaded = true;
    d.kind = 'shaded';
    d.shaded = {stream: streamId(o), materials: materialsOf(o).map(matId),
                mode: o.isPoints ? 'points'
                    : o.isLineSegments ? 'lines'
                    : o.isLineLoop ? 'line_loop'
                    : o.isLine ? 'line_strip' : 'triangles'};
    return d;
  }
  if (o.isMesh && o.geometry && o.geometry.attributes &&
      o.geometry.attributes.position) {
    d.kind = 'mesh';
    const ms = Array.isArray(o.material) ? o.material : [o.material];
    const g = o.geometry;
    d.mesh = {geometry: geoId(g), materials: ms.map(matId),
              skinned: !!o.isSkinnedMesh,
              morph: !!(g.morphAttributes &&
                        Object.keys(g.morphAttributes).length),
              instances: null};
    if (o.isInstancedMesh) {
      const file = 'i' + (instN++) + '.bin';
      const colors = !!o.instanceColor;
      d.mesh.instances = {file, count: o.count, colors};
      files.set(file, () => {
        const n = o.count;
        const buf = new ArrayBuffer(n * (16 + (colors ? 3 : 0)) * 4);
        new Float32Array(buf, 0, n * 16).set(
            o.instanceMatrix.array.subarray(0, n * 16));
        if (colors) {
          new Float32Array(buf, n * 64, n * 3).set(
              o.instanceColor.array.subarray(0, n * 3));
        }
        return buf;
      });
    }
  } else if (o.isCamera) {
    d.kind = 'camera';
    d.camera = {ortho: !!o.isOrthographicCamera, fov: o.fov, zoom: o.zoom,
                near: o.near, far: o.far, top: o.top, bottom: o.bottom};
  } else if (o.isLight) {
    const type = o.isDirectionalLight ? 'directional'
               : o.isSpotLight ? 'spot' : o.isPointLight ? 'point'
               : o.isAmbientLight ? 'ambient'
               : o.isHemisphereLight ? 'hemisphere'
               : o.isRectAreaLight ? 'rectarea' : 'other';
    d.light = {type, color: rgb(o.color), intensity: o.intensity,
               angle: o.angle, penumbra: o.penumbra};
    if (!['directional', 'spot', 'point'].includes(type)) {
      d.kind = 'left';
      left[o.type] = (left[o.type] || 0) + 1;
    } else {
      d.kind = 'light';
    }
  } else if (LEFT[o.type] || o.isPoints || o.isLine || o.isSprite) {
    // (a Points or Line without positions, a sprite)
    d.kind = 'left';
    left[o.type] = (left[o.type] || 0) + 1;
  }
  return d;
};

const up = new THREE.Vector3(0, 1, 0);
const at = new THREE.Vector3(), to = new THREE.Vector3();
const aim = new THREE.Matrix4();
// A directional or spot light aimed at its target: its -Z toward it.
const worldOf = (o) => {
  if ((o.isDirectionalLight || o.isSpotLight) && o.target) {
    o.target.updateMatrixWorld();
    at.setFromMatrixPosition(o.matrixWorld);
    to.setFromMatrixPosition(o.target.matrixWorld);
    if (at.distanceToSquared(to) > 1e-12) {
      aim.lookAt(at, to, up);
      aim.setPosition(at);
      return aim.elements;
    }
  }
  return o.matrixWorld.elements;
};
const text = (m) => Array.prototype.map.call(m, (v) => v.toPrecision(9))
                         .join(',');

W.__valtz_scene_capture = (frame) => {
  const c = take();
  if (!c) return false;
  const {scene, camera} = c;
  scene.updateMatrixWorld(true);
  if (camera) camera.updateMatrixWorld(true);
  const here = new Set();
  const visit = (o, parent, shown) => {
    const id = idOf(o);
    if (here.has(id)) return;
    here.add(id);
    let k = known.get(id);
    if (!k) {
      const d = describe(o, id, parent, frame);
      objects.push(d);
      k = {m: '', v: -1, left: d.kind === 'left'};
      known.set(id, k);
      tracks[id] = {m: [], v: frame > 0 ? [[0, 0]] : []};
    }
    const v = shown && o.visible ? 1 : 0;
    if (!k.left) {
      const m = worldOf(o);
      const t = text(m);
      if (t !== k.m) {
        k.m = t;
        tracks[id].m.push([frame, ...m]);
      }
      if (v !== k.v) {
        k.v = v;
        tracks[id].v.push([frame, v]);
      }
    }
    for (const ch of o.children) visit(ch, id, v === 1);
  };
  for (const ch of scene.children) visit(ch, '', scene.visible !== false);
  if (camera) {
    let r = camera;
    while (r.parent) r = r.parent;
    if (r !== scene) visit(camera, '', true);
    cameraId = idOf(camera);
  }
  // Its shaded draws this frame, of this scene.
  for (const smp of samples) {
    if ((!smp.scene || smp.scene === scene) && ids.has(smp.object) &&
        here.has(ids.get(smp.object))) {
      keepSample(frame, smp);
    }
  }
  samples.length = 0;
  // Gone from the scene: hidden from here on.
  for (const [id, k] of known) {
    if (!here.has(id) && !k.left && k.v !== 0) {
      k.v = 0;
      tracks[id].v.push([frame, 0]);
    }
  }
  W.__valtz_scene_background = scene.background;
  return true;
};

// A texture's picture as a PNG, 4096 a side at most.
const canvasOf = (w, h) => {
  const cv = document.createElement('canvas');
  cv.width = w;
  cv.height = h;
  return cv;
};
const picture = (t) => {
  const img = t.image;
  if (!img) return null;
  let w = img.width || img.videoWidth || 0;
  let h = img.height || img.videoHeight || 0;
  if (!w || !h) return null;
  const k = Math.min(1, 4096 / Math.max(w, h));
  const cw = Math.max(1, Math.round(w * k)), ch = Math.max(1, Math.round(h * k));
  let cv;
  if (img.data && (t.isDataTexture || ArrayBuffer.isView(img.data))) {
    const src = img.data;
    const n = w * h;
    const ch4 = src.length >= n * 4 ? 4 : src.length >= n * 3 ? 3
              : src.length >= n * 2 ? 2 : 1;
    const out = new ImageData(w, h);
    const fl = !(src instanceof Uint8Array || src instanceof
                 Uint8ClampedArray);
    for (let i = 0; i < n; i++) {
      for (let c = 0; c < 4; c++) {
        let x = c < ch4 ? src[i * ch4 + c]
              : c === 3 ? (fl ? 1 : 255) : src[i * ch4];
        if (ch4 === 2 && c === 3) x = src[i * 2 + 1];
        if (ch4 === 2 && c < 3) x = src[i * 2];
        out.data[i * 4 + c] = fl ? Math.round(Math.min(1, Math.max(0, x)) *
                                              255) : x;
      }
    }
    const full = canvasOf(w, h);
    full.getContext('2d').putImageData(out, 0, 0);
    cv = full;
    if (k < 1) {
      cv = canvasOf(cw, ch);
      cv.getContext('2d').drawImage(full, 0, 0, cw, ch);
    }
  } else {
    cv = canvasOf(cw, ch);
    try { cv.getContext('2d').drawImage(img, 0, 0, cw, ch); }
    catch (e) { return null; }
  }
  const url = cv.toDataURL('image/png');
  const bin = atob(url.slice(url.indexOf(',') + 1));
  const b = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) b[i] = bin.charCodeAt(i);
  return b.buffer;
};

// A texture as WebGL was given it, as a PNG -- its rows in WebGL's order
// (flipped where it was flipped as it went in), 4096 a side at most.
const half = (h) => {
  const s = (h & 0x8000) ? -1 : 1, e = (h >> 10) & 0x1f, f = h & 0x3ff;
  if (e === 0) return s * Math.pow(2, -14) * (f / 1024);
  if (e === 31) return f ? NaN : s * Infinity;
  return s * Math.pow(2, e - 15) * (1 + f / 1024);
};
const glPicture = (up) => {
  let cv;
  if (up.source) {
    const img = up.source;
    const w = img.width || img.videoWidth || 0;
    const h = img.height || img.videoHeight || 0;
    if (!w || !h) return null;
    cv = canvasOf(w, h);
    const g = cv.getContext('2d');
    try {
      if (img instanceof ImageData) g.putImageData(img, 0, 0);
      else g.drawImage(img, 0, 0, w, h);
    } catch (e) { return null; }
  } else if (up.data && up.w > 0 && up.h > 0) {
    const w = up.w, h = up.h, n = w * h;
    const ch = {0x1908: 4, 0x1907: 3, 0x8227: 2, 0x1903: 1, 0x1909: 1,
                0x190A: 2, 0x1906: 1}[up.format] || 4;
    const src = up.data;
    const read = up.type === 0x140B
        ? (i) => half(src[i])
        : (src instanceof Float32Array) ? (i) => src[i]
        : (i) => src[i] / 255;
    if (src.length < n * ch) return null;
    const out = new ImageData(w, h);
    for (let i = 0; i < n; i++) {
      const v = [0, 0, 0, 1];
      for (let c = 0; c < ch; c++) v[c] = read(i * ch + c);
      if (ch === 1) { v[1] = v[0]; v[2] = v[0]; }
      if (up.format === 0x190A) { v[3] = v[1]; v[1] = v[0]; v[2] = v[0]; }
      for (let c = 0; c < 4; c++) {
        out.data[i * 4 + c] = Math.round(Math.min(1, Math.max(0, v[c])) *
                                         255);
      }
    }
    cv = canvasOf(w, h);
    cv.getContext('2d').putImageData(out, 0, 0);
  } else {
    return null;
  }
  // WebGL's rows: the first a flipped upload's last.
  const k = Math.min(1, 4096 / Math.max(cv.width, cv.height));
  const out = canvasOf(Math.max(1, Math.round(cv.width * k)),
                       Math.max(1, Math.round(cv.height * k)));
  const g = out.getContext('2d');
  if (up.flip) {
    g.translate(0, out.height);
    g.scale(1, -1);
  }
  g.drawImage(cv, 0, 0, out.width, out.height);
  const url = out.toDataURL('image/png');
  const bin = atob(url.slice(url.indexOf(',') + 1));
  const b = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) b[i] = bin.charCodeAt(i);
  return b.buffer;
};

// A program's roles: the one each uniform's value always matched; two
// told apart by its name.
const HINT = {modelViewMatrix: 'modelView', projectionMatrix: 'projection',
              modelMatrix: 'model', viewMatrix: 'view',
              normalMatrix: 'normal', cameraPosition: 'cameraPosition',
              isOrthographic: 'orthographic',
              // TSL's own names for what it shares
              cameraViewMatrix: 'view', cameraProjectionMatrix: 'projection',
              cameraWorldMatrix: 'viewInverse', modelWorldMatrix: 'model',
              cameraProjectionMatrixInverse: 'projectionInverse',
              modelNormalMatrix: 'modelNormal'};
const rolesOf = (r) => {
  const out = {};
  for (const [name, list] of Object.entries(r.seen)) {
    if (!list.length) continue;
    out[name] = list.length === 1 ? list[0]
        : (HINT[name] && list.includes(HINT[name])) ? HINT[name] : list[0];
  }
  for (const u of r.loose) {
    if (u.name === 'isOrthographic') out[u.name] = 'orthographic';
  }
  return out;
};

W.__valtz_scene_manifest = () => {
  if (!current) return JSON.stringify({none: true});
  const notes = [];
  for (const [type, n] of Object.entries(left)) {
    const why = /Light/.test(type)
        ? "the viewport lights a scene with its sky, not an ambient light"
        : "a Valtz scene holds meshes, cameras and lights";
    notes.push(`${n} ${type}${n === 1 ? '' : 's'} left out: ${why}`);
  }
  let background = null;
  const bg = W.__valtz_scene_background;
  if (bg && bg.isColor) {
    const t = {r: 0, g: 0, b: 0};
    bg.getRGB(t, THREE.SRGBColorSpace);
    background = [t.r, t.g, t.b];
  } else if (bg) {
    notes.push('its background picture left out: a Valtz scene has a ' +
               'background colour');
  }
  if (tooMany.objects) {
    notes.push(`${tooMany.objects} shaded draws past 4000 objects left ` +
               'out');
  }
  const sh = {};
  for (const [oid, ms] of Object.entries(shading)) {
    sh[oid] = {};
    for (const [mid, x] of Object.entries(ms)) {
      sh[oid][mid] = {program: x.program, uniforms: x.u, textures: x.t};
    }
  }
  const programs = progList.map((r) => ({id: r.id, vertex: r.vertex,
                                         fragment: r.fragment,
                                         roles: rolesOf(r),
                                         linear: !!r.linear,
                                         height: r.height || 0}));
  return JSON.stringify({version: 1, frames: Math.max(1, P.frames || 0),
                         camera: cameraId, background, objects, tracks,
                         materials: matList, geometries: geoList,
                         textures: texList, streams: streamList,
                         programs, shading: sh, notes});
};

// A file's bytes, `n`-th 8 MB chunk, base64 -- "" past its end; null: no
// bytes (a texture that could not be read).
const CHUNK = 8 * 1024 * 1024;
W.__valtz_scene_chunk = (name, n) => {
  if (!made.has(name)) {
    const f = files.get(name);
    let b = null;
    try { b = f ? f() : null; } catch (e) { b = null; }
    made.set(name, b);
  }
  const b = made.get(name);
  if (!b) return null;
  const from = n * CHUNK;
  if (from >= b.byteLength) { made.delete(name); return ''; }
  const part = new Uint8Array(b, from, Math.min(CHUNK, b.byteLength - from));
  let s = '';
  for (let i = 0; i < part.length; i += 0x8000) {
    s += String.fromCharCode.apply(null, part.subarray(i, i + 0x8000));
  }
  return btoa(s);
};
)JS";

}  // namespace valtz::procedural

#endif
