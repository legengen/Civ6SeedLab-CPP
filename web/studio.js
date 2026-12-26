'use strict';
// 浮动工具栏只转发操作。运行状态、校验和历史快照继续由各工作区维护。
const studio=(()=>{
  const dock=$('toolDock'),handle=$('moveDock'),settings=$('openSettings'),action=$('dockAction');
  const pages={
    scan:{start:'startButton',stop:'stopButton',live:'mapsLive',label:'开始筛选'},
    starts:{start:'runStarts',stop:'stopStarts',live:'startsLive',label:'开始查询'},
    plan:{start:'runPlan',stop:'stopPlan',live:'planLive',label:'运行方案'}
  };
  let active='scan',ready=false;
  const editor=key=>$(key+'Settings');
  function error(key,text){
    const el=$(key+'DialogError');
    el.textContent=text;el.hidden=!text;
  }
  // 主页面区分待提交设置和历史结果；历史参数仍从「本次条件」读取。
  function summary(){
    if(active==='plan'){$('modeNote').textContent='使用 Agent 生成的完整方案';return;}
    if(active!=='scan'||!ready)return;
    const name=id=>$(id).selectedOptions[0]?.textContent;
    const size=mapSizes.get($('size').value)?.name;
    const mode=schemeUI.count()>1?`${schemeUI.count()} 个方案`:
      [$('scanWithStarts').checked?name('scanLeader'):'只筛地图',names.get($('wonder').value)].filter(Boolean).join(' · ');
    $('modeNote').textContent=['当前设置',size+name('mapType'),mode,`${number(+$('count').value)} 张`].join('  ·  ');
  }
  function sync(){
    const page=pages[active];
    dock.hidden=!ready || !page;
    if(dock.hidden)return;
    const box=editor(active),running=!$(page.live).hidden;
    const target=$(running?page.stop:page.start);
    settings.setAttribute('aria-controls',box.id);
    settings.querySelector('span').textContent=box.getAttribute('aria-label');
    action.disabled=target.disabled;
    action.querySelector('use').setAttribute('href',running?'#pause-icon':'#play-icon');
    action.querySelector('span').textContent=running?target.textContent:active==='scan' && hasTask?'新建筛选':page.label;
    action.title=target.disabled && !running?'请先完成设置':target.textContent.trim();
    dock.dataset.running=String(running);
  }
  function close(key){if(pages[key] && editor(key).open)editor(key).close();}
  function switchPage(page){
    close(active);active=page==='maps'?'scan':page;summary();sync();
  }
  function open(key){
    if(key!==active || !pages[key])return;
    const box=editor(key);
    if(!box.open)box.showModal();
    const tab=box.querySelector('[role=tab][aria-selected=true]');
    (tab || $('planText')).focus({preventScroll:true});
  }
  // 用可用移动范围的比例定位，切换页面、缩放窗口或按钮变宽时始终留在屏幕内。
  const storageKey='seedlab.toolbar.position';
  let position=null,drag=null;
  const bound=x=>Math.max(0,Math.min(x,1));
  function limits(){return [Math.max(1,innerWidth-dock.offsetWidth-24),Math.max(1,innerHeight-dock.offsetHeight-24)];}
  function place(){
    if(!position || dock.hidden)return;
    const [w,h]=limits();
    dock.style.left=Math.round(12+position[0]*w)+'px';
    dock.style.top=Math.round(12+position[1]*h)+'px';dock.style.bottom='auto';
  }
  function move(x,y){
    const [w,h]=limits();position=[bound((x-12)/w),bound((y-12)/h)];place();
  }
  function save(){
    try{if(position)localStorage.setItem(storageKey,JSON.stringify(position));else localStorage.removeItem(storageKey);}catch{}
  }
  function home(){position=null;dock.style.left=dock.style.top=dock.style.bottom='';save();}
  function setup(){
    for(const [key,page] of Object.entries(pages)){
      const box=editor(key),observer=new MutationObserver(sync);
      box.querySelector('.dismiss-editor').onclick=()=>close(key);
      // 只有在遮罩上按下并松开才关闭；框内选择文字拖到框外不关闭。
      let outside=false;
      box.addEventListener('pointerdown',e=>{outside=e.target===box;});
      box.addEventListener('click',e=>{if(outside && e.target===box)close(key);outside=false;});
      for(const id of [page.live,page.start,page.stop])observer.observe($(id),{
        attributes:true,attributeFilter:['hidden','disabled'],subtree:true,childList:true,characterData:true
      });
    }
    for(const btn of document.querySelectorAll('[data-config]'))btn.onclick=()=>open(btn.dataset.config);
    settings.onclick=()=>open(active);
    action.onclick=()=>{
      const page=pages[active];
      if(!$(page.live).hidden)return $(page.stop).click();
      const start=$(page.start);
      // 原生校验必须能把焦点移到无效控件，而不是尝试聚焦已关闭的弹窗。
      if(start.form?.matches(':invalid')){open(active);start.form.reportValidity();return;}
      start.click();
    };
    document.addEventListener('keydown',e=>{
      if((e.ctrlKey||e.metaKey) && e.key===',' && !dock.hidden && !document.querySelector('dialog:modal')){
        e.preventDefault();open(active);
      }
    });
    handle.onpointerdown=e=>{
      if(!e.isPrimary || e.button!==0)return;
      const rect=dock.getBoundingClientRect();
      drag={id:e.pointerId,x:e.clientX-rect.left,y:e.clientY-rect.top};
      handle.setPointerCapture(e.pointerId);
    };
    handle.onpointermove=e=>{if(drag?.id===e.pointerId)move(e.clientX-drag.x,e.clientY-drag.y);};
    handle.onlostpointercapture=e=>{if(drag?.id===e.pointerId){drag=null;save();}};
    handle.ondblclick=home;
    handle.onkeydown=e=>{
      if(e.key==='Home'){e.preventDefault();home();return;}
      const delta={ArrowUp:[0,-1],ArrowDown:[0,1],ArrowLeft:[-1,0],ArrowRight:[1,0]}[e.key];
      if(!delta)return;
      e.preventDefault();const rect=dock.getBoundingClientRect();
      move(rect.left+delta[0]*20,rect.top+delta[1]*20);save();
    };
    try{
      const saved=JSON.parse(localStorage.getItem(storageKey));
      if(Array.isArray(saved)&&saved.length===2&&saved.every(Number.isFinite))position=saved.map(bound);
    }catch{}
    window.addEventListener('resize',place);
    new ResizeObserver(place).observe(dock);
    ready=true;summary();sync();place();
  }
  return {setup,open,close,switchPage,error,summary};
})();
