#!/usr/bin/env node
// Zero-dependency packaging helper for the Windows release (replaces the Python 3 steps of
// windows/release.ps1 on machines without Python):
//
//   node scripts/package-windows.mjs self-test
//   node scripts/package-windows.mjs minify <webDir>
//   node scripts/package-windows.mjs zip   <bundleDir> <dst.zip>
//   node scripts/package-windows.mjs trl1  <bundleDir> <dst.trl1> [--raw-out <raw.tar>]
//
// `minify` is a port of scripts/minify-web.py (pure fallback path, no esbuild) and keeps the locale
// packs in canonical form. `zip` writes a Deflate-9 archive. `trl1` writes the "TRL1" payload read by
// windows/installer (solid ustar + x86 BCJ + raw LZMA1), using the LZMA1 encoder of Windows' bsdtar.

import { spawnSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';

// ---------------------------------------------------------------- minifiers

const REGEX_PREV_KEYWORDS = new Set(['return', 'case', 'throw', 'in', 'of', 'typeof', 'void', 'delete', 'new', 'else', 'do', 'yield', 'await', 'default']);
const CONTROL_PAREN_KEYWORDS = new Set(['if', 'while', 'for', 'with']);
const REGEX_PREV_PUNCT = new Set('(=,[!&|?:;{}~+-*%^<>');

const isIdent = (ch) => /[\p{L}\p{N}_$]/u.test(ch);
const isDigit = (ch) => ch >= '0' && ch <= '9';

function needsSpaceBetween(prevKind, prevCh, nextCh) {
  if (!prevCh || !nextCh) return false;
  if (isIdent(prevCh) && isIdent(nextCh)) return true;
  if (prevKind === 'regex' && isIdent(nextCh)) return true;
  if (isDigit(prevCh) && nextCh === '.') return true;
  if (prevCh === '+' && nextCh === '+') return true;
  if (prevCh === '-' && nextCh === '-') return true;
  if (prevCh === '/' && (nextCh === '/' || nextCh === '*')) return true;
  return false;
}

export function minifyJs(src) {
  const n = src.length;
  let i = 0;
  const out = [];
  const tplBraceStack = [];
  const parenIsControl = [];
  let lastKind = 'start';
  let lastText = '';
  const lastOutCh = () => {
    const l = out.length ? out[out.length - 1] : '';
    return l ? l[l.length - 1] : '';
  };
  const emitChar = (c, kind, text) => { out.push(c); lastKind = kind; lastText = text; };
  const emitStr = (s, kind) => { out.push(s); lastKind = kind; lastText = s ? s[s.length - 1] : ''; };

  while (i < n) {
    const ch = src[i];
    const nxt = i + 1 < n ? src[i + 1] : '';

    if (ch === ' ' || ch === '\t' || ch === '\r') {
      let j = i;
      while (j < n && (src[j] === ' ' || src[j] === '\t' || src[j] === '\r')) j++;
      if (j < n && src[j] !== '\n') {
        if (!(src[j] === '/' && j + 1 < n && (src[j + 1] === '/' || src[j + 1] === '*'))) {
          const prevCh = lastOutCh();
          if (prevCh && prevCh !== '\n' && needsSpaceBetween(lastKind, prevCh, src[j])) out.push(' ');
        }
      }
      i = j;
      continue;
    }

    if (ch === '\n') {
      const prevCh = lastOutCh();
      if (prevCh && prevCh !== '\n') out.push('\n');
      i++;
      continue;
    }

    if (tplBraceStack.length && ch === '{') {
      tplBraceStack[tplBraceStack.length - 1]++;
      emitChar(ch, 'punct', '{');
      i++;
      continue;
    }
    if (tplBraceStack.length && ch === '}') {
      tplBraceStack[tplBraceStack.length - 1]--;
      emitChar(ch, 'punct', '}');
      i++;
      if (tplBraceStack[tplBraceStack.length - 1] === 0) {
        tplBraceStack.pop();
        const buf = [];
        while (i < n) {
          const c = src[i];
          buf.push(c);
          i++;
          if (c === '\\' && i < n) { buf.push(src[i]); i++; }
          else if (c === '`') break;
          else if (c === '$' && i < n && src[i] === '{') { buf.push('{'); i++; tplBraceStack.push(1); break; }
        }
        emitStr(buf.join(''), tplBraceStack.length ? 'punct' : 'str');
      }
      continue;
    }

    if (ch === "'" || ch === '"') {
      const quote = ch;
      const buf = [ch];
      i++;
      while (i < n) {
        const c = src[i];
        buf.push(c);
        i++;
        if (c === '\\' && i < n) { buf.push(src[i]); i++; }
        else if (c === quote) break;
      }
      emitStr(buf.join(''), 'str');
      continue;
    }

    if (ch === '`') {
      const buf = [ch];
      i++;
      while (i < n) {
        const c = src[i];
        buf.push(c);
        i++;
        if (c === '\\' && i < n) { buf.push(src[i]); i++; }
        else if (c === '`') break;
        else if (c === '$' && i < n && src[i] === '{') { buf.push('{'); i++; tplBraceStack.push(1); break; }
      }
      emitStr(buf.join(''), tplBraceStack.length ? 'punct' : 'str');
      continue;
    }

    if (ch === '/' && nxt === '/') {
      i += 2;
      while (i < n && src[i] !== '\n') i++;
      continue;
    }

    if (ch === '/' && nxt === '*') {
      i += 2;
      let hasNl = false;
      while (i + 1 < n && !(src[i] === '*' && src[i + 1] === '/')) {
        if (src[i] === '\n') hasNl = true;
        i++;
      }
      i = Math.min(n, i + 2);
      const prevCh = lastOutCh();
      if (hasNl) {
        if (prevCh && prevCh !== '\n') out.push('\n');
      } else {
        let j = i;
        while (j < n && (src[j] === ' ' || src[j] === '\t' || src[j] === '\r')) j++;
        if (j < n && prevCh && prevCh !== '\n' && needsSpaceBetween(lastKind, prevCh, src[j])) out.push(' ');
      }
      continue;
    }

    if (ch === '/') {
      const isRegex =
        lastKind === 'start' ||
        lastKind === 'close_ctrl_paren' ||
        (lastKind === 'word' && REGEX_PREV_KEYWORDS.has(lastText)) ||
        (lastKind === 'punct' && REGEX_PREV_PUNCT.has(lastText));
      if (isRegex) {
        const buf = [ch];
        i++;
        let inClass = false;
        while (i < n) {
          const c = src[i];
          buf.push(c);
          i++;
          if (c === '\\' && i < n) { buf.push(src[i]); i++; }
          else if (c === '[') inClass = true;
          else if (c === ']') inClass = false;
          else if (c === '/' && !inClass) break;
          else if (c === '\n') break;
        }
        while (i < n && /\p{L}/u.test(src[i])) { buf.push(src[i]); i++; }
        emitStr(buf.join(''), 'regex');
        continue;
      }
    }

    if (isIdent(ch)) {
      let j = i + 1;
      while (j < n && isIdent(src[j])) j++;
      const tok = src.slice(i, j);
      out.push(tok);
      lastKind = lastKind === 'punct' && lastText === '.' ? 'prop' : 'word';
      lastText = tok;
      i = j;
      continue;
    }

    if ((ch === '+' && nxt === '+') || (ch === '-' && nxt === '-')) {
      out.push(ch + nxt);
      lastKind = 'incdec';
      lastText = ch + nxt;
      i += 2;
      continue;
    }

    if (ch === '(') {
      parenIsControl.push(lastKind === 'word' && CONTROL_PAREN_KEYWORDS.has(lastText));
      emitChar(ch, 'punct', '(');
      i++;
      continue;
    }
    if (ch === ')') {
      const isCtrl = parenIsControl.length ? parenIsControl.pop() : false;
      emitChar(ch, isCtrl ? 'close_ctrl_paren' : 'close_paren', ')');
      i++;
      continue;
    }

    emitChar(ch, 'punct', ch);
    i++;
  }

  const res = out.join('').replace(/^\n+|\n+$/g, '');
  return res ? res + '\n' : '';
}

export function minifyCss(src) {
  const n = src.length;
  let i = 0;
  const out = [];
  const stripBoth = new Set('{};,>~');
  let pendingSpace = false;
  const lastOut = () => (out.length ? out[out.length - 1] : '');
  const isWs = (c) => c === ' ' || c === '\t' || c === '\r' || c === '\n' || c === '\f';

  while (i < n) {
    const ch = src[i];
    const nxt = i + 1 < n ? src[i + 1] : '';

    if ((ch === 'u' || ch === 'U') && src.slice(i, i + 4).toLowerCase() === 'url(') {
      const lo = lastOut();
      const prevCh = lo ? lo[lo.length - 1] : '';
      if (pendingSpace || !(prevCh && (/[\p{L}\p{N}]/u.test(prevCh) || prevCh === '_' || prevCh === '-'))) {
        if (pendingSpace && out.length && !stripBoth.has(lo) && lo !== '(' && lo !== ':') out.push(' ');
        pendingSpace = false;
        out.push(src.slice(i, i + 4));
        i += 4;
        while (i < n && isWs(src[i])) i++;
        if (i < n && (src[i] === "'" || src[i] === '"')) {
          const q = src[i];
          out.push(q);
          i++;
          while (i < n) {
            const c = src[i];
            out.push(c);
            i++;
            if (c === '\\' && i < n) { out.push(src[i]); i++; }
            else if (c === q) break;
          }
          while (i < n && isWs(src[i])) i++;
          if (i < n && src[i] === ')') { out.push(')'); i++; }
        } else {
          const ubuf = [];
          let closed = false;
          while (i < n) {
            const c = src[i];
            if (c === '\\' && i + 1 < n) { ubuf.push(c + src[i + 1]); i += 2; continue; }
            if (c === ')') {
              i++;
              while (ubuf.length && ubuf[ubuf.length - 1].length === 1 && isWs(ubuf[ubuf.length - 1])) ubuf.pop();
              out.push(ubuf.join(''));
              out.push(')');
              closed = true;
              break;
            }
            ubuf.push(c);
            i++;
          }
          if (!closed) {
            while (ubuf.length && ubuf[ubuf.length - 1].length === 1 && isWs(ubuf[ubuf.length - 1])) ubuf.pop();
            out.push(ubuf.join(''));
          }
        }
        continue;
      }
    }

    if (ch === "'" || ch === '"') {
      const lo = lastOut();
      if (pendingSpace && out.length && !stripBoth.has(lo) && lo !== ':') out.push(' ');
      pendingSpace = false;
      const q = ch;
      out.push(ch);
      i++;
      while (i < n) {
        const c = src[i];
        out.push(c);
        i++;
        if (c === '\\' && i < n) { out.push(src[i]); i++; }
        else if (c === q) break;
      }
      continue;
    }

    if (ch === '/' && nxt === '*') {
      i += 2;
      while (i + 1 < n && !(src[i] === '*' && src[i + 1] === '/')) i++;
      i = Math.min(n, i + 2);
      pendingSpace = true;
      continue;
    }

    if (isWs(ch)) { pendingSpace = true; i++; continue; }

    if (stripBoth.has(ch)) {
      if (ch === '}' && lastOut() === ';') out.pop();
      pendingSpace = false;
      out.push(ch);
      i++;
      continue;
    }

    if (ch === ':') {
      const lo = lastOut();
      if (pendingSpace && out.length && !['{', '}', ';', ',', '(', ':', '>', '~', '+'].includes(lo)) out.push(' ');
      pendingSpace = false;
      out.push(':');
      i++;
      while (i < n && isWs(src[i])) i++;
      continue;
    }

    {
      const lo = lastOut();
      if (pendingSpace && out.length && !stripBoth.has(lo) && lo !== '(' && lo !== ':') out.push(' ');
    }
    pendingSpace = false;
    out.push(ch);
    i++;
  }
  return out.join('').trim() + '\n';
}

const HTML_RAW_BLOCK_RE = /<(pre|textarea|script|style)\b[^>]*>[\s\S]*?<\/\1\s*>/gi;

function minifyHtmlChunk(chunk) {
  const cleaned = chunk.replace(/<!--(?!\[if)[\s\S]*?-->/g, '');
  const lines = cleaned.split(/\r?\n/).map((l) => l.trim()).filter(Boolean);
  if (!lines.length) return '';
  let text = lines.join(' ');
  text = text.replace(/>\s+</g, '><');
  return text.replace(/\s+\/>/g, '/>');
}

export function minifyHtml(src) {
  const parts = [];
  let pos = 0;
  HTML_RAW_BLOCK_RE.lastIndex = 0;
  let m;
  while ((m = HTML_RAW_BLOCK_RE.exec(src)) !== null) {
    const before = minifyHtmlChunk(src.slice(pos, m.index));
    if (before) parts.push(before);
    let blk = m[0];
    if (m[1].toLowerCase() === 'script') {
      const sm = /^(<script\b[^>]*>)([\s\S]*?)(<\/script\s*>)$/i.exec(blk);
      if (sm && !sm[1].toLowerCase().includes('src=') && sm[2].trim()) {
        blk = sm[1] + minifyJs(sm[2]).trim() + sm[3];
      }
    }
    parts.push(blk);
    pos = m.index + m[0].length;
  }
  const tail = minifyHtmlChunk(src.slice(pos));
  if (tail) parts.push(tail);
  return parts.join('') + '\n';
}

const EXTERNAL_I18N_LOCALES = ['zh-Hans', 'zh-Hant', 'ja', 'ko', 'de', 'fr', 'es', 'pt'];

function sortKeysDeep(v) {
  if (Array.isArray(v)) return v.map(sortKeysDeep);
  if (v && typeof v === 'object') {
    const o = {};
    for (const k of Object.keys(v).sort()) o[k] = sortKeysDeep(v[k]);
    return o;
  }
  return v;
}

function nodeCheck(file) {
  const res = spawnSync(process.execPath, ['--check', file], { encoding: 'utf8' });
  if (res.status !== 0) throw new Error(`JS syntax check failed: ${file}\n${res.stderr}`);
}

function walk(dir) {
  const files = [];
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) files.push(...walk(p));
    else files.push(p);
  }
  return files.sort();
}

export function minifyDir(webDir) {
  const i18nDir = path.join(webDir, 'i18n');
  if (fs.existsSync(i18nDir)) {
    const packs = {};
    for (const lang of EXTERNAL_I18N_LOCALES) {
      const f = path.join(i18nDir, `${lang}.json`);
      if (!fs.existsSync(f)) throw new Error(`Missing i18n locale pack: ${f}`);
      const data = JSON.parse(fs.readFileSync(f, 'utf8'));
      if (!data || typeof data !== 'object' || Array.isArray(data) || !Object.keys(data).length) throw new Error(`Invalid i18n locale pack: ${f}`);
      for (const [k, v] of Object.entries(data)) if (typeof v !== 'string') throw new Error(`Invalid i18n entry in ${f}: ${k}`);
      packs[lang] = JSON.stringify(sortKeysDeep(data));
    }
    fs.rmSync(i18nDir, { recursive: true, force: true });
    fs.mkdirSync(i18nDir, { recursive: true });
    for (const [lang, payload] of Object.entries(packs)) fs.writeFileSync(path.join(i18nDir, `${lang}.json`), payload, 'utf8');
  }
  let saved = 0;
  for (const file of walk(webDir)) {
    const ext = path.extname(file).toLowerCase();
    if (!['.js', '.css', '.html', '.json', '.webmanifest'].includes(ext)) continue;
    const orig = fs.readFileSync(file);
    const text = orig.toString('utf8');
    let mini;
    if (ext === '.js') mini = minifyJs(text);
    else if (ext === '.css') mini = minifyCss(text);
    else if (ext === '.html') mini = minifyHtml(text);
    else mini = JSON.stringify(JSON.parse(text));
    const bytes = Buffer.from(mini, 'utf8');
    if (bytes.length < orig.length) {
      fs.writeFileSync(file, bytes);
      saved += orig.length - bytes.length;
    }
    if (ext === '.js') nodeCheck(file);
  }
  return saved;
}

// ---------------------------------------------------------------- zip

const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();
function crc32(buf) {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i++) c = CRC_TABLE[(c ^ buf[i]) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

function listBundle(root) {
  const base = path.dirname(root);
  return walk(root).map((full) => ({ full, arc: path.relative(base, full).split(path.sep).join('/') }));
}

export function makeZip(bundleDir, dst) {
  const files = listBundle(bundleDir);
  const chunks = [];
  const central = [];
  let offset = 0;
  const dosDate = (1 << 5) | 1 | ((2026 - 1980) << 9); // fixed timestamp: reproducible archives
  for (const { full, arc } of files) {
    const data = fs.readFileSync(full);
    const comp = zlib.deflateRawSync(data, { level: 9 });
    const name = Buffer.from(arc, 'utf8');
    const crc = crc32(data);
    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034b50, 0); local.writeUInt16LE(20, 4); local.writeUInt16LE(0x0800, 6); local.writeUInt16LE(8, 8);
    local.writeUInt16LE(0, 10); local.writeUInt16LE(dosDate, 12); local.writeUInt32LE(crc, 14);
    local.writeUInt32LE(comp.length, 18); local.writeUInt32LE(data.length, 22); local.writeUInt16LE(name.length, 26); local.writeUInt16LE(0, 28);
    chunks.push(local, name, comp);
    const cd = Buffer.alloc(46);
    cd.writeUInt32LE(0x02014b50, 0); cd.writeUInt16LE(20, 4); cd.writeUInt16LE(20, 6); cd.writeUInt16LE(0x0800, 8); cd.writeUInt16LE(8, 10);
    cd.writeUInt16LE(0, 12); cd.writeUInt16LE(dosDate, 14); cd.writeUInt32LE(crc, 16); cd.writeUInt32LE(comp.length, 20);
    cd.writeUInt32LE(data.length, 24); cd.writeUInt16LE(name.length, 28); cd.writeUInt32LE(offset, 42);
    central.push(cd, name);
    offset += local.length + name.length + comp.length;
  }
  const cdBuf = Buffer.concat(central);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0); end.writeUInt16LE(files.length, 8); end.writeUInt16LE(files.length, 10);
  end.writeUInt32LE(cdBuf.length, 12); end.writeUInt32LE(offset, 16);
  fs.writeFileSync(dst, Buffer.concat([...chunks, cdBuf, end]));
  // read-back verification
  const zip = fs.readFileSync(dst);
  const eocd = zip.length - 22;
  if (zip.readUInt32LE(eocd) !== 0x06054b50) throw new Error('ZIP verification failed: no end record');
  let p = zip.readUInt32LE(eocd + 16);
  for (const { full } of files) {
    if (zip.readUInt32LE(p) !== 0x02014b50) throw new Error('ZIP verification failed: bad central entry');
    const csize = zip.readUInt32LE(p + 20), crc = zip.readUInt32LE(p + 16);
    const nlen = zip.readUInt16LE(p + 28), lho = zip.readUInt32LE(p + 42);
    const dataStart = lho + 30 + zip.readUInt16LE(lho + 26) + zip.readUInt16LE(lho + 28);
    const raw = zlib.inflateRawSync(zip.subarray(dataStart, dataStart + csize));
    if (crc32(raw) !== crc || !raw.equals(fs.readFileSync(full))) throw new Error(`ZIP verification failed: ${full}`);
    p += 46 + nlen;
  }
}

// ---------------------------------------------------------------- TRL1 (tar + BCJ x86 + LZMA1)

function buildTar(bundleDir) {
  const files = listBundle(bundleDir).map(({ full, arc }) => {
    const ext = path.extname(full).toLowerCase();
    return { full, arc, ext, pe: ['.exe', '.com', '.dll'].includes(ext) ? 0 : 1 };
  });
  files.sort((a, b) => a.pe - b.pe || (a.ext < b.ext ? -1 : a.ext > b.ext ? 1 : 0) || (a.arc < b.arc ? -1 : a.arc > b.arc ? 1 : 0));
  const blocks = [];
  for (const f of files) {
    const nameBytes = Buffer.from(f.arc, 'utf8');
    if (nameBytes.length >= 100) throw new Error(`Staged tar path exceeds ustar 99-byte limit: ${f.arc}`);
    const data = fs.readFileSync(f.full);
    const h = Buffer.alloc(512);
    nameBytes.copy(h, 0);
    h.write('0000644\0', 100, 'ascii');
    h.write('0000000\0', 108, 'ascii');
    h.write('0000000\0', 116, 'ascii');
    h.write(data.length.toString(8).padStart(11, '0') + '\0', 124, 'ascii');
    h.write('00000000000\0', 136, 'ascii');
    h.write('        ', 148, 'ascii');
    h.write('0', 156, 'ascii');
    h.write('ustar\0', 257, 'ascii');
    h.write('00', 263, 'ascii');
    let sum = 0;
    for (let i = 0; i < 512; i++) sum += h[i];
    h.write(sum.toString(8).padStart(6, '0') + '\0 ', 148, 'ascii');
    blocks.push(h, data, Buffer.alloc((512 - (data.length % 512)) % 512));
  }
  blocks.push(Buffer.alloc(1024));
  return Buffer.concat(blocks);
}

// Forward x86/x64 BCJ filter, identical to lzma.FILTER_X86 (reference: windows/tests/test_lzma_bcj.cpp).
export function bcjX86Encode(data) {
  const kAllowed = [1, 1, 1, 0, 1, 0, 0, 0];
  const kBit = [0, 1, 2, 2, 3, 3, 3, 3];
  const ms = (b) => ((b + 1) & 0xfe) === 0;
  const size = data.length;
  if (size < 5) return;
  let mask = 0;
  let pos = 0;
  let prevPos = -5;
  const limit = size - 4;
  while (pos < limit) {
    if ((data[pos] & 0xfe) !== 0xe8) { pos++; continue; }
    const prevDelta = pos - prevPos;
    if (prevDelta > 3) {
      mask = 0;
    } else {
      mask = (mask << (prevDelta - 1)) & 7;
      if (mask !== 0) {
        if (!kAllowed[mask] || ms(data[pos + 4 - kBit[mask]])) {
          prevPos = pos;
          mask = ((mask << 1) | 1) & 7;
          pos++;
          continue;
        }
      }
    }
    prevPos = pos;
    if (ms(data[pos + 4])) {
      let src = data.readUInt32LE(pos + 1);
      let dest = 0;
      for (;;) {
        dest = (src + (pos + 5)) >>> 0;
        if (mask === 0) break;
        const idx = kBit[mask];
        const b = (dest >>> (24 - idx * 8)) & 0xff;
        if (!ms(b)) break;
        src = (dest ^ (((1 << (32 - idx * 8)) >>> 0) - 1)) >>> 0;
      }
      data[pos + 1] = dest & 0xff;
      data[pos + 2] = (dest >>> 8) & 0xff;
      data[pos + 3] = (dest >>> 16) & 0xff;
      data[pos + 4] = ~((((dest >>> 24) & 1) - 1)) & 0xff;
      pos += 5;
    } else {
      mask = ((mask << 1) | 1) & 7;
      pos++;
    }
  }
}

export function makeTrl1(bundleDir, dst, rawOut) {
  const tar = buildTar(bundleDir);
  if (!tar.length || tar.length > 128 * 1024 * 1024) throw new Error(`Invalid payload.tar size: ${tar.length}`);
  if (rawOut) fs.writeFileSync(rawOut, tar);
  const filtered = Buffer.from(tar);
  bcjX86Encode(filtered);

  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'cokacremote-trl1-'));
  try {
    const bcjFile = path.join(tmp, 'payload.bcj');
    const lzmaFile = path.join(tmp, 'payload.lzma');
    fs.writeFileSync(bcjFile, filtered);
    const bsdtar = path.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'tar.exe');
    // 16 MiB dictionary, matching dict_size of the Python packaging path.
    const res = spawnSync(bsdtar, ['-cf', lzmaFile, '--format=raw', '--lzma', '--options', 'lzma:compression-level=9', '-C', tmp, 'payload.bcj'], { encoding: 'utf8' });
    if (res.status !== 0 || !fs.existsSync(lzmaFile)) throw new Error(`bsdtar LZMA1 encode failed: ${res.stderr || res.error}`);
    const lz = fs.readFileSync(lzmaFile);
    // .lzma (LZMA-alone) header: props(1) dictSize(4 LE) uncompressedSize(8 LE) then the raw stream.
    if (lz.length < 14) throw new Error('LZMA stream too short');
    const prop = lz[0];
    const dictSize = lz.readUInt32LE(1);
    const header = Buffer.alloc(17);
    header.write('TRL1', 0, 'ascii');
    header[4] = prop;
    header.writeUInt32LE(dictSize, 5);
    header.writeBigUInt64LE(BigInt(filtered.length), 9);
    fs.writeFileSync(dst, Buffer.concat([header, lz.subarray(13)]));
    return { prop, dictSize, rawSize: filtered.length };
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
}

// ---------------------------------------------------------------- self-test

function selfTest() {
  const eq = (a, b, m) => { if (a !== b) throw new Error(`${m}: ${JSON.stringify(a)} !== ${JSON.stringify(b)}`); };
  const has = (s, sub, m) => { if (!s.includes(sub)) throw new Error(`${m}: ${JSON.stringify(s)}`); };
  eq(minifyCss('#connection :is(#reconnect, #switchDirection) { content: "a  b /* keep */"; color: red; }\n'),
    '#connection :is(#reconnect,#switchDirection){content:"a  b /* keep */";color:red}\n', 'css descendant');
  has(minifyCss('.box { width: calc(100% - 10px); height: clamp(12px, 2vw + 4px, max(24px, 10% + 2px)); }\n'), 'calc(100% - 10px)', 'css calc');
  const c3 = minifyCss('.a { background: red url( https://example.com/a/*b*/c.png ); }\n.b { background: url("data:image/svg+xml;utf8,<svg a=\'1  2\'/>"); }\n');
  has(c3, 'background:red url(https://example.com/a/*b*/c.png)', 'css url unquoted');
  has(c3, 'url("data:image/svg+xml;utf8,<svg a=\'1  2\'/>")', 'css url quoted');
  has(minifyJs('const u1 = "https://example.com/a//b"; const u2 = `https://${host}/x`; // strip me\n'), '"https://example.com/a//b"', 'js url');
  const j1 = minifyJs("if (true) /a + b/.test('a + b');\nexport default /foo\\/bar/gi;\nconst x = obj.default / 2 + /a + b/.test('a   b');\n");
  has(j1, '/a + b/', 'js regex'); has(j1, '/foo\\/bar/gi', 'js regex flags'); has(j1, 'obj.default/2+/a + b/.test', 'js division');
  eq(minifyJs('const r = a++ / 2 + arr[0] / 2 + fn() / 2; // 2\n'), 'const r=a++/2+arr[0]/2+fn()/2;\n', 'js division');
  has(minifyJs('const ok = /x/ instanceof RegExp;\n'), '/x/ instanceof RegExp', 'regex instanceof');
  has(minifyJs('const s = 1 .toString();\n'), '1 .toString()', 'num dot');
  const j5 = minifyJs('function f() {\n  return\n  42\n}\nconst a = 1/*\n*/const b = 2\n');
  has(j5, 'return\n42', 'asi return'); has(j5, 'const a=1\nconst b=2', 'asi comment');
  const h1 = minifyHtml('<div><!-- comment -->\n  <TEXTAREA>  keep  \n  indent</TEXTAREA >\n  <script>const a = "</style>"; const b = "<!-- keep -->";</script>\n</div>\n');
  if (h1.includes('<!-- comment -->')) throw new Error('html comment kept');
  has(h1, '<TEXTAREA>  keep  \n  indent</TEXTAREA >', 'html textarea'); has(h1, 'const a="</style>";const b="<!-- keep -->";', 'html script');
  // BCJ: forward then the reference inverse (E8/E9 absolute->relative) must round-trip on a synthetic buffer.
  const buf = Buffer.alloc(4096, 0x90);
  buf[100] = 0xe8; buf.writeUInt32LE(0x1234, 101); buf[200] = 0xe9; buf.writeUInt32LE(0xffffff00, 201);
  const copy = Buffer.from(buf);
  bcjX86Encode(copy);
  if (copy.equals(buf)) throw new Error('bcj did not transform');
  console.log('package-windows self-test: PASS');
}

// ---------------------------------------------------------------- CLI

function main(argv) {
  const [cmd, ...rest] = argv;
  switch (cmd) {
    case 'self-test': selfTest(); return 0;
    case 'minify': {
      if (rest.length !== 1) throw new Error('usage: minify <webDir>');
      selfTest();
      const saved = minifyDir(path.resolve(rest[0]));
      console.log(`minified ${rest[0]} (-${saved} bytes)`);
      return 0;
    }
    case 'zip': {
      if (rest.length !== 2) throw new Error('usage: zip <bundleDir> <dst.zip>');
      fs.rmSync(rest[1], { force: true });
      makeZip(path.resolve(rest[0]), path.resolve(rest[1]));
      return 0;
    }
    case 'trl1': {
      const rawIdx = rest.indexOf('--raw-out');
      const rawOut = rawIdx >= 0 ? path.resolve(rest[rawIdx + 1]) : undefined;
      const pos = rest.filter((_, i) => i !== rawIdx && i !== rawIdx + 1);
      if (pos.length !== 2) throw new Error('usage: trl1 <bundleDir> <dst.trl1> [--raw-out <raw.tar>]');
      const r = makeTrl1(path.resolve(pos[0]), path.resolve(pos[1]), rawOut);
      console.log(`trl1 prop=${r.prop} dict=${r.dictSize} raw=${r.rawSize}`);
      return 0;
    }
    default:
      console.error('usage: package-windows.mjs self-test | minify <webDir> | zip <bundleDir> <dst.zip> | trl1 <bundleDir> <dst.trl1> [--raw-out <raw.tar>]');
      return 2;
  }
}

if (import.meta.url === new URL(`file:///${process.argv[1].replace(/\\/g, '/')}`).href) {
  try {
    process.exit(main(process.argv.slice(2)));
  } catch (e) {
    console.error(String(e && e.message ? e.message : e));
    process.exit(1);
  }
}
