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
  const norm = String(sn || '').trim().toUpperCase();
  return getCachedDevices().find(item => String(item.sn || '').toUpperCase() === norm) || null;
}

// 按蓝牙广播名 AirKey-XXXXX 的后 5 位匹配是否属于当前微信号的已绑定设备
function findBoundByBleName(name) {
  const m = String(name || '').match(/^AirKey-([A-Za-z0-9]{5})$/i);
  if (!m) return null;
  const suffix = m[1].toUpperCase();
  return getCachedDevices().find(item => String(item.bleSuffix || '').toUpperCase() === suffix) || null;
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

// 严格先绑后连：仅使用当前微信号已绑定的凭证计算 HMAC，不再触发自动绑定
async function solveBleChallenge(sn, deviceEpoch, nonce) {
  let cred = getCachedCredential(sn);

  if (!cred || cred.epoch < deviceEpoch) {
    await bootstrap();
    cred = getCachedCredential(sn);
  }
  if (!cred) {
    const err = new Error('该设备尚未绑定到当前微信，请先前往「设置 → 我的设备」完成绑定后再连接');
    err.code = 'NOT_BOUND';
    throw err;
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
  findBoundByBleName,
  bindDevice,
  unbindDevice,
  solveBleChallenge,
  reportDailyActive,
  extractSnFromCode
};
