// wasm_drag_cdp_drive.mjs — 无头 Edge + CDP 驱动 `aurora_verify_wasm_drag`，
// 以浏览器原生 `DragEvent` + `DataTransfer` 验 WASM 拖放桥的四态、载荷与要约接线。
//
// 前置：cmake --build build-wasm --target aurora_verify_wasm_drag
// 运行（从仓库根）：node tools/verify/wasm_drag_cdp_drive.mjs
// 退出码：0 全绿 / 1 有 FAIL / 2 环境不可用。逐条 `RES|pass|id|detail`。
// 环境变量：AURORA_WASM_BUILD / AURORA_EDGE / AURORA_WD_PORT / AURORA_WD_DBG_PORT。

import {spawn} from 'node:child_process';
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';

const ROOT = path.resolve(process.env.AURORA_WASM_BUILD || 'build-wasm');
const PORT = Number(process.env.AURORA_WD_PORT || 8771);
const DBG = Number(process.env.AURORA_WD_DBG_PORT || 9343);
const PAGE = 'aurora_verify_wasm_drag.html';
const URL = `http://127.0.0.1:${PORT}/${PAGE}`;
const EDGE = process.env.AURORA_EDGE || 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe';
const MIME = {'.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm'};

let failures = 0;
const ok = (id, cond, detail = '') => {
    console.log(`RES|${cond ? 'pass' : 'fail'}|${id}|${String(detail).replace(/\n/g, ' ')}`);
    if (!cond) failures++;
};

if (!fs.existsSync(path.join(ROOT, PAGE))) {
    console.log(`ENV|探针产物缺失：${path.join(ROOT, PAGE)}（先构建 aurora_verify_wasm_drag）`);
    process.exit(2);
}

const server = http.createServer((req, res) => {
    if (req.url.startsWith('/favicon.ico')) {
        res.writeHead(204);
        res.end();
        return;
    }
    const f = path.join(ROOT, decodeURIComponent(req.url.split('?')[0]));
    fs.readFile(f, (err, buf) => {
        if (err) {
            res.writeHead(404);
            res.end('nf');
            return;
        }
        res.writeHead(200, {'content-type': MIME[path.extname(f)] || 'application/octet-stream'});
        res.end(buf);
    });
});
await new Promise(r => server.listen(PORT, '127.0.0.1', r));

const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'ar-wd-edge-'));
const browser = spawn(EDGE, [
    '--headless=new', `--remote-debugging-port=${DBG}`, `--user-data-dir=${profile}`,
    '--no-first-run', '--no-default-browser-check', '--disable-gpu', '--window-size=800,600', URL,
], {stdio: 'ignore'});
browser.on('error', e => {
    console.log('ENV|浏览器启动失败 —', String(e).slice(0, 200));
    process.exit(2);
});

const pageErrors = [];
async function json(p) {
    for (let i = 0; i < 120; ++i) {
        try {
            const r = await fetch(`http://127.0.0.1:${DBG}${p}`);
            if (r.ok) return await r.json();
        } catch { /* 端口未就绪 */ }
        await new Promise(r => setTimeout(r, 250));
    }
    throw new Error('CDP 未就绪');
}
class Cdp {
    constructor(url) {
        this.url = url;
        this.id = 0;
        this.pending = new Map();
    }
    async connect() {
        this.ws = new WebSocket(this.url);
        this.ws.addEventListener('message', e => {
            const m = JSON.parse(e.data);
            if (m.id && this.pending.has(m.id)) {
                this.pending.get(m.id)(m);
                this.pending.delete(m.id);
            }
            if (m.method === 'Log.entryAdded' && m.params.entry.level === 'error') {
                pageErrors.push(m.params.entry.text.slice(0, 160));
            }
            if (m.method === 'Runtime.exceptionThrown') {
                pageErrors.push(JSON.stringify(m.params.exceptionDetails).slice(0, 200));
            }
        });
        await new Promise(r => this.ws.addEventListener('open', r));
    }
    send(method, params = {}, session) {
        const id = ++this.id;
        const msg = {id, method, params};
        if (session) msg.sessionId = session;
        return new Promise(res => {
            this.pending.set(id, res);
            this.ws.send(JSON.stringify(msg));
        });
    }
    async wait(method, params, session) {
        const r = await this.send(method, params, session);
        if (r.error) throw new Error(`${method}: ${JSON.stringify(r.error)}`);
        return r.result;
    }
}
let cdp = null;
let sessionId = null;
try {
    const info = await json('/json/version');
    const list = await json('/json/list');
    const page = list.find(p => p.type === 'page' && p.url.includes(PAGE));
    if (!page) throw new Error(`未找到探针页面（${PAGE}）`);
    cdp = new Cdp(info.webSocketDebuggerUrl);
    await cdp.connect();
    ({sessionId} = await cdp.wait('Target.attachToTarget', {targetId: page.id, flatten: true}));
} catch (e) {
    console.log('ENV|环境不可用 —', String(e).slice(0, 300));
    browser.kill();
    server.close();
    process.exit(2);
}
const R = (method, params = {}) => cdp.wait(method, params, sessionId);
await R('Runtime.enable');
await R('Page.enable');
await R('Log.enable');
const evaluate = async expr => {
    const r = await R('Runtime.evaluate', {expression: expr, returnByValue: true, awaitPromise: true});
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result ? r.result.value : undefined;
};
const sleep = ms => new Promise(r => setTimeout(r, ms));

// 等首帧递要约（on_frame 里 begin_system_drag）
let offer = false;
for (let i = 0; i < 60; ++i) {
    const trace = await evaluate('globalThis.__auroraDragTrace || []');
    offer = (trace || []).includes('offer=ok');
    if (offer) break;
    await sleep(100);
}
ok('offer-registered', offer, 'begin_system_drag on first frame');

// 四态 + 文本：dragenter/dragover 的 dropEffect 由目标 accept 写定。
// 合成 DragEvent 的 DataTransfer 在 headless 里不保留 dropEffect 赋值，桥因此另记
// `effect=<phase>:<name>` 到页面 trace；断言这条折算结果，而不是读回 DOM 属性。
await evaluate(`(() => {
    const c = document.getElementById('aurora-canvas');
    const r = c.getBoundingClientRect();
    const x = r.left + 120, y = r.top + 120;
    const dt = new DataTransfer();
    dt.setData('text/plain', 'hello-drag');
    dt.effectAllowed = 'copy';
    const fire = (type) => {
        const ev = new DragEvent(type, {bubbles: true, cancelable: true, clientX: x, clientY: y, dataTransfer: dt});
        c.dispatchEvent(ev);
    };
    fire('dragenter');
    fire('dragover');
    fire('drop');
    fire('dragleave');
    return true;
})()`);

await sleep(150);
const afterText = await evaluate('globalThis.__auroraDragTrace || []');
ok('enter-accepts-copy', afterText.includes('effect=0:copy'), afterText.filter(s => s.startsWith('effect=0:')).join(' / '));
ok('dragover-accepts-copy', afterText.includes('effect=1:copy'), afterText.filter(s => s.startsWith('effect=1:')).join(' / '));
ok('enter-and-over-dispatched', afterText.some(s => s.startsWith('phase=0 ')) && afterText.some(s => s.startsWith('phase=1 ')),
   afterText.slice(-4).join(' / '));
ok('drop-text-delivered', afterText.some(s => s.startsWith('phase=3 ') && s.includes('formats=text/plain') && s.includes('text=hello-drag')),
   afterText.filter(s => s.startsWith('phase=3')).slice(-1)[0] || 'none');
ok('leave-dispatched', afterText.some(s => s.startsWith('phase=2 ')), 'phase=2 present');

// 文件：按 File.type 作 MIME 暴露字节；files() 恒空
const fileFlow = await evaluate(`(() => {
    const c = document.getElementById('aurora-canvas');
    const r = c.getBoundingClientRect();
    const dt = new DataTransfer();
    dt.items.add(new File([new Uint8Array([1, 2, 3, 4])], 'x.bin', {type: 'application/octet-stream'}));
    dt.effectAllowed = 'copy';
    c.dispatchEvent(new DragEvent('drop', {bubbles: true, cancelable: true,
        clientX: r.left + 120, clientY: r.top + 120, dataTransfer: dt}));
    return true;
})()`);
ok('file-drop-injected', fileFlow === true, 'synthetic File drop');
await sleep(300);
const afterFile = await evaluate('globalThis.__auroraDragTrace || []');
const fileLine = afterFile.filter(s => s.startsWith('phase=3')).slice(-1)[0] || '';
ok('file-bytes-by-mime', fileLine.includes('filebytes=4'), fileLine);
ok('files-empty-on-wasm', fileLine.includes('files=0'), fileLine);

// 拖出：dragstart 同步写 dataTransfer，dragend 结算终态
const dragOut = await evaluate(`(() => {
    const c = document.getElementById('aurora-canvas');
    const dt = new DataTransfer();
    c.dispatchEvent(new DragEvent('dragstart', {bubbles: true, cancelable: true, dataTransfer: dt}));
    const text = dt.getData('text/plain');
    dt.dropEffect = 'copy';
    c.dispatchEvent(new DragEvent('dragend', {bubbles: true, cancelable: true, dataTransfer: dt}));
    return {text};
})()`);
ok('dragstart-writes-offer', dragOut.text === 'from-aurora', JSON.stringify(dragOut));
await sleep(200);
const afterOut = await evaluate('globalThis.__auroraDragTrace || []');
ok('dragend-settles-session', afterOut.some(s => s.startsWith('end=')), afterOut.filter(s => s.startsWith('end=')).slice(-1)[0] || 'none');
ok('no-page-errors', pageErrors.length === 0, pageErrors.slice(0, 3).join(' / '));

browser.kill();
server.close();
console.log(`RESULT|${failures === 0 ? 'PASS' : 'FAIL'}|${failures}`);
process.exit(failures === 0 ? 0 : 1);
