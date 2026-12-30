'use strict';
const fs = require('node:fs');
const zlib = require('node:zlib');

/** 轻量只读 ZIP 读取器：仅用 Node 内置 zlib，按需读取单个条目，不解压整包。 */
class ZipReader {
  constructor(filePath) {
    this.filePath = filePath;
    this.buf = fs.readFileSync(filePath);
    this.entries = new Map();
    this._parseCentralDirectory();
  }

  _parseCentralDirectory() {
    const b = this.buf;
    let eocd = -1;
    for (let i = b.length - 22; i >= Math.max(0, b.length - 65557); i--) {
      if (b.readUInt32LE(i) === 0x06054b50) { eocd = i; break; }
    }
    if (eocd < 0) throw new Error('Invalid ZIP: EOCD not found');
    const count = b.readUInt16LE(eocd + 10);
    let off = b.readUInt32LE(eocd + 16);
    for (let i = 0; i < count; i++) {
      if (b.readUInt32LE(off) !== 0x02014b50) throw new Error('Invalid ZIP: central directory header');
      const method = b.readUInt16LE(off + 10);
      const compSize = b.readUInt32LE(off + 20);
      const uncompSize = b.readUInt32LE(off + 24);
      const nameLen = b.readUInt16LE(off + 28);
      const extraLen = b.readUInt16LE(off + 30);
      const commentLen = b.readUInt16LE(off + 32);
      const localOff = b.readUInt32LE(off + 42);
      const name = b.subarray(off + 46, off + 46 + nameLen).toString('utf8');
      this.entries.set(name, { method, compSize, uncompSize, localOff });
      off += 46 + nameLen + extraLen + commentLen;
    }
  }

  has(name) { return this.entries.has(name); }
  list() { return [...this.entries.keys()]; }

  readBuffer(name) {
    const e = this.entries.get(name);
    if (!e) return null;
    const b = this.buf;
    if (b.readUInt32LE(e.localOff) !== 0x04034b50) throw new Error('Invalid ZIP: local header');
    const nameLen = b.readUInt16LE(e.localOff + 26);
    const extraLen = b.readUInt16LE(e.localOff + 28);
    const start = e.localOff + 30 + nameLen + extraLen;
    const raw = b.subarray(start, start + e.compSize);
    if (e.method === 0) return raw;
    if (e.method === 8) return zlib.inflateRawSync(raw);
    throw new Error(`Unsupported ZIP compression method ${e.method}`);
  }

  readJson(name) {
    const buf = this.readBuffer(name);
    return buf ? JSON.parse(buf.toString('utf8')) : null;
  }
}

module.exports = { ZipReader };
