const { hmacSha256Hex } = require('./hmac_sha256.js');

const CACHE_DEVICES_KEY = 'airkey_bound_devices_v1';
const CACHE_AD_CFG_KEY  = 'airkey_ad_cfg_v1';
const LAST_ACTIVE_KEY   = 'airkey_active_day_v1';

async function callCloud(action, payload = {}) {
  if (!wx.cloud) return { code: -1, msg: '当前微信版本不支持云开发' };
  try {
    const res = await wx.cloud.callFunction({
      name: 'deviceAuth',
      data: Object.assign({ action }, payload)
    });
    return (res && res.result) || { code: -1, msg: '云端响应异常' };
  } catch (err) {
    const code = err && (err.errCode || err.code);
    const msg = code ? `云端设备服务调用失败（${code}）` : '无法连接云端设备服务，请稍后重试';
    return { code: -1, msg };
  }
}

function getTodayStr() {
  const d = new Date();
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
}

async function bootstrap() {
  try {
    const res = await callCloud('bootstrap');
    if (res.code === 0 && res.data) {
      wx.setStorageSync(CACHE_DEVICES_KEY, res.data.devices || []);
      if (res.data.adConfig) wx.setStorageSync(CACHE_AD_CFG_KEY, res.data.adConfig);
      return res.data;
    }
  } catch (_) {}

  return {
    devices: wx.getStorageSync(CACHE_DEVICES_KEY) || [],
    adConfig: wx.getStorageSync(CACHE_AD_CFG_KEY) || { adEnabled: false }
  };
}

function getCachedDevices() {
  return wx.getStorageSync(CACHE_DEVICES_KEY) || [];
}

function getCachedCredential(sn) {
  return getCachedDevices().find(item => item.sn === sn) || null;
}

async function bindDevice(sn) {
  const res = await callCloud('bind', { sn });
  if (res.code === 0) await bootstrap();
  return res;
}

async function unbindDevice(sn) {
  const res = await callCloud('unbind', { sn });
  if (res.code === 0) await bootstrap();
  return res;
}

// 收到硬件 auth_challenge 后计算离线 HMAC；本地无有效凭证时自动联网核验或首绑
async function solveBleChallenge(sn, deviceEpoch, nonce) {
  let cred = getCachedCredential(sn);

  if (!cred || cred.epoch < deviceEpoch) {
    await bootstrap();
    cred = getCachedCredential(sn);
  }
  if (!cred) {
    const bindRes = await bindDevice(sn);
    if (bindRes.code !== 0) {
      throw new Error(bindRes.msg || '该设备未绑定到当前微信');
    }
    cred = bindRes.data;
  }

  return {
    cmd: 'auth',
    epoch: cred.epoch,
    proof: hmacSha256Hex(cred.sessionKey, nonce)
  };
}

function reportDailyActive(sn = '') {
  const tag = `${getTodayStr()}|${sn}`;
  if (wx.getStorageSync(LAST_ACTIVE_KEY) === tag) return;
  callCloud('heartbeat', { sn }).then(res => {
    if (res.code === 0) wx.setStorageSync(LAST_ACTIVE_KEY, tag);
  }).catch(() => {});
}

// 解析机身二维码内容（兼容纯 SN 或带 ?sn=XXXX 的小程序路径）
function extractSnFromCode(raw) {
  const txt = String(raw || '').trim();
  const qMatch = txt.match(/[?&]sn=([A-Za-z0-9]{16,18})/i);
  if (qMatch) return qMatch[1].toUpperCase();
  const plain = txt.replace(/[-\s]/g, '').toUpperCase();
  return /^[A-Z0-9]{16,18}$/.test(plain) ? plain : '';
}

module.exports = {
  bootstrap,
  getCachedDevices,
  getCachedCredential,
  bindDevice,
  unbindDevice,
  solveBleChallenge,
  reportDailyActive,
  extractSnFromCode
};
