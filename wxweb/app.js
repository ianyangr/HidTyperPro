App({
  onLaunch(options) {
    if (wx.cloud) {
      wx.cloud.init({
        env: 'aizone-d2gbq4o02f3046194', // 例如 cloud1-xxxxxxxx
        traceUser: false
      });
    }
    // 预留扫码直连参数（如 pages/index/index?sn=TP2612...&from=qr），
    // 开通流量主封面广告后，可在「We分析 -> 封面广告播控」对 from=qr 场景免弹广告
    this.globalData = {
      launchQuery: (options && options.query) || {}
    };
  }
});
