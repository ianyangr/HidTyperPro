const ble = require('../../utils/ble.js');
const encoder = require('../../utils/encoder.js');
const fileParser = require('../../utils/file_parser.js');
const cloudAuth = require('../../utils/cloud_auth.js');
const adManager = require('../../utils/ad_manager.js');

const THEME_KEY = 'typer_theme_mini_v1';
const RECENT_KEY = 'typer_recent_device_v3';
const LEGACY_RECENT_KEY = 'typer_recent_device_v2';
const ACK_RETRIES = 3;
const STATE_TIMEOUT = 4000;
const HOTSPOT_TIMEOUT = 8000;

const HOTSPOT_ERRORS = {
  start_failed: '热点开启失败，请重试',
  reboot_pending: '固件已写入，设备即将重启'
};

const STOP_REASONS = {
  btn: '已通过机身物理键触发急停',
  usb_lost: 'USB 连接断开，已安全中止',
  ble_lost: '蓝牙连接断开，已安全中止',
  user: '已手动停止当前任务',
  lock_timeout: '电脑未确认锁定键状态，请检查 USB 或 KVM 连接',
  lock_restore_timeout: '文字已输入，电脑未确认恢复锁定键，请检查键盘状态',
  invalid_chunk: '设备拒绝了无效的输入分片',
  usb_not_ready: '未检测到电脑 USB 连接',
  led_not_synced: '请在电脑键盘上按一次 NumLock，再试 GBK 模式',
  busy: '设备正在恢复上一次输入，请稍后重试'
};

const MODE_LABELS = { word: '极速模式', win: 'GBK 通用', ascii: '纯英文' };
const SPEED_LABELS = { 0: '极速', 1: '标准速度', 2: '稳健速度' };
const MODE_INDEX = { word: 0, win: 1, ascii: 2 };
const MODE_OPTIONS = [
  {
    value: 'word',
    name: '极速模式（Alt+X）',
    settingLabel: '极速 Alt+X',
    description: 'Word · 新版 WPS · Win11 记事本'
  },
  {
    value: 'win',
    name: '通用兼容（GBK）',
    settingLabel: '通用 GBK',
    description: 'Win7 / Win10 记事本 · Excel · 浏览器'
  },
  {
    value: 'ascii',
    name: '纯英文直通',
    settingLabel: '纯英文',
    description: '代码与标准 ASCII 字符'
  }
];
const SPEED_OPTIONS = [
  { name: '极速', description: 'Win10 / Win11 适用' },
  { name: '标准', description: '均衡流畅 · 推荐' },
  { name: '稳健', description: 'Win7 或低性能主机' }
];
const MODE_HINTS = {
  word: '切到英文输入，将电脑光标放到目标位置',
  win: '切到中文输入法的「英」状态（勿选 ENG），再定位光标',
  ascii: '关闭电脑中文输入法，再定位光标'
};
const TX_HINTS = [
  '工位 1–2 米覆盖（推荐），低功耗且更私密',
  '室内 3–5 米稳定覆盖，兼顾穿墙与续航',
  '强信号发射，适合较远距离办公环境'
];

Page({
  data: {
    dark: false,
    tab: 0,
    paramSheet: '',
    modeOptions: MODE_OPTIONS,
    speedOptions: SPEED_OPTIONS,

    // 蓝牙与 USB 状态
    bleConnected: false,
    bleName: '',
    serialNumber: '',
    pairingName: '',
    pairingSeconds: 0,
    mtu: 23,
    deviceTx: -1,
    usbReady: false,
    capsLock: false,
    numLock: false,
    statusText: '未连接',
    hotspotState: 'unknown',
    hotspotPending: false,
    hotspotError: '',
    fwVer: '-',
    gbkReady: encoder.hasGbkTable(),

    // 输入面板
    text: '',
    mode: 'word',
    modeLabel: MODE_LABELS.word,
    speed: 1,
    speedLabel: SPEED_LABELS[1],
    charCount: 0,
    etaText: '0秒',
    hintText: MODE_HINTS.word,

    // 文件面板
    fileName: '',
    fileExt: '',
    fileSizeText: '',
    fileCharCount: 0,
    fileEtaText: '0秒',

    // 细线条进度条与运行态
    sendFeedback: {},
    morphActive: false,
    running: false,
    paused: false,
    progDone: false,
    progressPct: 0,
    progressInt: 0,
    progSnip: '准备发送...',

    // 设置
    settingsSheet: '',
    settingsTitles: {
      preferences: '偏好设置',
      devices: '我的绑定设备',
      test: '输入环境自检',
      firmware: '固件与升级'
    },
    cfgMode: 'word',
    cfgModeIdx: 0,
    cfgTx: 0,
    txLabels: ['2 dBm', '5 dBm', '11 dBm'],
    txHint: TX_HINTS[0],
    cfgPass: '',
    showPwd: false,

    // Toast & 蓝牙抽屉
    toastShow: false,
    toastMsg: '',
    toastType: '',
    showBleSheet: false,
    scanning: false,
    showAllBle: false,
    bleDevices: [],
    bleError: '',
    pairingStatus: '',

    // 云绑定设备列表 & 流量主广告预留
    boundDevices: [],
    showBindSheet: false,
    bindSn: '',
    bindError: '',
    adBannerUnitId: ''
  },

  chunks: [],
  fileText: '',
  curIdx: 0,
  syncedInit: false,
  toastTimer: null,
  resetTimer: null,
  progTimer: null,
  progVal: 0,
  chunkStartTs: 0,
  chunkRemainMs: 0,

  onLoad() {
    const savedTheme = wx.getStorageSync(THEME_KEY);
    const dark = savedTheme === 'dark';
    this.setData({ dark });
    this.applyNavTheme(dark);

    const legacy = wx.getStorageSync(LEGACY_RECENT_KEY);
    if (legacy && legacy.deviceId && !wx.getStorageSync(RECENT_KEY)) {
      wx.setStorageSync(RECENT_KEY, { deviceId: legacy.deviceId, name: legacy.name });
    }
    if (legacy) wx.removeStorageSync(LEGACY_RECENT_KEY);

    this.job = Math.floor(Date.now() % 0xffffff00);
    this.pending = null;
    this.visible = false;
    this.closed = false;
    this.autoReconnect = true;
    ble.onMessage = msg => this.handleDeviceMessage(msg);
    ble.onDisconnect = () => {
      this.connectionLost(this.data.running ? '蓝牙已断开，输入已停止' : '蓝牙连接已断开');
      if (this.visible && !this.data.showBleSheet) this.reconnectRecent();
    };

    this.initCloudAndAds();
  },

  async initCloudAndAds() {
    const cached = cloudAuth.getCachedDevices();
    if (cached.length) this.setData({ boundDevices: cached });

    const { devices, adConfig } = await cloudAuth.bootstrap();
    adManager.applyConfig(adConfig);
    if (!this.closed) {
      this.setData({
        boundDevices: devices || [],
        adBannerUnitId: adManager.getBannerUnitId()
      });
    }
    cloudAuth.reportDailyActive();

    // 若通过扫码机身二维码冷启动（?sn=TP2612...），自动引导绑定
    const app = getApp();
    const launchSn = app && app.globalData && app.globalData.launchQuery && app.globalData.launchQuery.sn;
    if (launchSn) {
      app.globalData.launchQuery.sn = '';
      const sn = cloudAuth.extractSnFromCode(launchSn);
      if (sn && !cloudAuth.getCachedCredential(sn)) this.bindBySn(sn);
    }
  },

  onShow() {
    this.visible = true;
    if (this.data.bleConnected) this.syncState();
    else this.reconnectRecent();
  },

  onHide() {
    this.visible = false;
    ble.stopScan();
    clearTimeout(this.stateTimer);
    clearTimeout(this.pauseTimer);
    this.pauseTimer = null;
    this.clearRetry();
    this.stopProgTimer();
  },

  onUnload() {
    this.onHide();
    this.closed = true;
    clearTimeout(this.resetTimer);
    clearTimeout(this.toastTimer);
    this.clearHotspotRequest();
    this.setKeepScreen(false);
    ble.onMessage = null;
    ble.onDisconnect = null;
    ble.disconnect();
  },

  connectionLost(message) {
    const wasRunning = this.data.running;
    clearTimeout(this.stateTimer);
    this.clearHotspotRequest();
    this.resetTyping();
    this.setData({
      bleConnected: false,
      serialNumber: '',
      fwVer: '-',
      deviceTx: -1,
      usbReady: false,
      capsLock: false,
      numLock: false,
      statusText: '未连接',
      hotspotState: 'unknown',
      hotspotPending: false,
      hotspotError: ''
    });
    if (wasRunning) {
      this.showSendFeedback(this.typingSource, message || '蓝牙已断开，输入已停止');
    } else if (message) {
      this.showToast(message, 'err');
    }
  },

  noop() {},

  setKeepScreen(on) {
    wx.setKeepScreenOn({ keepScreenOn: on, fail() {} });
  },

  // ===== 主题切换 =====
  applyNavTheme(dark) {
    wx.setNavigationBarColor({
      frontColor: dark ? '#ffffff' : '#000000',
      backgroundColor: dark ? '#0d0f14' : '#f4f6f9',
      fail() {}
    });
  },

  toggleTheme() {
    const dark = !this.data.dark;
    this.setData({ dark });
    wx.setStorageSync(THEME_KEY, dark ? 'dark' : 'light');
    this.applyNavTheme(dark);
  },

  // ===== Toast =====
  showToast(msg, type = '') {
    clearTimeout(this.toastTimer);
    this.setData({ toastShow: true, toastMsg: msg, toastType: type });
    this.toastTimer = setTimeout(() => this.setData({ toastShow: false }), 2300);
  },

  // ===== 导航与菜单 =====
  swTab(e) {
    const tab = Number(e.currentTarget.dataset.idx);
    this.setData({ tab, paramSheet: '', settingsSheet: '' }, this.scrollToTop);
  },

  scrollToTop() {
    wx.pageScrollTo({ scrollTop: 0, duration: 0, fail() {} });
  },

  openParamSheet(e) {
    if (this.data.showBleSheet) return;
    this.setData({ paramSheet: e.currentTarget.dataset.kind });
  },

  closeParamSheet() {
    this.setData({ paramSheet: '' });
  },

  selectMode(e) {
    const mode = e.currentTarget.dataset.val;
    if (mode === 'win' && !encoder.hasGbkTable()) {
      this.showToast('当前版本未提供 GBK 模式', 'err');
      this.closeParamSheet();
      return;
    }
    this.clearSendFeedback(this.data.tab === 1 ? 'file' : 'input');
    this.setData({
      mode,
      modeLabel: MODE_LABELS[mode],
      paramSheet: '',
      hintText: this.data.running ? this.data.hintText : MODE_HINTS[mode]
    });
    this.refreshAllEtas();
  },

  selectSpeed(e) {
    const speed = Number(e.currentTarget.dataset.val);
    this.setData({ speed, speedLabel: SPEED_LABELS[speed], paramSheet: '' });
    this.refreshAllEtas();
  },

  // ===== 蓝牙抽屉与连接 =====
  openBleSheet() {
    this.setData({ showBleSheet: true, paramSheet: '' });
    if (!this.connecting) this.startBleScan();
  },

  closeBleSheet() {
    ble.stopScan();
    if (this.connecting) {
      this.pairingCancelled = true;
      this.autoReconnect = false;
      ble.disconnect();
    }
    this.setData({ showBleSheet: false, scanning: false, pairingName: '', pairingSeconds: 0, bleError: '' });
  },

  toggleShowAll() {
    if (this.connecting) return;
    this.setData({ showAllBle: !this.data.showAllBle, bleDevices: [] });
    this.startBleScan();
  },

  decorateBleList(list) {
    return (list || [])
      .map(item => Object.assign({}, item, { bound: !!cloudAuth.findBoundByBleName(item.name) }))
      .sort((a, b) => Number(b.bound) - Number(a.bound) || Number(b.isTarget) - Number(a.isTarget) || b.rssi - a.rssi);
  },

  async startBleScan() {
    if (this.connecting) return;
    const token = this.scanToken = {};
    this.setData({ scanning: true, bleDevices: [], bleError: '' });
    try {
      await ble.startScan(list => {
        if (this.scanToken === token) this.setData({ bleDevices: this.decorateBleList(list) });
      }, this.data.showAllBle, 15000, () => {
        if (this.scanToken === token) this.setData({ scanning: false });
      });
    } catch (err) {
      if (this.scanToken !== token) return;
      this.setData({ scanning: false });
      this.showBluetoothError(err);
    }
  },

  showBluetoothError(err) {
    const authorizations = wx.getAppAuthorizeSetting ? wx.getAppAuthorizeSetting() : {};
    const settings = wx.getSystemSetting ? wx.getSystemSetting() : {};
    const device = wx.getDeviceInfo ? wx.getDeviceInfo() : wx.getSystemInfoSync();
    const androidVersion = parseInt((String(device.system).match(/Android\s+(\d+)/i) || [])[1], 10);
    let message, openSettings;
    if (settings.bluetoothEnabled === false) {
      message = '请在手机控制中心或系统设置中打开蓝牙。';
      if (device.platform === 'android') openSettings = wx.openSystemBluetoothSetting;
    } else if (
      authorizations.bluetoothAuthorized === 'denied' ||
      /permission|auth deny/i.test(err && err.errMsg || '')
    ) {
      message = device.platform === 'android' && androidVersion >= 12
        ? '请在系统设置中为微信允许「附近设备」权限。' : '请在系统设置中为微信允许蓝牙权限。';
      openSettings = wx.openAppAuthorizeSetting;
    } else if (device.platform === 'android' && androidVersion < 12 &&
               (settings.locationEnabled === false || authorizations.locationAuthorized === 'denied')) {
      message = '请开启系统定位，并在系统设置中为微信允许位置权限。';
      openSettings = wx.openAppAuthorizeSetting;
    }
    if (!message && Number(err && err.errCode) === 10001) {
      message = '系统蓝牙不可用，请确认蓝牙已开启，并允许微信使用蓝牙。';
      if (device.platform === 'android') openSettings = wx.openSystemBluetoothSetting;
    }
    if (!message) {
      const timeout = Number(err && err.errCode) === 10012;
      const errorText = timeout ? '蓝牙连接超时，请靠近设备重试'
        : (err && err.message) || '蓝牙连接或扫描失败，请重试';
      if (this.data.showBleSheet) this.setData({ bleError: errorText });
      else this.showToast(errorText, 'err');
      return;
    }
    wx.showModal({
      title: '蓝牙不可用', content: message, showCancel: !!openSettings,
      confirmText: openSettings ? '去设置' : '知道了',
      success: res => { if (res.confirm && openSettings) openSettings.call(wx, { fail() {} }); }
    });
  },

  async reconnectRecent() {
    if (!this.autoReconnect || this.reconnecting || this.connecting || this.data.showBleSheet) return;
    if (!cloudAuth.getCachedDevices().length) return;
    const saved = wx.getStorageSync(RECENT_KEY);
    if (!saved || !saved.deviceId) return;
    if (/^AirKey-[A-Za-z0-9]{5}$/i.test(saved.name || '') && !cloudAuth.findBoundByBleName(saved.name)) return;
    this.reconnecting = true;
    try {
      const device = await ble.findRecent(saved);
      if (!device || !this.visible || this.closed || this.data.showBleSheet || !this.autoReconnect) return;
      await this.connectTo(device.deviceId, device.name || saved.name, false);
    } catch (_) {
      // A nearby-device or permission failure is shown when the user opens the connection panel.
    } finally {
      this.reconnecting = false;
    }
  },

  promptBindFirst(content) {
    this.closeBleSheet();
    wx.showModal({
      title: '请先绑定设备',
      content: content || '扫码或输入设备序列号即可绑定。',
      confirmText: '去绑定',
      cancelText: '取消',
      success: res => {
        if (res.confirm) this.setData({ tab: 2, paramSheet: '', settingsSheet: 'devices' }, this.scrollToTop);
      }
    });
  },

  connectBleDevice(e) {
    if (this.connecting || this.data.running) return;
    const { id, name } = e.currentTarget.dataset;
    if (this.data.bleConnected && this.connectedId === id) {
      this.closeBleSheet();
      return;
    }
    if (!cloudAuth.getCachedDevices().length) {
      this.promptBindFirst();
      return;
    }
    if (/^AirKey-[A-Za-z0-9]{5}$/i.test(name) && !cloudAuth.findBoundByBleName(name)) {
      this.promptBindFirst(`${name} 尚未绑定到当前微信。`);
      return;
    }
    this.autoReconnect = false;
    this.connectTo(id, name, true);
  },

  async connectTo(id, name, manual) {
    if (this.connecting) return;
    this.connecting = true;
    this.pairingCancelled = false;
    this.syncedInit = false;
    let showError = manual;
    if (this.data.bleConnected) this.connectionLost();
    if (manual) {
      this.setData({
        pairingName: name,
        pairingSeconds: 0,
        pairingStatus: '正在连接…如手机弹出配对提示，请确认。',
        scanning: false,
        bleError: ''
      });
    }
    try {
      const info = await ble.connect(id, {
        onAuthChallenge: async ({ sn, epoch, nonce }) => {
          if (this.closed || this.pairingCancelled) throw new Error('连接已取消');
          if (manual) this.setData({ pairingStatus: '正在验证设备…' });
          return cloudAuth.solveBleChallenge(sn, epoch, nonce);
        },
        onAwaitingBoot: seconds => {
          if (this.closed || this.pairingCancelled) return;
          showError = true;
          this.setData({
            showBleSheet: true,
            scanning: false,
            pairingName: name,
            pairingSeconds: seconds,
            pairingStatus: '',
            bleError: ''
          });
        }
      });
      if (this.closed || this.pairingCancelled) { await ble.disconnect(); return; }
      this.connectedId = id;
      this.autoReconnect = true;
      wx.setStorageSync(RECENT_KEY, { deviceId: id, name });
      this.setData({
        bleConnected: true, bleName: name, mtu: info.mtu,
        serialNumber: info.sn || this.data.serialNumber,
        statusText: this.data.usbReady ? 'USB 就绪' : '同步状态…',
        showBleSheet: false, scanning: false
      });
      this.syncState();
      cloudAuth.reportDailyActive(info.sn || '');
      cloudAuth.bootstrap().then(({ devices }) => {
        if (!this.closed) this.setData({ boundDevices: devices || [] });
      });
    } catch (err) {
      if (!manual) this.autoReconnect = false;
      if (err && (err.authReason === 'revoked' || err.code === 'NOT_BOUND')) {
        wx.removeStorageSync(RECENT_KEY);
        this.autoReconnect = false;
        cloudAuth.bootstrap().then(({ devices }) => {
          if (!this.closed) this.setData({ boundDevices: devices || [] });
        });
      }
      if (err && err.code === 'NOT_BOUND' && !this.closed && !this.pairingCancelled) {
        if (showError) this.promptBindFirst();
      } else if (showError && !this.closed && !this.pairingCancelled) {
        this.showBluetoothError(err);
      }
    } finally {
      this.connecting = false;
      if (!this.closed) this.setData({ pairingName: '', pairingSeconds: 0, pairingStatus: '' });
    }
  },

  async disconnectBle() {
    this.autoReconnect = false;
    wx.removeStorageSync(RECENT_KEY);
    await ble.disconnect();
    this.connectionLost();
  },

  syncState() {
    clearTimeout(this.stateTimer);
    this.stateTimer = setTimeout(() => this.failConnection('设备状态同步超时'), STATE_TIMEOUT);
    ble.sendJson({ cmd: 'state' }).catch(err => this.failConnection(err.message));
  },

  async failConnection(message) {
    if (!this.data.bleConnected) return;
    this.connectionLost(message);
    await ble.disconnect();
  },

  // ===== 处理 ESP32-S3 推送协议 =====
  handleDeviceMessage(d) {
    const hotspotState = d.hotspot === 1 ? 'on' : (d.hotspot === 0 ? 'off' : '');
    if (d.type === 'hotspot_state') {
      if (hotspotState) this.setData({ hotspotState });
      return;
    }
    if (d.type === 'hotspot_result') {
      if (!this.hotspotRequest || this.hotspotRequest !== d.request) return;
      this.clearHotspotRequest();
      this.setData({
        hotspotState: hotspotState || 'unknown',
        hotspotPending: false,
        hotspotError: d.reason ? (HOTSPOT_ERRORS[d.reason] || '热点切换失败，请重试') : ''
      });
      return;
    }
    if (d.type === 'ack') {
      if (this.data.running && d.job === this.job && this.pending &&
          this.pending.frame.cmd === 'chunk' && d.seq === this.curIdx) this.chunkAcknowledged();
      return;
    }
    if (!['state', 'ready', 'stopped', 'err', 'cfg_saved', 'cfg_error'].includes(d.type)) return;

    const patch = {
      usbReady: !!d.usb,
      capsLock: !!d.caps,
      numLock: !!d.num,
      statusText: d.usb ? 'USB 就绪' : '未接电脑'
    };
    if (hotspotState) patch.hotspotState = hotspotState;
    else if (d.type === 'state') patch.hotspotState = 'unsupported';
    if (d.usb && this.data.sendFeedback.type === 'usb') patch.sendFeedback = {};
    if (d.ver) patch.fwVer = 'v' + d.ver;
    if (this.connectedId && this.data.bleConnected && typeof d.ssid === 'string' &&
        d.ssid && d.ssid !== this.data.bleName) {
      patch.bleName = d.ssid;
      wx.setStorageSync(RECENT_KEY, { deviceId: this.connectedId, name: d.ssid });
    }
    if (typeof d.sn === 'string' && /^[A-Z0-9]{16,18}$/.test(d.sn)) patch.serialNumber = d.sn;
    if (d.tx !== undefined) {
      patch.deviceTx = Number(d.tx);
      patch.cfgTx = patch.deviceTx;
      patch.txHint = TX_HINTS[patch.cfgTx] || '';
    }
    if (!d.active && d.mode in MODE_INDEX && d.type !== 'cfg_error') {
      patch.cfgMode = d.mode;
      patch.cfgModeIdx = MODE_INDEX[d.mode];
    }
    if (!this.syncedInit && d.type === 'state') {
      this.syncedInit = true;
      if (d.mode in MODE_LABELS) {
        patch.mode = d.mode;
        patch.modeLabel = MODE_LABELS[d.mode];
        patch.hintText = MODE_HINTS[d.mode];
      }
      if (d.speed in SPEED_LABELS) {
        patch.speed = Number(d.speed);
        patch.speedLabel = SPEED_LABELS[d.speed];
      }
    }
    this.setData(patch, () => this.refreshAllEtas());

    if (d.type === 'state') {
      clearTimeout(this.stateTimer);
      if (this.data.running && d.job === this.job) this.reconcileJob(d);
    } else if (d.type === 'cfg_saved') {
      this.setData({ cfgPass: '' });
      if (this.data.settingsSheet === 'preferences') this.closeSettingsSheet();
      this.showToast('设置已保存', 'ok');
    } else if (d.type === 'cfg_error') {
      this.showToast(STOP_REASONS[d.reason] || '设置保存失败，请检查密码', 'err');
    } else if (this.data.running && d.job === this.job) {
      if (d.type === 'ready') this.startAcknowledged();
      else this.endTyping(d.reason);
    }
  },

  reconcileJob(state) {
    const cmd = this.pending && this.pending.frame.cmd;
    if (!state.active && !state.restoring && cmd !== 'start') {
      this.endTyping(state.reason || 'idle');
      return;
    }
    if (state.ready && cmd === 'start') {
      this.startAcknowledged();
      return;
    }
    if (cmd === 'chunk' && state.nextSeq === this.curIdx + 1) {
      this.chunkAcknowledged();
      return;
    }
    if (this.pauseTarget === !!state.paused) {
      this.pauseTarget = undefined;
      this.pauseRetries = 0;
      clearTimeout(this.pauseTimer);
    }
    if (this.pauseTarget === undefined) {
      this.applyPause(!!state.paused);
    } else if (this.visible && !this.pauseTimer) {
      this.sendPause();
    }
    if (!this.data.paused && this.pending && !this.retryTimer) {
      this.armRetry(this.pending);
      const chunk = this.chunks[this.curIdx];
      if (this.visible && !this.progTimer && cmd === 'chunk' && chunk) {
        this.startSmoothProgress(chunk, this.chunkRemainMs);
      }
    }
    if (!this.data.paused && !this.pending && this.visible) this.sendNextChunk();
  },

  resetTyping() {
    this.clearRetry();
    this.pending = null;
    this.pauseTarget = undefined;
    clearTimeout(this.pauseTimer);
    this.stopProgTimer();
    clearTimeout(this.resetTimer);
    this.setKeepScreen(false);
    this.progVal = 0;
    this.setData({
      running: false, paused: false, morphActive: false, progDone: false,
      progressPct: 0, progressInt: 0, hintText: MODE_HINTS[this.data.mode]
    });
  },

  showSendFeedback(source, text, type = 'err') {
    this.setData({ sendFeedback: { source, text, type } });
  },

  clearSendFeedback(source) {
    if (this.data.sendFeedback.source === source) this.setData({ sendFeedback: {} });
  },

  endTyping(reason) {
    this.resetTyping();
    if (reason === 'done') {
      this.progVal = 100;
      this.setData({
        morphActive: true, progDone: true, progressPct: 100, progressInt: 100, progSnip: '输入完成'
      });
      const wasEnvTest = this.typingSource === 'test';
      if (wasEnvTest) this.showToast('请检查电脑上是否出现 abc123', 'ok');
      else if (this.data.tab === 2 || (this.data.tab === 1 && !this.data.fileName)) {
        this.showToast('输入完成', 'ok');
      }
      this.resetTimer = setTimeout(() => {
        this.resetTyping();
        if (!wasEnvTest) adManager.maybeShowInterstitialAfterTask();
      }, 1600);
    } else {
      const message = STOP_REASONS[reason] || '设备已停止输入';
      this.showSendFeedback(this.typingSource, message, reason === 'user' ? '' : 'err');
    }
  },

  // ===== 字数与耗时计算 =====
  formatEta(len, speed) {
    const perChar = [0.06, 0.10, 0.17][speed] || 0.10;
    const sec = Math.ceil(len * perChar);
    return sec >= 60 ? `${Math.floor(sec / 60)}分${sec % 60}秒` : `${sec}秒`;
  },

  refreshAllEtas() {
    const { text, speed } = this.data;
    const len = Array.from(text).length;
    const fileLen = Array.from(this.fileText || '').length;
    this.setData({
      charCount: len,
      etaText: this.formatEta(len, speed),
      fileCharCount: fileLen,
      fileEtaText: this.formatEta(fileLen, speed)
    });
  },

  // ===== 输入页交互 =====
  onTextInput(e) {
    const text = e.detail.value;
    try {
      fileParser.checkTextLimit(text);
    } catch (err) {
      this.showSendFeedback('input', err.message);
      return this.data.text;
    }
    this.clearSendFeedback('input');
    const len = Array.from(text).length;
    this.setData({
      text,
      charCount: len,
      etaText: this.formatEta(len, this.data.speed)
    });
  },

  pasteClipboard() {
    wx.getClipboardData({
      success: res => {
        if (!res.data) return this.showToast('剪贴板为空');
        try {
          fileParser.checkTextLimit(res.data);
        } catch (err) {
          return this.showSendFeedback('input', err.message);
        }
        this.clearSendFeedback('input');
        const len = Array.from(res.data).length;
        this.setData({
          text: res.data,
          charCount: len,
          etaText: this.formatEta(len, this.data.speed)
        });
      }
    });
  },

  clearText() {
    this.clearSendFeedback('input');
    this.setData({ text: '', charCount: 0, etaText: '0秒' });
  },

  // ===== 文件页交互（微信对话选 .txt / .docx） =====
  async chooseWechatFile() {
    if (this.data.running) {
      return this.showToast('正在输入中，请先停止当前任务', 'err');
    }
    try {
      wx.showLoading({ title: '读取文档中...', mask: true });
      const parsed = await fileParser.pickAndParseFile();
      wx.hideLoading();
      this.fileText = parsed.text;
      this.clearSendFeedback('file');
      const len = Array.from(parsed.text).length;
      this.setData({
        fileName: parsed.name,
        fileExt: parsed.ext,
        fileSizeText: parsed.sizeText,
        fileCharCount: len,
        fileEtaText: this.formatEta(len, this.data.speed)
      });
    } catch (err) {
      wx.hideLoading();
      if (err && err.errMsg && err.errMsg.includes('cancel')) return;
      this.showSendFeedback('file', (err && err.message) || '无法读取文件，请重选');
    }
  },

  clearFile() {
    if (this.data.running) return this.showToast('正在输入中，请先停止', 'err');
    this.fileText = '';
    this.clearSendFeedback('file');
    this.setData({ fileName: '', fileExt: '', fileSizeText: '', fileCharCount: 0, fileEtaText: '0秒' });
  },

  loadFileToEditor() {
    const fileText = this.fileText;
    if (!fileText || this.data.running) return;

    const load = () => {
      this.clearSendFeedback('input');
      const len = Array.from(fileText).length;
      this.setData({
        text: fileText,
        charCount: len,
        etaText: this.formatEta(len, this.data.speed),
        tab: 0,
        paramSheet: ''
      }, this.scrollToTop);
    };

    if (this.data.text.trim() && this.data.text !== fileText) {
      wx.showModal({
        title: '替换编辑区文字？',
        content: '转入文档会替换当前输入页的文字。',
        confirmText: '替换',
        success: res => { if (res.confirm) load(); }
      });
    } else {
      load();
    }
  },

  // ===== 平滑进度与公用发送引擎 =====
  estimateChunkMs(slice, mode, speed) {
    const ascMs = [22, 30, 42][speed] || 30;
    const cjkMs = mode === 'win'
      ? ([175, 230, 295][speed] || 230)
      : ([215, 250, 390][speed] || 250);

    let ms = 100;
    for (const ch of slice) {
      const cp = ch.codePointAt(0);
      if (cp > 127) {
        if (mode !== 'ascii') ms += cjkMs;
      } else {
        ms += ascMs;
      }
    }
    return Math.max(240, ms);
  },

  stopProgTimer() {
    if (this.progTimer) {
      clearInterval(this.progTimer);
      this.progTimer = null;
    }
  },

  startSmoothProgress(ck, durationMs) {
    this.stopProgTimer();
    const startVal = this.progVal;
    const endVal = Math.min(99.2, ck.endPct);
    const span = Math.max(0.2, endVal - startVal);
    const softCap = startVal + span * 0.92;
    const totalMs = Math.max(180, durationMs);

    this.chunkStartTs = Date.now();
    this.chunkRemainMs = totalMs;

    this.progTimer = setInterval(() => {
      if (!this.data.running || this.data.paused) return;
      const elapsed = Date.now() - this.chunkStartTs;
      let nextVal;
      if (elapsed <= totalMs) {
        nextVal = startVal + (softCap - startVal) * (elapsed / totalMs);
      } else {
        const extra = elapsed - totalMs;
        nextVal = softCap + (endVal - softCap) * (1 - Math.exp(-extra / 1800));
      }

      if (nextVal > this.progVal && nextVal - this.progVal >= 0.2) {
        this.progVal = nextVal;
        this.setData({
          progressPct: Number(nextVal.toFixed(1)),
          progressInt: Math.min(99, Math.floor(nextVal))
        });
      }
    }, 60);
  },

  beginTyping(raw, source) {
    if (this.data.running) return;
    if (!raw || !raw.trim()) {
      return this.showSendFeedback(source, source === 'file' ? '文件没有可输入的文字' : '请先输入或粘贴文字');
    }
    this.clearSendFeedback(source);
    if (!this.data.bleConnected) return this.openBleSheet();
    if (!this.data.usbReady) return this.showSendFeedback(source, '请将设备插入电脑', 'usb');

    try {
      fileParser.checkTextLimit(raw);
    } catch (err) {
      return this.showSendFeedback(source, err.message);
    }
    const environmentTest = source === 'test';
    const mode = environmentTest ? 'ascii' : this.data.mode;
    const speed = environmentTest ? 0 : this.data.speed;
    const rawChunks = encoder.buildChunks(raw, mode, 50);
    if (!rawChunks.some(chunk => chunk.enc.length)) {
      return this.showSendFeedback(source, '当前模式无法输入这些字符，请切换输入模式');
    }
    const chars = Array.from(raw);
    let totalMs = 0;
    const weighted = rawChunks.map((ck, i) => {
      const slice = chars.slice(i * 50, (i + 1) * 50).join('');
      const estMs = this.estimateChunkMs(slice, mode, speed);
      totalMs += estMs;
      return Object.assign({}, ck, { estMs });
    });

    let accMs = 0;
    this.chunks = weighted.map(ck => {
      const startPct = (accMs / totalMs) * 100;
      accMs += ck.estMs;
      const endPct = (accMs / totalMs) * 100;
      return Object.assign(ck, { startPct, endPct });
    });

    this.job = (this.job % 0xffffffff) + 1;
    this.typingSource = source;
    this.pauseTarget = undefined;
    this.curIdx = 0;
    this.progVal = 0;
    this.stopProgTimer();
    clearTimeout(this.resetTimer);
    this.setKeepScreen(true);

    this.setData({
      sendFeedback: {},
      morphActive: true,
      running: true,
      paused: false,
      progDone: false,
      progressPct: 0,
      progressInt: 0,
      progSnip: '准备输入…'
    });
    this.track({ cmd: 'start', mode, speed }, 3000);
  },

  startFromTab(e) {
    const { source } = e.currentTarget.dataset;
    this.beginTyping(source === 'file' ? this.fileText : this.data.text, source);
  },

  startAcknowledged() {
    if (!this.pending || this.pending.frame.cmd !== 'start') return;
    this.clearRetry();
    this.pending = null;
    this.sendNextChunk();
  },

  chunkAcknowledged() {
    this.clearRetry();
    this.stopProgTimer();
    this.pending = null;
    this.curIdx++;
    if (this.visible) this.sendNextChunk();
  },

  sendNextChunk() {
    if (!this.visible || !this.data.running || this.pending || this.data.paused || this.pauseTarget === true) return;
    if (this.curIdx >= this.chunks.length) {
      this.track({ cmd: 'finish' }, 3000);
      return;
    }
    const ck = this.chunks[this.curIdx];
    this.setData({ progSnip: '正在输入：' + ck.preview });
    this.startSmoothProgress(ck, ck.estMs);
    this.track({ cmd: 'chunk', seq: this.curIdx, data: ck.enc }, ck.estMs + 3500);
  },

  clearRetry() {
    clearTimeout(this.retryTimer);
    this.retryTimer = null;
  },

  track(frame, timeout) {
    this.clearRetry();
    this.pending = { frame: Object.assign({ job: this.job }, frame), timeout, retries: 0 };
    this.sendTracked(this.pending);
  },

  async sendTracked(pending) {
    try {
      await ble.sendJson(pending.frame);
      this.armRetry(pending);
    } catch (err) {
      if (this.pending === pending) this.failConnection(err.message);
    }
  },

  armRetry(pending) {
    if (this.pending !== pending || !this.visible || this.data.paused || this.pauseTarget === true) return;
    this.clearRetry();
    this.retryTimer = setTimeout(() => {
      this.retryTimer = null;
      if (this.pending !== pending || this.data.paused || this.pauseTarget === true) return;
      if (pending.retries++ >= ACK_RETRIES) {
        this.failConnection('设备未确认输入，已断开蓝牙并停止任务');
      } else {
        this.sendTracked(pending);
      }
    }, pending.timeout);
  },

  applyPause(paused) {
    if (paused === this.data.paused) return;
    if (paused) {
      this.chunkRemainMs = Math.max(200, this.chunkRemainMs - (Date.now() - this.chunkStartTs));
      this.clearRetry();
      this.stopProgTimer();
      this.setData({ paused: true, progSnip: '已暂停' });
    } else {
      const ck = this.chunks[this.curIdx];
      this.setData({ paused: false, progSnip: ck ? '正在输入：' + ck.preview : '继续输入中…' });
      if (ck && this.pending && this.pending.frame.cmd === 'chunk') {
        this.startSmoothProgress(ck, this.chunkRemainMs);
      }
      if (this.pending) this.armRetry(this.pending);
      else this.sendNextChunk();
    }
  },

  togglePause() {
    if (!this.data.running || (this.pending && this.pending.frame.cmd !== 'chunk')) return;
    this.pauseTarget = this.pauseTarget === undefined ? !this.data.paused : !this.pauseTarget;
    this.pauseRetries = 0;
    this.sendPause();
  },

  sendPause() {
    clearTimeout(this.pauseTimer);
    const target = this.pauseTarget;
    if (!this.data.running || target === undefined || !this.visible) return;
    if (this.pauseRetries++ > ACK_RETRIES) {
      this.failConnection('未收到暂停或继续确认，已停止任务');
      return;
    }
    if (target) this.clearRetry();
    ble.sendJson({ cmd: target ? 'pause' : 'resume', job: this.job })
      .catch(err => this.failConnection(err.message));
    this.pauseTimer = setTimeout(() => this.sendPause(), 1300);
  },

  stopSend() {
    if (!this.data.running) return;
    this.pauseTarget = undefined;
    clearTimeout(this.pauseTimer);
    this.setData({ paused: false });
    this.stopProgTimer();
    this.track({ cmd: 'stop' }, 3000);
  },

  testEnvironment() {
    if (this.data.running) return;
    this.setData({ settingsSheet: 'test' });
  },

  sendEnvironmentTest() {
    if (this.data.settingsSheet !== 'test') return;
    this.closeSettingsSheet();
    this.beginTyping('abc123', 'test');
  },

  // ===== 设置页 =====
  openSettingsSheet(e) {
    const { kind } = e.currentTarget.dataset;
    this.setData({ settingsSheet: kind });
    if (kind === 'firmware' && this.data.bleConnected && this.data.hotspotState !== 'unsupported') {
      ble.sendJson({ cmd: 'hotspot_state' }).catch(() => {});
    }
  },

  closeSettingsSheet() {
    const { settingsSheet } = this.data;
    this.setData({ settingsSheet: '', showPwd: false });
    if (settingsSheet === 'preferences') wx.hideKeyboard({ fail() {} });
  },

  setCfgMode(e) {
    this.setData({
      cfgMode: e.currentTarget.dataset.val,
      cfgModeIdx: Number(e.currentTarget.dataset.idx)
    });
  },

  setCfgTx(e) {
    const cfgTx = Number(e.currentTarget.dataset.val);
    this.setData({ cfgTx, txHint: TX_HINTS[cfgTx] || '' });
  },

  onPassInput(e) {
    this.setData({ cfgPass: e.detail.value });
  },

  togglePwd() {
    this.setData({ showPwd: !this.data.showPwd });
  },

  copySerialNumber() {
    const { serialNumber } = this.data;
    if (serialNumber) wx.setClipboardData({ data: serialNumber });
  },

  clearHotspotRequest() {
    clearTimeout(this.hotspotTimer);
    this.hotspotRequest = null;
  },

  toggleHotspot() {
    const { bleConnected, hotspotState, hotspotPending } = this.data;
    if (!bleConnected || hotspotPending || (hotspotState !== 'off' && hotspotState !== 'on')) return;

    const request = (this.hotspotRequestId || 0) % 0xffffffff + 1;
    this.hotspotRequestId = request;
    this.hotspotRequest = request;
    this.setData({ hotspotPending: true, hotspotError: '' });

    const fail = message => {
      if (this.hotspotRequest !== request) return;
      this.clearHotspotRequest();
      this.setData({ hotspotPending: false, hotspotError: message });
      ble.sendJson({ cmd: 'hotspot_state' }).catch(() => {});
    };
    this.hotspotTimer = setTimeout(() => fail('未收到开关确认，请以当前热点状态为准'), HOTSPOT_TIMEOUT);
    ble.sendJson({ cmd: 'hotspot', request, enabled: hotspotState === 'off' })
      .catch(() => fail('未能发送开关指令，请重试'));
  },

  saveCfg() {
    if (!this.data.bleConnected) return this.showToast('请到「输入」或「文件」页连接蓝牙', 'err');
    if (this.data.running) return this.showToast('请先结束当前输入任务', 'err');
    const pass = this.data.cfgPass.trim();
    if (pass && !/^[ -~]{8,63}$/.test(pass)) {
      return this.showToast('热点密码须为 8–63 位英文字符、数字或符号', 'err');
    }
    ble.sendJson({
      cmd: 'cfg',
      mode: this.data.cfgMode,
      speed: this.data.speed,
      tx: this.data.cfgTx,
      pass: pass || undefined
    }).catch(err => this.showToast(err.message, 'err'));
  },

  // ===== 云端设备绑定 / 换绑与广告容错 =====
  scanBindDevice() {
    wx.scanCode({
      onlyFromCamera: false,
      success: res => {
        const sn = cloudAuth.extractSnFromCode(res.result);
        if (!sn) return this.showToast('未识别到有效的设备序列号', 'err');
        this.bindBySn(sn);
      },
      fail: err => {
        if (err && err.errMsg && err.errMsg.includes('cancel')) return;
        this.manualBindDevice();
      }
    });
  },

  manualBindDevice() {
    if (this.data.showBindSheet) return;
    this.setData({ showBindSheet: true, bindSn: '', bindError: '', paramSheet: '' });
  },

  closeBindSheet() {
    this.setData({ showBindSheet: false, bindSn: '', bindError: '' });
    wx.hideKeyboard({ fail() {} });
  },

  onBindSnInput(e) {
    this.setData({ bindSn: e.detail.value, bindError: '' });
  },

  submitManualBind(e) {
    if (!this.data.showBindSheet || this.data.showBleSheet) return;
    const value = e && e.detail && e.detail.value;
    const sn = cloudAuth.extractSnFromCode(typeof value === 'string' ? value : this.data.bindSn);
    if (!sn) {
      this.setData({ bindError: '请输入正确的 16–18 位序列号' });
      return;
    }
    this.closeBindSheet();
    return this.bindBySn(sn);
  },

  async bindBySn(sn) {
    wx.showLoading({ title: '正在绑定...', mask: true });
    try {
      const res = await cloudAuth.bindDevice(sn);
      wx.hideLoading();
      if (res.code === 0) {
        if (this.data.tab !== 2 || this.data.boundDevices.some(device => device.sn === sn)) {
          this.showToast('设备已绑定', 'ok');
        }
        this.setData({ boundDevices: cloudAuth.getCachedDevices() });
      } else {
        wx.showModal({ title: '无法绑定', content: res.msg || '绑定失败', showCancel: false });
      }
    } catch (_) {
      wx.hideLoading();
      this.showToast('网络异常，请稍后重试', 'err');
    }
  },

  onUnbindTap(e) {
    const { sn, can } = e.currentTarget.dataset;
    if (!can) return;
    wx.showModal({
      title: '确认解绑设备',
      content: `${sn} 解绑后可由其他微信绑定。\n该设备 15 天内不可再次解绑。`,
      confirmColor: '#e5484d',
      confirmText: '确认解绑',
      success: async res => {
        if (!res.confirm) return;
        wx.showLoading({ title: '解绑中...', mask: true });
        try {
          const r = await cloudAuth.unbindDevice(sn);
          wx.hideLoading();
          if (r.code === 0) {
            if (this.data.serialNumber === sn) await this.disconnectBle();
            this.setData({ boundDevices: cloudAuth.getCachedDevices() });
          } else {
            wx.showModal({ title: '无法解绑', content: r.msg || '解绑失败', showCancel: false });
          }
        } catch (_) {
          wx.hideLoading();
          this.showToast('网络异常，请稍后重试', 'err');
        }
      }
    });
  },

  onBannerAdError() {
    this.setData({ adBannerUnitId: '' });
  }
});
