'use strict';
const { spawn } = require('node:child_process');
const path = require('node:path');
const fs = require('node:fs');

/** 与常驻 Python ONNX worker 通信（JSON 行协议），模型只加载一次。 */
class VisionService {
  constructor(root) {
    this.root = root;
    this.script = path.join(root, 'src', 'main', 'vision.py');
    this.child = null;
    this.buf = '';
    this.seq = 0;
    this.pending = new Map();
    this.capSeq = 0;
  }

  _ensure() {
    if (this.child && !this.child.killed) return;
    this.child = spawn(process.env.PYTHON || 'python', [this.script], {
      cwd: this.root,
      stdio: ['pipe', 'pipe', 'pipe'],
      windowsHide: true,
    });
    this.buf = '';
    this.child.stdout.setEncoding('utf8');
    this.child.stdout.on('data', (chunk) => {
      this.buf += chunk;
      let i;
      while ((i = this.buf.indexOf('\n')) >= 0) {
        const line = this.buf.slice(0, i).trim();
        this.buf = this.buf.slice(i + 1);
        if (!line) continue;
        let msg;
        try { msg = JSON.parse(line); } catch { continue; }
        const p = this.pending.get(msg.id);
        if (p) {
          this.pending.delete(msg.id);
          clearTimeout(p.timer);
          p.resolve(msg);
        }
      }
    });
    this.child.stderr.setEncoding('utf8');
    this.child.stderr.on('data', (d) => {
      if (process.env.ARAMLAB_VISION_DEBUG) process.stderr.write(d);
    });
    this.child.on('exit', () => {
      for (const p of this.pending.values()) {
        clearTimeout(p.timer);
        p.resolve({ ok: false, error: '视觉识别进程已退出' });
      }
      this.pending.clear();
      this.child = null;
    });
  }

  request(cmd, payload = {}, timeoutMs = 90000) {
    this._ensure();
    const id = ++this.seq;
    return new Promise((resolve) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        resolve({ ok: false, error: '识别超时' });
      }, timeoutMs);
      this.pending.set(id, { resolve, timer });
      this.child.stdin.write(JSON.stringify({ cmd, id, ...payload }) + '\n');
    });
  }

  status() {
    return { ready: !!this.child, models: 3, backend: 'ONNX Runtime CPU' };
  }

  analyzeImage(imagePath, confThresh = 0.25) {
    return this.request('analyze', { imagePath, confThresh });
  }

  analyzeBase64(imageBase64, confThresh = 0.25) {
    return this.request('analyze', { imageBase64, confThresh });
  }

  /** 使用 PIL.ImageGrab 截取屏幕（可选区域/窗口），返回临时 PNG 路径。 */
  _capture(region = null, windowTitle = '', hwnd = null) {
    const out = path.join(this.root, `.capture-${process.pid}-${++this.capSeq}.png`);
    const helper = path.join(this.root, 'src', 'main', 'capture.py');
    const args = [helper, out];
    if (region) args.push(String(region.x || 0), String(region.y || 0), String(region.w || 0), String(region.h || 0));
    if (hwnd) args.push('--hwnd', String(hwnd));
    else if (windowTitle) args.push('--title', windowTitle);
    const capture = spawn(process.env.PYTHON || 'python', args, { cwd: this.root, windowsHide: true });
    let err = '';
    capture.stderr.setEncoding('utf8');
    capture.stderr.on('data', d => { err += d; });
    return new Promise((resolve) => {
      capture.on('exit', (code) => {
        if (code !== 0 || !fs.existsSync(out)) {
          return resolve(null);
        }
        resolve({ path: out, error: err.trim() || '' });
      });
    });
  }

  /** 抓屏并识别海克斯三选一卡牌。 */
  async captureAndAnalyze(region = null, confThresh = 0.25, windowTitle = '', hwnd = null) {
    const shot = await this._capture(region, windowTitle, hwnd);
    if (!shot) return { ok: false, error: '截屏失败' };
    try { return await this.analyzeImage(shot.path, confThresh); }
    finally { try { fs.unlinkSync(shot.path); } catch {} }
  }

  /** 抓屏并用 PP-OCR 识别候选英雄名。 */
  async captureAndDetectHeroes(region = null, windowTitle = '', hwnd = null) {
    const shot = await this._capture(region, windowTitle, hwnd);
    if (!shot) return { ok: false, heroes: [] };
    try { return await this.request('heroes', { imagePath: shot.path }); }
    finally { try { fs.unlinkSync(shot.path); } catch {} }
  }

  /** 只抓屏返回临时 PNG 路径，供一次抓屏复用多次推理；用完必须调用 releaseFrame。 */
  captureFrame(region = null, windowTitle = '', hwnd = null) {
    return this._capture(region, windowTitle, hwnd);
  }

  releaseFrame(shot) {
    if (shot?.path) { try { fs.unlinkSync(shot.path); } catch {} }
  }

  analyzeHeroesFile(imagePath) {
    return this.request('heroes', { imagePath });
  }

  dispose() {
    if (this.child) {
      try { this.child.kill(); } catch {}
      this.child = null;
    }
  }
}

module.exports = { VisionService };
