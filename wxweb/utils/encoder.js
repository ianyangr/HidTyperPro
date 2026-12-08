let gbkTable = null;
try {
  gbkTable = require('./gbk.js'); // 可选离线 GBK 映射表（存在即自动启用）
} catch (e) {
  gbkTable = null;
}

function hasGbkTable() {
  return !!gbkTable;
}

function encodeWithContext(raw, mode, prevHex) {
  let out = '';

  for (const ch of raw) {
    const cp = ch.codePointAt(0);
    if (ch === '\\') {
      out += '\\\\';
      prevHex = false;
    } else if (cp > 127) {
      if (mode === 'word') {
        const hex = cp.toString(16).toUpperCase().padStart(4, '0');
        out += (prevHex ? '\\U{' : '\\u{') + hex + '}';
      } else if (mode === 'win') {
        const code = gbkTable ? gbkTable.encode(ch) : 0;
        if (code) out += '\\g{' + code + '}';
        if (code) prevHex = false;
      }
      if (mode === 'word') prevHex = false;
    } else if (cp >= 32 && cp < 127 || ch === '\t' || ch === '\n' || ch === '\r') {
      out += ch;
      prevHex = /^[0-9a-fA-F]$/.test(ch);
    }
  }
  return { out, prevHex };
}

function encodeChunk(raw, mode) {
  return encodeWithContext(raw, mode, false).out;
}

// BLE 模式下按 50 字符分片，平衡吞吐与进度条顺滑度
function buildChunks(raw, mode, chunkLen = 50) {
  const chars = Array.from(raw);
  const chunks = [];
  let prevHex = false;
  for (let i = 0; i < chars.length; i += chunkLen) {
    const slice = chars.slice(i, i + chunkLen).join('');
    const encoded = encodeWithContext(slice, mode, prevHex);
    prevHex = encoded.prevHex;
    chunks.push({
      preview: slice.replace(/\s+/g, ' ').slice(0, 18),
      enc: encoded.out
    });
  }
  return chunks;
}

module.exports = {
  hasGbkTable,
  encodeChunk,
  buildChunks
};
