#pragma once
#include <pgmspace.h>

const char WEB_UI_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="zh-CN">
  <head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width,initial-scale=1">
    <title>固件无线升级 (OTA)</title>
    <style>
      :root{
        --bg:#f4f5f7;--card:#ffffff;--surf:#f2f3f5;--surf-h:#e8eaef;
        --txt:#1a1d24;--sub:#5c6270;--muted:#8f95a3;
        --line:rgba(26,29,36,.12);--pri:#3370ff;--pri-2:#5488ff;
        --pri-soft:rgba(51,112,255,.10);--pri-glow:rgba(51,112,255,.26);
        --grn:#16a34a;--grn-2:#22c55e;--red:#e5484d;--amb:#d97706;--amb-soft:rgba(245,158,11,.14);
        --sh:0 8px 28px -4px rgba(15,23,42,.08),0 0 0 1px rgba(15,23,42,.05);
      }
      @media(prefers-color-scheme:dark){
        :root{
          --bg:#0c0e12;--card:#161920;--surf:#20242e;--surf-h:#282d39;
          --txt:#f0f2f6;--sub:#9aa1b1;--muted:#687082;
          --line:rgba(255,255,255,.12);--pri:#4d82ff;--pri-2:#6c99ff;
          --pri-soft:rgba(77,130,255,.16);--pri-glow:rgba(77,130,255,.32);
          --grn:#34d399;--grn-2:#10b981;--red:#f87171;--amb:#fbbf24;--amb-soft:rgba(251,191,36,.16);
          --sh:0 12px 32px rgba(0,0,0,.45),0 0 0 1px rgba(255,255,255,.06);
        }
      }
      *{box-sizing:border-box;margin:0;padding:0}
      body{
        font-family:"PingFang SC",-apple-system,BlinkMacSystemFont,"Segoe UI","Microsoft YaHei",sans-serif;
        background:var(--bg);color:var(--txt);min-height:100vh;
        display:flex;align-items:center;justify-content:center;padding:20px;
      }
      .card{
        width:100%;max-width:440px;background:var(--card);
        border-radius:20px;box-shadow:var(--sh);padding:24px;
      }
      .hd{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-bottom:6px}
      .title{font-size:17px;font-weight:650;letter-spacing:-.01em}
      .ver{
        font-size:12px;font-weight:600;padding:3px 10px;border-radius:99px;
        background:var(--surf);color:var(--sub);font-variant-numeric:tabular-nums;
      }
      .sub{font-size:12.5px;color:var(--muted);margin-bottom:18px}
      .drop{
        display:flex;flex-direction:column;align-items:center;justify-content:center;gap:8px;
        padding:34px 18px;border-radius:16px;border:1.5px dashed var(--line);
        background:var(--surf);cursor:pointer;text-align:center;
        transition:border-color .18s,background-color .18s;
      }
      .drop:hover,.drop.drag{border-color:var(--pri);background:var(--pri-soft)}
      .drop svg{color:var(--pri)}
      .fname{
        font-size:14px;font-weight:600;color:var(--txt);max-width:100%;
        overflow:hidden;text-overflow:ellipsis;white-space:nowrap;
      }
      .fmeta{font-size:12px;color:var(--muted)}
      .warn{
        display:none;margin-top:12px;padding:10px 12px;border-radius:11px;
        background:var(--amb-soft);color:var(--amb);font-size:12px;line-height:1.5;
      }
      .warn.show{display:block}
      .prog{display:none;margin-top:16px}
      .prog.show{display:block}
      .prog-hd{
        display:flex;justify-content:space-between;align-items:center;
        font-size:12.5px;color:var(--sub);margin-bottom:7px;font-variant-numeric:tabular-nums;
      }
      .track{height:5px;border-radius:99px;background:var(--surf-h);overflow:hidden}
      .fill{
        height:100%;width:0;border-radius:99px;
        background:linear-gradient(90deg,var(--pri),var(--pri-2));
        transition:width .15s linear,background .25s ease;
      }
      .fill.done{background:linear-gradient(90deg,var(--grn),var(--grn-2))}
      .fill.err{background:var(--red)}
      .btn{
        width:100%;height:46px;margin-top:18px;border:none;border-radius:13px;
        background:linear-gradient(180deg,#3d78ff 0%,var(--pri) 100%);
        color:#fff;font-size:15px;font-weight:600;cursor:pointer;font-family:inherit;
        box-shadow:0 6px 18px -4px var(--pri-glow);transition:opacity .15s,transform .1s;
      }
      .btn:active{transform:scale(.985)}
      .btn:disabled{opacity:.45;cursor:not-allowed;box-shadow:none}
      .foot{margin-top:14px;font-size:12px;color:var(--muted);text-align:center;line-height:1.55}
    </style>
  </head>
  <body>
    <div class="card">
      <div class="hd">
        <span class="title">固件无线升级</span>
        <span class="ver" id="ver">读取中...</span>
      </div>
      <div class="sub" id="devInfo">请选择已签名的 .signed.bin 应用固件</div>

      <div class="drop" id="dropZone" onclick="document.getElementById('fIn').click()">
        <svg
          width="26"
          height="26"
          viewBox="0 0 24 24"
          fill="none"
          stroke="currentColor"
          stroke-width="1.9"
          stroke-linecap="round"
          stroke-linejoin="round"
        >
          <path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4"/>
          <polyline points="17 8 12 3 7 8"/>
          <line x1="12" y1="3" x2="12" y2="15"/>
        </svg>
        <div class="fname" id="fName">点击选择或拖拽 .signed.bin 固件文件到此处</div>
        <div class="fmeta" id="fMeta">支持 ESP32-S3 无线 OTA 刷写</div>
      </div>
      <input type="file" id="fIn" accept=".bin" style="display:none">

      <div class="warn" id="warnBox"></div>

      <div class="prog" id="progBox">
        <div class="prog-hd">
          <span id="pTxt">准备上传...</span>
          <span id="pPct">0%</span>
        </div>
        <div class="track"><div class="fill" id="pFill"></div></div>
      </div>

      <button class="btn" id="btnUp" disabled onclick="startOta()">开始升级</button>
      <div class="foot">升级过程中请勿拔出 USB 电源，写入完成后设备将自动重启</div>
    </div>

    <script>
      let selectedFile = null;
      const fIn = document.getElementById('fIn');
      const drop = document.getElementById('dropZone');
      const btn = document.getElementById('btnUp');
      const warn = document.getElementById('warnBox');

      function loadInfo() {
        fetch('/info').then(r => r.json()).then(d => {
          document.getElementById('ver').innerText = 'v' + (d.ver || '-');
          if (d.ssid) document.getElementById('devInfo').innerText = '当前设备：' + d.ssid + (d.sn ? ' · S/N ' + d.sn : '');
        }).catch(() => {
          document.getElementById('ver').innerText = '在线';
        });
      }

      function handleFile(f) {
        warn.classList.remove('show');
        document.getElementById('progBox').classList.remove('show');
        if (!f) return;
        if (!f.name.toLowerCase().endsWith('.signed.bin')) {
          selectedFile = null;
          btn.disabled = true;
          warn.innerText = '请选择发布方提供的 .signed.bin 固件文件。';
          warn.classList.add('show');
          return;
        }
        selectedFile = f;
        btn.disabled = false;
        document.getElementById('fName').innerText = f.name;
        document.getElementById('fMeta').innerText = (f.size / 1024).toFixed(1) + ' KB · 就绪';
      }

      fIn.addEventListener('change', () => handleFile(fIn.files[0]));
      drop.addEventListener('dragover', e => { e.preventDefault(); drop.classList.add('drag'); });
      drop.addEventListener('dragleave', () => drop.classList.remove('drag'));
      drop.addEventListener('drop', e => {
        e.preventDefault();
        drop.classList.remove('drag');
        if (e.dataTransfer.files[0]) handleFile(e.dataTransfer.files[0]);
      });

      async function startOta() {
        if (!selectedFile) return;
        const pBox = document.getElementById('progBox');
        const pFill = document.getElementById('pFill');
        const pTxt = document.getElementById('pTxt');
        const pPct = document.getElementById('pPct');

        btn.disabled = true;
        pBox.classList.add('show');
        pFill.className = 'fill';
        pFill.style.width = '0%';
        pTxt.innerText = '正在上传并写入 Flash，请勿断电...';
        pPct.innerText = '0%';

        const file = selectedFile;
        const hex = bytes => Array.from(bytes, byte => byte.toString(16).padStart(2, '0')).join('');
        let header;
        try {
          header = new Uint8Array(await file.slice(0, 109).arrayBuffer());
          if (header.length !== 109 || file.size <= 109 ||
              String.fromCharCode(...header.slice(0, 4)) !== 'TYPR' ||
              header[36] < 8 || header[36] > 72) throw new Error('签名包格式无效');
        } catch (err) {
          btn.disabled = false;
          pFill.classList.add('err');
          pTxt.innerText = '无法读取已签名固件：' + err.message;
          return;
        }

        const xhr = new XMLHttpRequest();
        xhr.open('POST', '/ota', true);
        xhr.setRequestHeader('Content-Type', 'application/octet-stream');
        xhr.setRequestHeader('X-Image-SHA256', hex(header.slice(4, 36)));
        xhr.setRequestHeader('X-Image-Signature', hex(header.slice(37, 37 + header[36])));
        xhr.upload.onprogress = e => {
          if (e.lengthComputable) {
            const pct = Math.round((e.loaded / e.total) * 100);
            pFill.style.width = pct + '%';
            pPct.innerText = pct + '%';
            if (pct >= 100) pTxt.innerText = '上传完成，正在校验写入...';
          }
        };
        xhr.onload = () => {
          if (xhr.status === 200) {
            pFill.style.width = '100%';
            pFill.classList.add('done');
            pPct.innerText = '100%';
            pTxt.innerText = '固件已写入，设备正在重启。请稍后用小程序重连蓝牙并查看版本';
          } else {
            btn.disabled = false;
            pFill.classList.add('err');
            pTxt.innerText = '升级失败：' + (xhr.responseText || '请检查固件文件与分区大小');
          }
        };
        xhr.onerror = () => {
          btn.disabled = false;
          pFill.classList.add('err');
          pTxt.innerText = '连接中断（若进度已达 100%，设备可能正在重启）';
        };
        xhr.send(file.slice(109));
      }

      loadInfo();
    </script>
  </body>
</html>
)rawliteral";
