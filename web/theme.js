'use strict';
// 在解析正文前确定配色。仅保存外观偏好，自动换端口时仍能沿用同一台主机的选择。
(() => {
  const root=document.documentElement, system=matchMedia('(prefers-color-scheme: dark)');
  const embedded=window.parent!==window, meta=document.querySelector('meta[name="theme-color"]');
  const dayColor=meta.content;
  const modes=[
    ['system','跟随系统','M4 4h16a1 1 0 0 1 1 1v11a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V5a1 1 0 0 1 1-1ZM12 17v4m-4 0h8'],
    ['light','浅色模式','M16 12a4 4 0 1 1-8 0 4 4 0 0 1 8 0ZM12 2v2m0 16v2M2 12h2m16 0h2M5 5l1.4 1.4M17.6 17.6 19 19M5 19l1.4-1.4M17.6 6.4 19 5'],
    ['dark','黑夜模式','M21 13A9 9 0 0 1 11 3a9 9 0 1 0 10 10Z']
  ];
  // 内嵌统计页首屏读取父页传来的配色。随后由已校验来源的看板桥接消息同步。
  if (embedded) {
    root.dataset.theme=location.hash==='#dark'?'dark':'light';
    return;
  }
  function preference() {
    try { return document.cookie.match(/(?:^|;\s*)seedlab-theme=(light|dark|system)(?:;|$)/)?.[1] || 'system'; }
    catch { return 'system'; }
  }
  let mode=preference();
  const buttons=new Map();
  function render() {
    const dark=mode==='system'?system.matches:mode==='dark';
    root.dataset.theme=dark?'dark':'light';
    meta.content=dark?'#10181d':dayColor;
    for(const [key,button] of buttons) button.setAttribute('aria-pressed',String(key===mode));
  }
  render();
  system.addEventListener('change',render);
  document.addEventListener('DOMContentLoaded',()=>{
    const group=document.getElementById('themeSwitch');
    for(const [key,title,path] of modes) {
      const button=document.createElement('button');
      button.type='button';button.title=title;button.setAttribute('aria-label',title);
      button.innerHTML=`<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="${path}"/></svg>`;
      button.onclick=()=>{
        mode=key;render();
        try { document.cookie=`seedlab-theme=${key}; Path=/; Max-Age=31536000; SameSite=Strict`; }
        catch { /* 当前页的选择不依赖存储成功。 */ }
      };
      buttons.set(key,button);group.append(button);
    }
    render();
  });
})();
