const AD_DAILY_KEY = 'airkey_interstitial_day_v1';

function getTodayStr() {
  const d = new Date();
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
}

class AdManager {
  constructor() {
    this.cfg = {
      adEnabled: false,
      bannerUnitId: '',
      interstitialUnitId: '',
      rewardedUnitId: '',
      interstitialMaxPerDay: 1
    };
    this.interstitialAd = null;
    this.rewardedAd = null;
  }

  applyConfig(adConfig) {
    if (!adConfig) return;
    this.cfg = Object.assign({}, this.cfg, adConfig);
    this._prepareInterstitial();
  }

  getBannerUnitId() {
    return (this.cfg.adEnabled && this.cfg.bannerUnitId) ? this.cfg.bannerUnitId : '';
  }

  _prepareInterstitial() {
    if (!this.cfg.adEnabled || !this.cfg.interstitialUnitId || this.interstitialAd) return;
    if (typeof wx.createInterstitialAd !== 'function') return;
    this.interstitialAd = wx.createInterstitialAd({ adUnitId: this.cfg.interstitialUnitId });
    this.interstitialAd.onError(() => {});
  }

  // 仅在整段文字输入完成后的安全时机展示，按云端每日上限频控，不打断打字
  maybeShowInterstitialAfterTask() {
    if (!this.cfg.adEnabled || !this.interstitialAd) return;
    const today = getTodayStr();
    const rec = wx.getStorageSync(AD_DAILY_KEY) || { date: '', count: 0 };
    const shown = rec.date === today ? rec.count : 0;
    if (shown >= (this.cfg.interstitialMaxPerDay || 1)) return;

    this.interstitialAd.show().then(() => {
      wx.setStorageSync(AD_DAILY_KEY, { date: today, count: shown + 1 });
    }).catch(() => {});
  }

  // 预留激励视频入口；未开启广告时直接放行
  showRewardedIfNeeded() {
    return new Promise(resolve => {
      if (!this.cfg.adEnabled || !this.cfg.rewardedUnitId || typeof wx.createRewardedVideoAd !== 'function') {
        return resolve({ completed: true, skipped: true });
      }
      if (!this.rewardedAd) {
        this.rewardedAd = wx.createRewardedVideoAd({ adUnitId: this.cfg.rewardedUnitId });
      }
      const onClose = res => {
        this.rewardedAd.offClose(onClose);
        resolve({ completed: !!(res && res.isEnded), skipped: false });
      };
      this.rewardedAd.onClose(onClose);
      this.rewardedAd.show().catch(() => {
        this.rewardedAd.load().then(() => this.rewardedAd.show()).catch(() => {
          this.rewardedAd.offClose(onClose);
          resolve({ completed: true, skipped: true });
        });
      });
    });
  }
}

module.exports = new AdManager();
