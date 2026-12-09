const cloud = require('wx-server-sdk');
const crypto = require('crypto');

cloud.init({ env: cloud.DYNAMIC_CURRENT_ENV });
const db = cloud.database();
const _ = db.command;

const COOLDOWN_DAYS = 15;
const COOLDOWN_MS = COOLDOWN_DAYS * 24 * 60 * 60 * 1000;
const SN_RE = /^[A-Z0-9]{16,18}$/;

function deriveSessionKey(kDev, sn, epoch) {
  return crypto
    .createHmac('sha256', String(kDev))
    .update(`${sn}|${epoch}`)
    .digest('hex');
}

function getTodayStr() {
  const now = new Date(Date.now() + 8 * 3600 * 1000);
  return now.toISOString().slice(0, 10);
}

async function loadAdConfig(hasBoundDevice) {
  const fallback = {
    adEnabled: false,
    bannerUnitId: '',
    interstitialUnitId: '',
    rewardedUnitId: '',
    interstitialMaxPerDay: 1,
    skipByOwner: false
  };
  try {
    const res = await db.collection('app_config').doc('global').get();
    const cfg = res.data || {};
    const skipByOwner = !!(cfg.vipSkipAd && hasBoundDevice);
    return {
      adEnabled: !!cfg.adEnabled && !skipByOwner,
      bannerUnitId: cfg.bannerUnitId || '',
      interstitialUnitId: cfg.interstitialUnitId || '',
      rewardedUnitId: cfg.rewardedUnitId || '',
      interstitialMaxPerDay: Number(cfg.interstitialMaxPerDay || 1),
      skipByOwner
    };
  } catch (_) {
    return fallback;
  }
}

async function logBindingChange(data) {
  try {
    await db.collection('bind_logs').add({ data });
  } catch (err) {
    console.error('无法记录设备绑定变更', data.action, err);
  }
}

async function findDeviceBySn(sn) {
  try {
    const doc = await db.collection('devices').doc(sn).get();
    if (doc && doc.data) return doc.data;
  } catch (err) {
    const msg = String((err && (err.errMsg || err.message)) || '');
    if (!/not exist|cannot find/i.test(msg)) throw err;
  }
  const res = await db.collection('devices').where({ sn }).limit(1).get();
  return (res.data && res.data[0]) || null;
}

exports.main = async (event) => {
  const { OPENID } = cloud.getWXContext();
  if (!OPENID) return { code: 401, msg: '无法获取微信身份' };

  const action = event.action;

  // 1. 启动同步：一次性拉回「已绑定多台设备凭证」+「远程广告开关」
  if (action === 'bootstrap' || action === 'list') {
    const res = await db.collection('devices')
      .where({ owner_openid: OPENID, status: _.neq('disabled') })
      .get();

    const now = Date.now();
    const devices = res.data.map(dev => {
      const sn = dev.sn || dev._id;
      const remainMs = dev.last_unbind_at ? Math.max(0, COOLDOWN_MS - (now - dev.last_unbind_at)) : 0;
      return {
        sn,
        bleSuffix: sn.slice(-5),
        epoch: dev.epoch || 0,
        sessionKey: deriveSessionKey(dev.k_dev, sn, dev.epoch || 0),
        boundAt: dev.bound_at || 0,
        canUnbind: remainMs === 0,
        unbindRemainDays: Math.ceil(remainMs / (24 * 3600 * 1000))
      };
    });

    const adConfig = action === 'bootstrap' ? await loadAdConfig(devices.length > 0) : undefined;
    return { code: 0, data: { devices, adConfig } };
  }

// 2. 绑定设备（1 台设备仅允许归属 1 个微信，兼容 _id 或 sn 字段匹配）
  if (action === 'bind') {
    const sn = String(event.sn || '').trim().toUpperCase();
    if (!SN_RE.test(sn)) return { code: 400, msg: '无效的设备序列号' };

    let dev;
    try {
      dev = await findDeviceBySn(sn);
    } catch (err) {
      console.error('查询 devices 集合异常:', err);
      return { code: 500, msg: '云数据库 devices 集合读取失败，请确认集合已创建且环境一致' };
    }

    if (!dev) return { code: 404, msg: `未找到序列号 ${sn}，请核对后重试或联系售后` };
    if (dev.status === 'disabled') return { code: 403, msg: '该设备已停用，请联系售后' };

    const realSn = String(dev.sn || dev._id).trim().toUpperCase();

    // 同一微信重复绑定：幂等返回当前有效凭证
    if (dev.owner_openid === OPENID) {
      return {
        code: 0,
        msg: '已绑定该设备',
        data: {
          sn: realSn,
          bleSuffix: realSn.slice(-5),
          epoch: dev.epoch || 1,
          sessionKey: deriveSessionKey(dev.k_dev, realSn, dev.epoch || 1)
        }
      };
    }

    if (dev.owner_openid) {
      return { code: 409, msg: '该设备已被其他微信绑定，请先由原主人解绑' };
    }

    const nextEpoch = (dev.epoch || 0) + 1;
    const now = Date.now();
    const unboundOwner = dev.owner_openid === undefined ? _.exists(false) : dev.owner_openid;
    const upd = await db.collection('devices')
      .where({ _id: dev._id, owner_openid: unboundOwner })
      .update({
        data: { owner_openid: OPENID, epoch: nextEpoch, bound_at: now }
      });

    if (!upd.stats || upd.stats.updated !== 1) {
      return { code: 409, msg: '设备刚被其他用户抢先绑定' };
    }

    await logBindingChange({ sn: realSn, openid: OPENID, action: 'bind', epoch: nextEpoch, created_at: now });

    return {
      code: 0,
      msg: '绑定成功',
      data: {
        sn: realSn,
        bleSuffix: realSn.slice(-5),
        epoch: nextEpoch,
        sessionKey: deriveSessionKey(dev.k_dev, realSn, nextEpoch)
      }
    };
  }

  // 3. 解绑设备（滚动 15 天冷却；保留 epoch 不清零，供新主人绑定时严格递增吊销旧主）
    if (action === 'unbind') {
      const sn = String(event.sn || '').trim().toUpperCase();
      let dev;
      try {
        dev = await findDeviceBySn(sn);
      } catch (err) {
        console.error('解绑查询 devices 集合异常:', err);
        return { code: 500, msg: '云数据库读取失败，请稍后重试' };
      }

      if (!dev) return { code: 404, msg: '设备不存在' };
      if (dev.owner_openid !== OPENID) return { code: 403, msg: '无权解绑此设备' };

      const now = Date.now();
      if (dev.last_unbind_at && (now - dev.last_unbind_at) < COOLDOWN_MS) {
        const remainDays = Math.ceil((COOLDOWN_MS - (now - dev.last_unbind_at)) / (24 * 3600 * 1000));
        return { code: 429, msg: `每 ${COOLDOWN_DAYS} 天仅可解绑一次，还需等待 ${remainDays} 天` };
      }

      const upd = await db.collection('devices')
        .where({ _id: dev._id, owner_openid: OPENID })
        .update({ data: { owner_openid: '', last_unbind_at: now } });

      if (!upd.stats || upd.stats.updated !== 1) {
        return { code: 409, msg: '设备状态已变化，请刷新后重试' };
      }

      const realSn = String(dev.sn || dev._id).trim().toUpperCase();
      await logBindingChange({ sn: realSn, openid: OPENID, action: 'unbind', epoch: dev.epoch || 0, created_at: now });

      return { code: 0, msg: '解绑成功，其他微信现可绑定该设备' };
    }

  // 4. 按天去重活跃上报（支撑自定义 DAU / MAU 统计）
  if (action === 'heartbeat') {
    const today = getTodayStr();
    await db.collection('daily_active').doc(`${today}_${OPENID}`).set({
      data: {
        date: today,
        month: today.slice(0, 7),
        openid: OPENID,
        sn: String(event.sn || '').slice(0, 18),
        updated_at: Date.now()
      }
    });
    return { code: 0 };
  }

  return { code: 400, msg: '未知操作类型' };
};
