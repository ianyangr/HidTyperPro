const SVC_UUID = '6E400001-B5A3-F393-E0A9-E50E24DCCA9E';
const RX_UUID = '6E400002-B5A3-F393-E0A9-E50E24DCCA9E';
const TX_UUID = '6E400003-B5A3-F393-E0A9-E50E24DCCA9E';
const LINK_TIMEOUT = 22000;
const AUTH_TIMEOUT = 18000;
const LIMIT = 1280;
const HEADER = 4;
const FINAL = 0x8000;

const AUTH_FAIL_TEXT = {
  revoked: '设备已换绑，当前微信授权已失效',
  invalid: '设备密钥校验未通过，请确认绑定状态',
  not_provisioned: '设备尚未写入出厂凭证'
};

function bytes(text) {
  return Uint8Array.from(text, ch => ch.charCodeAt(0));
}

function call(method, options = {}, timeout = 0) {
  return new Promise((resolve, reject) => {
    const timer = timeout && setTimeout(() => reject(new Error('蓝牙操作超时')), timeout);
    const finish = fn => value => {
      clearTimeout(timer);
      fn(value);
    };
    wx[method](Object.assign({}, options, { success: finish(resolve), fail: finish(reject) }));
  });
}

function sleep(ms) {
  return new Promise(resolve => setTimeout(resolve, ms));
}

class BleClient {
  constructor() {
    this.connection = null;
    this.connectAttempt = null;
    this.scan = null;
    this.listenersBound = false;
    this.onMessage = null;
    this.onDisconnect = null;
  }

  async initAdapter() {
    await call('openBluetoothAdapter');
    if (this.listenersBound) return;
    this.listenersBound = true;
    wx.onBLEConnectionStateChange(event => {
      const link = this.connection;
      if (link && !event.connected && event.deviceId === link.deviceId) {
        const detail = link.awaitingBoot
          ? '设备已退出确认，请重新连接后短按 BOOT'
          : (link.connected ? '蓝牙连接已断开，请靠近设备重试'
            : '蓝牙配对未完成或连接断开；若系统蓝牙中曾配对过此设备，请先取消配对后重试');
        this.clearConnection(link, new Error(detail));
        if (link.connected && this.onDisconnect) this.onDisconnect();
      }
    });
    wx.onBLECharacteristicValueChange(event => {
      const link = this.connection;
      if (!link || event.deviceId !== link.deviceId ||
          String(event.serviceId).toUpperCase() !== SVC_UUID ||
          String(event.characteristicId).toUpperCase() !== TX_UUID) return;
      this.receive(link, new Uint8Array(event.value));
    });
  }

  async startScan(onFound, showAll = false, duration = 15000, onEnd) {
    await this.stopScan();
    const scan = { onEnd };
    this.scan = scan;
    try {
      await this.initAdapter();
      if (this.scan !== scan) return;
      const seen = new Map();
      scan.listener = event => {
        if (this.scan !== scan) return;
        for (const dev of event.devices || []) {
          const name = dev.localName || dev.name || '';
          const uuids = (dev.advertisServiceUUIDs || []).map(uuid => String(uuid).toUpperCase());
          const isTarget = name.startsWith('AirKey-') || uuids.includes(SVC_UUID);
          if (!showAll && !isTarget) continue;
          seen.set(dev.deviceId, {
            deviceId: dev.deviceId, name: name || '未命名设备', rssi: dev.RSSI || -99, isTarget
          });
        }
        onFound(Array.from(seen.values()).sort((a, b) => Number(b.isTarget) - Number(a.isTarget) || b.rssi - a.rssi));
      };
      wx.onBluetoothDeviceFound(scan.listener);
      scan.starting = call('startBluetoothDevicesDiscovery', { allowDuplicatesKey: true }, 2500);
      await scan.starting;
      if (this.scan === scan) scan.timer = setTimeout(() => this.stopScan(), duration);
    } catch (err) {
      if (this.scan === scan) {
        await this.stopScan();
        throw err;
      }
    }
  }

  async stopScan() {
    const scan = this.scan;
    if (!scan) return;
    this.scan = null;
    clearTimeout(scan.timer);
    if (scan.listener) wx.offBluetoothDeviceFound(scan.listener);
    if (scan.starting) {
      await scan.starting.catch(() => {});
      await call('stopBluetoothDevicesDiscovery', {}, 1500).catch(() => {});
    }
    if (scan.onEnd) scan.onEnd();
  }

  async findRecent(saved) {
    const system = wx.getDeviceInfo ? wx.getDeviceInfo() : wx.getSystemInfoSync();
    if (system.platform !== 'ios') return saved;
    let match;
    return new Promise((resolve, reject) => {
      this.startScan(devices => {
        match = devices.find(dev => dev.deviceId === saved.deviceId);
        if (match) this.stopScan();
      }, false, 2000, () => resolve(match)).catch(reject);
    });
  }

  // hooks: { onAwaitingBoot(seconds), onAuthChallenge({ sn, epoch, nonce, ssid }) }
  async connect(deviceId, hooks = {}) {
    if (this.connectAttempt) throw new Error('正在连接设备');
    const cb = typeof hooks === 'function' ? { onAwaitingBoot: hooks } : (hooks || {});
    const attempt = { cancelled: false };
    this.connectAttempt = attempt;
    const checkAttempt = () => {
      if (attempt.cancelled) throw new Error('连接已取消');
    };
    let link;
    try {
      await this.stopScan();
      await this.initAdapter();
      if (this.connection) await this.closeLink(this.connection);
      checkAttempt();
      await call('createBLEConnection', { deviceId, timeout: 8000 }, 8500);
      link = {
        deviceId, mtu: 23, rx: new Uint8Array(LIMIT),
        onAwaitingBoot: cb.onAwaitingBoot,
        onAuthChallenge: cb.onAuthChallenge,
        rxId: 0, rxLength: 0, lastRx: 0, frame: 0, queue: [],
        connected: false, handledNonce: '', sn: '', epoch: 0
      };
      this.connection = link;
      checkAttempt();
      const services = await call('getBLEDeviceServices', { deviceId }, 3000);
      const service = (services.services || []).find(item => item.uuid.toUpperCase() === SVC_UUID);
      if (!service) throw new Error('未找到 AirKey 蓝牙服务');
      link.serviceId = service.uuid;
      const options = { deviceId, serviceId: link.serviceId };
      const characteristics = await call('getBLEDeviceCharacteristics', options, 3000);
      checkAttempt();
      const chars = characteristics.characteristics || [];
      const rx = chars.find(item => item.uuid.toUpperCase() === RX_UUID && item.properties.write);
      const tx = chars.find(item => item.uuid.toUpperCase() === TX_UUID && item.properties.notify && item.properties.read);
      if (!rx || !tx) throw new Error('此设备需要更新到支持鉴权配对的新版固件');
      link.rxIdGatt = rx.uuid;

      const approved = new Promise((resolve, reject) => {
        link.pairResolve = resolve;
        link.pairReject = reject;
        link.pairTimer = setTimeout(() => reject(new Error('蓝牙安全握手超时，请重试')), LINK_TIMEOUT);
      });
      approved.catch(() => {});
      await call('notifyBLECharacteristicValueChange',
        Object.assign({}, options, { characteristicId: tx.uuid, state: true }), 8000);
      await approved;
      checkAttempt();
      if (this.connection !== link) throw new Error('蓝牙连接已断开');

      const system = wx.getDeviceInfo ? wx.getDeviceInfo() : wx.getSystemInfoSync();
      if (system.platform === 'android' && wx.setBLEMTU) {
        const negotiated = await call('setBLEMTU', { deviceId, mtu: 247 }, 900).catch(() => ({}));
        if (negotiated.mtu >= 23) link.mtu = negotiated.mtu;
      }
      if (wx.getBLEMTU) {
        const negotiated = await call('getBLEMTU', { deviceId, writeType: 'write' }, 900).catch(() => ({}));
        if (negotiated.mtu >= 23) link.mtu = negotiated.mtu;
      }
      checkAttempt();
      if (this.connection !== link) throw new Error('蓝牙连接已断开');
      return { mtu: link.mtu, sn: link.sn, epoch: link.epoch };
    } catch (err) {
      if (this.connection && this.connection === link) await this.closeLink(link);
      throw err;
    } finally {
      this.connectAttempt = null;
    }
  }

  clearConnection(link, error) {
    this.connection = null;
    clearTimeout(link.pairTimer);
    if (link.pairReject) link.pairReject(error);
    for (const item of link.queue.splice(0)) item.reject(error);
  }

  async closeLink(link) {
    this.clearConnection(link, new Error('蓝牙连接已关闭'));
    await call('closeBLEConnection', { deviceId: link.deviceId }, 2000).catch(() => {});
  }

  async disconnect() {
    if (this.connectAttempt) this.connectAttempt.cancelled = true;
    if (this.connection) await this.closeLink(this.connection);
  }

  receive(link, packet) {
    if (packet.length <= HEADER) return;
    const frame = packet[0] | (packet[1] << 8);
    const flags = packet[2] | (packet[3] << 8);
    const offset = flags & ~FINAL;
    if (!frame || frame === link.lastRx) return;
    if (offset === 0 && frame !== link.rxId) {
      link.rxId = frame;
      link.rxLength = 0;
    }
    const end = offset + packet.length - HEADER;
    if (frame !== link.rxId || offset !== link.rxLength || end > LIMIT) return;
    link.rx.set(packet.subarray(HEADER), offset);
    link.rxLength = end;
    if (!(flags & FINAL)) return;
    link.lastRx = frame;
    link.rxId = 0;
    const wire = String.fromCharCode.apply(null, link.rx.subarray(0, end));
    let message;
    try { message = JSON.parse(wire); } catch (_) { return; }
    if (!message || typeof message.type !== 'string') return;

    if (!link.connected) {
      if (message.type === 'auth_challenge' && message.nonce && message.nonce !== link.handledNonce) {
        link.handledNonce = message.nonce;
        link.sn = message.sn || '';
        clearTimeout(link.pairTimer);
        link.pairTimer = setTimeout(() => link.pairReject(new Error('设备鉴权超时，请重试')), AUTH_TIMEOUT);
        if (!link.onAuthChallenge) {
          link.pairReject(new Error('未配置设备鉴权处理器'));
          return;
        }
        Promise.resolve(link.onAuthChallenge(message))
          .then(authPayload => {
            if (this.connection !== link || link.connected) return;
            return this.enqueue(link, JSON.stringify(authPayload));
          })
          .catch(err => {
            if (this.connection === link && link.pairReject) {
              link.pairReject(err instanceof Error ? err : new Error(String(err || '鉴权失败')));
            }
          });
      } else if (message.type === 'pair_wait' && !link.awaitingBoot &&
          Number.isInteger(message.seconds) && message.seconds >= 1 && message.seconds <= 30) {
        link.awaitingBoot = true;
        clearTimeout(link.pairTimer);
        link.pairTimer = setTimeout(() => link.pairReject(new Error('BOOT 键确认超时，请重新连接')),
          message.seconds * 1000 + 500);
        if (link.onAwaitingBoot) link.onAwaitingBoot(message.seconds);
      } else if ((message.type === 'auth_ok' || message.type === 'pair_ok') && link.pairResolve) {
        link.connected = true;
        if (message.sn) link.sn = message.sn;
        if (message.epoch !== undefined) link.epoch = Number(message.epoch);
        clearTimeout(link.pairTimer);
        link.pairResolve();
      } else if (message.type === 'auth_fail' && link.pairReject) {
        clearTimeout(link.pairTimer);
        const err = new Error(AUTH_FAIL_TEXT[message.reason] || '设备鉴权未通过');
        err.authReason = message.reason;
        link.pairReject(err);
      }
      return;
    }

    if (!['auth_challenge', 'auth_ok', 'auth_fail', 'pair_wait', 'pair_ok'].includes(message.type) && this.onMessage) {
      this.onMessage(message);
    }
  }

  sendJson(obj) {
    const link = this.connection;
    if (!link || !link.connected) return Promise.reject(new Error('设备尚未完成鉴权连接'));
    return this.enqueue(link, JSON.stringify(obj));
  }

  enqueue(link, wire) {
    if (wire.length > LIMIT || link.queue.length >= 8) {
      return Promise.reject(new Error('蓝牙发送队列已满或指令过长'));
    }
    return new Promise((resolve, reject) => {
      link.queue.push({ wire: bytes(wire), resolve, reject });
      this.pump(link);
    });
  }

  async pump(link) {
    if (link.writing) return;
    link.writing = true;
    while (this.connection === link && link.queue.length) {
      const item = link.queue.shift();
      try {
        const frame = link.frame = (link.frame % 65535) + 1;
        const capacity = Math.min(180, link.mtu - 3) - HEADER;
        for (let offset = 0; offset < item.wire.length; offset += capacity) {
          const part = item.wire.subarray(offset, offset + capacity);
          const packet = new Uint8Array(part.length + HEADER);
          const flags = offset | (offset + part.length === item.wire.length ? FINAL : 0);
          packet[0] = frame;
          packet[1] = frame >> 8;
          packet[2] = flags;
          packet[3] = flags >> 8;
          packet.set(part, HEADER);
          await this.write(link, packet.buffer);
        }
        item.resolve();
      } catch (err) {
        item.reject(err);
      }
    }
    link.writing = false;
  }

  async write(link, value) {
    for (let attempt = 0; attempt <= 3; attempt++) {
      if (this.connection !== link) throw new Error('蓝牙连接已断开');
      try {
        await call('writeBLECharacteristicValue', {
          deviceId: link.deviceId, serviceId: link.serviceId,
          characteristicId: link.rxIdGatt, value, writeType: 'write'
        }, 800);
        return;
      } catch (err) {
        if (attempt === 3) throw new Error('蓝牙写入失败，请靠近设备重试');
        await sleep(45 * (2 ** attempt));
      }
    }
  }
}

module.exports = new BleClient();
