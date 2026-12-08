const gbk = require('./gbk.js');

const MAX_CHARS = 30000;
const MAX_XML_BYTES = 2 * 1024 * 1024;
const LIMIT_TEXT = '文字超过 30,000 字，请分段后再试';

function checkTextLimit(text) {
  if (text.length <= MAX_CHARS) return;
  let count = 0;
  for (const char of text) {
    if (++count > MAX_CHARS) throw new Error(LIMIT_TEXT);
  }
}

// 严格 UTF-8 解码：遇到非法字节序列返回 null，用于触发 GBK 回退
function decodeUtf8Strict(u8) {
  let i = 0;
  if (u8.length >= 3 && u8[0] === 0xEF && u8[1] === 0xBB && u8[2] === 0xBF) {
    i = 3; // 跳过 UTF-8 BOM
  }
  let out = '';
  let count = 0;
  while (i < u8.length) {
    if ((u8[i] !== 10 || u8[i - 1] !== 13) && ++count > MAX_CHARS) throw new Error(LIMIT_TEXT);
    const b0 = u8[i++];
    if (b0 < 0x80) {
      out += String.fromCharCode(b0);
    } else if ((b0 & 0xE0) === 0xC0) {
      if (i >= u8.length) return null;
      const b1 = u8[i++];
      if ((b1 & 0xC0) !== 0x80) return null;
      const cp = ((b0 & 0x1F) << 6) | (b1 & 0x3F);
      if (cp < 0x80) return null;
      out += String.fromCharCode(cp);
    } else if ((b0 & 0xF0) === 0xE0) {
      if (i + 1 >= u8.length) return null;
      const b1 = u8[i++], b2 = u8[i++];
      if ((b1 & 0xC0) !== 0x80 || (b2 & 0xC0) !== 0x80) return null;
      const cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
      if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return null;
      out += String.fromCharCode(cp);
    } else if ((b0 & 0xF8) === 0xF0) {
      if (i + 2 >= u8.length) return null;
      const b1 = u8[i++], b2 = u8[i++], b3 = u8[i++];
      if ((b1 & 0xC0) !== 0x80 || (b2 & 0xC0) !== 0x80 || (b3 & 0xC0) !== 0x80) return null;
      const cp = ((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) | ((b2 & 0x3F) << 6) | (b3 & 0x3F);
      if (cp < 0x10000 || cp > 0x10FFFF) return null;
      out += String.fromCodePoint(cp);
    } else {
      return null;
    }
  }
  return out;
}

function decodeGbkBytes(u8) {
  let out = '';
  let i = 0, count = 0;
  while (i < u8.length) {
    const lead = u8[i++];
    if (lead !== 10 || u8[i - 2] !== 13) {
      if (++count > MAX_CHARS) throw new Error(LIMIT_TEXT);
    }
    if (lead < 0x80) out += String.fromCharCode(lead);
    else if (i < u8.length) out += gbk.decode(lead, u8[i++]);
  }
  return out;
}

function decodeXmlEntities(text) {
  const named = { lt: '<', gt: '>', quot: '"', apos: "'", amp: '&' };
  return text.replace(/&(lt|gt|quot|apos|amp|#x[0-9a-fA-F]+|#\d+);/g, (_, token) => {
    if (token[0] !== '#') return named[token];
    const cp = token[1] === 'x' ? parseInt(token.slice(2), 16) : Number(token.slice(1));
    return cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff) ? String.fromCodePoint(cp) : '';
  });
}

async function extractDocxText(xml) {
  const tokens = /<!--[\s\S]*?-->|<(\/?)([\w:.-]+)(?:\s[^>]*?)?(\/?)>|[^<]+/g;
  const lines = [];
  const rows = [];
  let textRun = false, paragraph = '', cell = null, scanned = 0, size = 0;

  function addText(text) {
    for (const char of text) {
      if (++size > MAX_CHARS) throw new Error(LIMIT_TEXT);
    }
    paragraph += text;
  }

  function append(target, value) {
    if (target.length && ++size > MAX_CHARS) throw new Error(LIMIT_TEXT);
    target.push(value);
  }

  function addParagraph() {
    append(cell || lines, paragraph);
    paragraph = '';
    textRun = false;
  }

  let match;
  while ((match = tokens.exec(xml)) !== null) {
    if (++scanned % 2048 === 0) await new Promise(resolve => setTimeout(resolve, 0));
    const [raw, close, tag, empty] = match;
    if (raw[0] !== '<') {
      if (textRun) addText(decodeXmlEntities(raw));
    } else if (tag === 'w:t') {
      textRun = !close && !empty;
    } else if (!close && tag === 'w:tab') {
      addText('\t');
    } else if (!close && (tag === 'w:br' || tag === 'w:cr')) {
      addText('\n');
    } else if ((close || empty) && tag === 'w:p') {
      addParagraph();
    } else if (tag === 'w:tr' && !close && !empty) {
      rows.push({ cells: [], parent: cell });
    } else if (tag === 'w:tc' && rows.length) {
      if (!close && !empty) cell = [];
      else {
        if (paragraph) addParagraph();
        append(rows[rows.length - 1].cells, (cell || []).join('\n'));
        cell = null;
      }
    } else if (tag === 'w:tr' && close && rows.length) {
      const row = rows.pop();
      cell = row.parent;
      append(cell || lines, row.cells.join('\t'));
    }
  }
  if (paragraph) addParagraph();
  while (lines[lines.length - 1] === '') lines.pop();
  const result = lines.join('\n');
  checkTextLimit(result);
  return result;
}

function normalizeText(raw) {
  return raw.replace(/\r\n/g, '\n').replace(/\r/g, '\n');
}

function parseTxt(filePath) {
  const fs = wx.getFileSystemManager();
  return new Promise((resolve, reject) => {
    fs.readFile({
      filePath,
      success: res => {
        try {
          const u8 = new Uint8Array(res.data);
          let text = decodeUtf8Strict(u8);
          if (text === null) text = decodeGbkBytes(u8);
          resolve(normalizeText(text));
        } catch (err) {
          reject(err);
        }
      },
      fail: () => reject(new Error('读取 TXT 文件失败'))
    });
  });
}

function parseDocx(filePath) {
  const fs = wx.getFileSystemManager();
  const tmpDir = `${wx.env.USER_DATA_PATH}/docx_${Date.now()}_${Math.floor(Math.random() * 1000)}`;

  const cleanup = () => new Promise(r => {
    fs.rmdir({ dirPath: tmpDir, recursive: true, complete: () => r() });
  });

  return new Promise((resolve, reject) => {
    fs.mkdir({
      dirPath: tmpDir,
      recursive: true,
      success: () => {
        fs.unzip({
          zipFilePath: filePath,
          targetPath: tmpDir,
          success: async () => {
            const path = `${tmpDir}/word/document.xml`;
            let result, failure;
            try {
              const stats = await new Promise((done, fail) => {
                fs.stat({ path, success: res => done(res.stats), fail: () => fail(new Error('无效的 DOCX 文档（缺少正文内容）')) });
              });
              if (stats.size > MAX_XML_BYTES) throw new Error('DOCX 正文结构超过 2 MB，请拆分文档');
              const xml = await new Promise((done, fail) => {
                fs.readFile({ filePath: path, encoding: 'utf8', success: res => done(res.data),
                  fail: () => fail(new Error('读取 DOCX 正文失败')) });
              });
              result = normalizeText(await extractDocxText(xml));
            } catch (err) {
              failure = err;
            }
            await cleanup();
            if (failure) reject(failure);
            else resolve(result);
          },
          fail: async () => {
            await cleanup();
            reject(new Error('解压 DOCX 失败，请确认未加密且非旧版 .doc'));
          }
        });
      },
      fail: () => reject(new Error('创建临时目录失败'))
    });
  });
}

function formatSize(bytes) {
  if (!bytes || bytes < 1024) return `${bytes || 0} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
}

async function pickAndParseFile() {
  const res = await new Promise((resolve, reject) => {
    wx.chooseMessageFile({
      count: 1,
      type: 'file',
      extension: ['txt', 'docx'],
      success: resolve,
      fail: reject
    });
  });

  const file = res.tempFiles && res.tempFiles[0];
  if (!file) throw new Error('未选择文件');

  const name = file.name || '未命名文档';
  const extMatch = name.match(/\.([^.]+)$/);
  const ext = extMatch ? extMatch[1].toLowerCase() : '';

  if (ext !== 'txt' && ext !== 'docx') {
    throw new Error('仅支持 .txt 和 .docx 格式文档');
  }
  if (file.size > 5 * 1024 * 1024) {
    throw new Error('文件超过 5 MB，请拆分后再试');
  }

  const text = ext === 'docx' ? await parseDocx(file.path) : await parseTxt(file.path);
  checkTextLimit(text);
  if (!text.trim()) {
    throw new Error('未在文档中提取到有效文字内容');
  }

  return {
    name,
    ext: ext.toUpperCase(),
    sizeText: formatSize(file.size),
    text
  };
}

module.exports = {
  pickAndParseFile,
  checkTextLimit
};
