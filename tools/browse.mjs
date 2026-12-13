#!/usr/bin/env node
// Headless Brave driver: open a URL, stream console output to a log file, take screenshots at given times.
// Usage: node tools/browse.mjs <url> <outdir> <t1,t2,...seconds> [port=9333]
// Needs: tools/serve.sh running. Screenshots: <outdir>/shot_<t>s.png, console: <outdir>/console.log
import fs from 'fs';
import { spawn } from 'child_process';
const [,, url, outdir, times = '10', port = '9333'] = process.argv;
fs.mkdirSync(outdir, { recursive: true });
// PROFILE=<dir> keeps the browser profile (IndexedDB saves) between runs
const prof = process.env.PROFILE ? (fs.mkdirSync(process.env.PROFILE, { recursive: true }), process.env.PROFILE) : fs.mkdtempSync('/tmp/brave-prof-');
const brave = spawn('/Applications/Brave Browser.app/Contents/MacOS/Brave Browser',
  ['--headless=new', `--remote-debugging-port=${port}`, `--user-data-dir=${prof}`, '--use-angle=swiftshader',
   '--enable-unsafe-swiftshader', '--no-first-run', '--autoplay-policy=no-user-gesture-required',
   '--window-size=800,700', 'about:blank'], { stdio: 'ignore' });
const sleep = ms => new Promise(r => setTimeout(r, ms));
let tabs;
for (let i = 0; i < 40; i++) { try { tabs = await (await fetch(`http://127.0.0.1:${port}/json/new?${url}`, { method: 'PUT' })).json(); break; } catch { await sleep(250); } }
const ws = new WebSocket(tabs.webSocketDebuggerUrl);
await new Promise(r => ws.onopen = r);
let id = 0; const pend = {}; let scN = 0;
const log = fs.createWriteStream(`${outdir}/console.log`);
const t0 = Date.now();
ws.onmessage = e => {
  const m = JSON.parse(e.data);
  if (m.id && pend[m.id]) pend[m.id](m.result);
  else if (m.method === 'Runtime.consoleAPICalled')
    log.write(`[${((Date.now() - t0) / 1000).toFixed(1)}] ${m.params.type}: ${m.params.args.map(a => a.value ?? a.description ?? '').join(' ')}\n`);
  else if (m.method === 'Page.screencastFrame' && process.env.SCREENCAST) {
    // SCREENCAST=<dir> saves every composited frame the browser produces (what the user sees) as <dir>/<n>_<ms>.jpg
    fs.writeFileSync(`${process.env.SCREENCAST}/${String(scN++).padStart(6, '0')}_${Math.round(m.params.metadata.timestamp * 1000)}.jpg`, Buffer.from(m.params.data, 'base64'));
    send('Page.screencastFrameAck', { sessionId: m.params.sessionId });
  }
  else if (m.method === 'Debugger.paused') {
    log.write(`[${((Date.now() - t0) / 1000).toFixed(1)}] PAUSED STACK:\n` + m.params.callFrames.map(f => `    ${f.functionName || '?'} ${f.url.split('/').pop()}:${f.location.lineNumber}`).join('\n') + '\n');
    send('Debugger.resume');
  }
  else if (m.method === 'Runtime.exceptionThrown')
    log.write(`[${((Date.now() - t0) / 1000).toFixed(1)}] EXCEPTION: ${JSON.stringify(m.params.exceptionDetails.exception?.description ?? m.params.exceptionDetails.text)}\n`);
};
const send = (method, params = {}) => new Promise(r => { pend[++id] = r; ws.send(JSON.stringify({ id, method, params })); setTimeout(() => r(undefined), 15000); });
await send('Emulation.setFocusEmulationEnabled', { enabled: true });
if (process.env.SCREENCAST) fs.mkdirSync(process.env.SCREENCAST, { recursive: true });
await send('Runtime.enable'); await send('Page.enable'); await send('Debugger.enable');
if (process.env.SCREENCAST) await send('Page.startScreencast', { format: 'jpeg', quality: 90, everyNthFrame: 1 });
const pauses = (process.env.PAUSE_AT || '').split(',').filter(Boolean).map(Number);
for (const t of pauses) setTimeout(() => send('Debugger.pause'), t * 1000);
// KEYS="t:Key[:holdMs],..." presses (default 250 ms hold) at t seconds, e.g. KEYS=6:Enter,9:c  (Enter=Start, c=Cross, arrows=dpad)
if (process.env.KEYS) setTimeout(async () => { for (const type of ['mousePressed','mouseReleased']) await send('Input.dispatchMouseEvent', { type, x: 400, y: 200, button: 'left', clickCount: 1 }); }, 3000);
const KEYMAP = { Enter: [13, 'Enter', 'Enter'], ArrowUp: [38, 'ArrowUp', 'ArrowUp'], ArrowDown: [40, 'ArrowDown', 'ArrowDown'],
  ArrowLeft: [37, 'ArrowLeft', 'ArrowLeft'], ArrowRight: [39, 'ArrowRight', 'ArrowRight'], c: [67, 'KeyC', 'c'], x: [88, 'KeyX', 'x'], v: [86, 'KeyV', 'v'], z: [90, 'KeyZ', 'z'], Space: [32, 'Space', ' '] };
for (const k of (process.env.KEYS || '').split(',').filter(Boolean)) {
  const [t, name, hold = '250'] = k.split(':'); const [vk, code, key] = KEYMAP[name] || [0, name, name];
  const ev = type => send('Input.dispatchKeyEvent', { type, windowsVirtualKeyCode: vk, code, key, text: type === 'keyDown' && key.length === 1 ? key : undefined });
  setTimeout(async () => { await ev('keyDown'); await sleep(Number(hold)); await ev('keyUp'); }, Number(t) * 1000);
}
// EVAL="t:js;t:js" runs JS in the page at t seconds (e.g. 30:Module.dbgCmd=1 goes down one dungeon level)
for (const e of (process.env.EVAL || '').split(';').filter(Boolean)) { const i = e.indexOf(':'); setTimeout(() => send('Runtime.evaluate', { expression: e.slice(i + 1) }), Number(e.slice(0, i)) * 1000); }
for (const t of times.split(',').map(Number)) {
  const wait = t * 1000 - (Date.now() - t0);
  if (wait > 0) await sleep(wait);
  const r = await send('Page.captureScreenshot', { format: 'png' });
  if (r) fs.writeFileSync(`${outdir}/shot_${t}s.png`, Buffer.from(r.data, 'base64')); else log.write('SCREENSHOT TIMEOUT (page busy)\n');
  console.log('shot', t);
}
log.end(); brave.kill(); if (!process.env.PROFILE) fs.rmSync(prof, { recursive: true, force: true });
process.exit(0);
