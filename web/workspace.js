'use strict';
// 普通筛选的两种操作方式仍使用各自的工作区；转交时只使用结果快照，不读取别页的表单。
const workspaceUI = (() => {
  let active='maps', ordinary='maps', previous='maps', statsOrigin='';
  const frame=$('statsFrame');
  function show(page) {
    closePreview();
    const normal=page==='maps'||page==='plan';
    if (normal) ordinary=page;
    if (page!=='starts') previous=page;
    active=page;
    for (const name of ['maps','plan','stats','starts']) {
      $(name+'Page').hidden=name!==page;
      $(name+'Tab').setAttribute('aria-pressed',String(name===page));
    }
    $('normalTab').setAttribute('aria-pressed',String(normal));
    $('normalModes').hidden=!normal;
    $('modeNote').textContent=ordinary==='plan'?'使用 Agent 生成的完整方案':'筛选开局或天然地图，命中后可继续反查';
    $('toMaps').textContent=previous==='stats'?'返回榜单':previous==='plan'?'返回规则':'返回找图';
    // 已加载的看板只隐藏，不重建，保留滚动、分榜、地图和任务进度。
    if (page==='stats') {
      $('statsGuide').hidden=!!statsOrigin;
      frame.hidden=!statsOrigin;
      if (statsOrigin && !frame.hasAttribute('src')) frame.src=statsOrigin+'/'+location.search+'#'+document.documentElement.dataset.theme;
    } else taskUI.focus(page==='maps'?'scan':page);
    const hash=page==='maps'?'':'#'+page;
    if (location.hash!==hash) history.replaceState(null,'',location.pathname+location.search+hash);
    window.scrollTo(0,0);
  }
  function syncTheme() {
    if (statsOrigin && frame.hasAttribute('src')) frame.contentWindow.postMessage(
      {type:'seedlab:theme',theme:document.documentElement.dataset.theme},statsOrigin);
  }
  function setup(data) {
    new MutationObserver(syncTheme).observe(document.documentElement,{attributes:true,attributeFilter:['data-theme']});
    if (data.discoveryPort) statsOrigin=`http://127.0.0.1:${data.discoveryPort}`;
    $('normalTab').onclick=()=>$(ordinary+'Tab').click();
    $('mapsTab').onclick=()=>show('maps');
    $('toMaps').onclick=()=>$(previous+'Tab').click();
    $('statsTab').onclick=()=>show('stats');
    $('statsTab').disabled=false;
    const live=()=>$('normalLive').hidden=$('mapsLive').hidden && $('planLive').hidden;
    const observer=new MutationObserver(live);
    for(const id of ['mapsLive','planLive']) observer.observe($(id),{attributes:true,attributeFilter:['hidden']});
    live();
    if(location.hash==='#stats') show('stats');
  }
  // 两端端口均由本次启动器绑定。只允许预填或核对一个固定开局，不能启动或控制批量任务。
  window.addEventListener('message',e=>{
    if(!statsOrigin || e.origin!==statsOrigin || e.source!==frame.contentWindow) return;
    if(e.data?.type==='seedlab:theme-ready') syncTheme();
    if(e.data?.type==='seedlab:progress') $('statsLive').hidden=!e.data.running;
    if(active!=='stats') return;
    if(e.data?.type==='seedlab:atlas') {
      try { atlasUI.fromCandidate(candidates.check([e.data.item])); }
      catch(err) { window.alert('无法分析这张图：'+err.message); }
      return;
    }
    if(e.data?.type!=='seedlab:candidates') return;
    try { startPanel.receive(e.data.items,false,e.data.replay===true); }
    catch(err) { window.alert('未能转入出生点查询：'+err.message); }
  });
  return {setup,show,source:()=>active==='starts'?previous:active};
})();

const candidates = (() => {
  const fields={size:'尺寸',temperature:'气温',age:'世界年龄',rainfall:'降雨',sea:'海平面',resources:'资源量',start:'开局',ley:'地脉'};
  function fromRow(item,selection,point) {
    const map={script:mapKey(item),excludedWonders:item.排除奇观||''};
    for (const [key,name] of Object.entries(fields)) {
      if (item[name]==null || item[name]==='') throw Error(`结果缺少「${name}」，请在查出生点页手动核对地图设置。`);
      map[key]=Number(item[name]);
    }
    const source=workspaceUI.source();
    const ids=[item.主奇观编号,item.第二奇观编号].filter(Boolean).map(Number);
    // 有奇观时保留原来的距离语义；规则只命中单格且无奇观时才自动指定该格。
    let plots=[item.目标坐标,item.第二目标坐标].filter(Boolean);
    if (!ids.length && !plots.length && item.命中地块 && !item.命中地块.includes('|')) plots=[item.命中地块];
    if (item.扩张中心) plots=[item.扩张中心];
    if (item.资源中心坐标) plots=[item.资源中心坐标];
    if (point) plots=[point];
    const resourceWindow=!!item.资源中心坐标;
    const label=resourceWindow&&!point?'资源中心':item.扩张中心&&!point?'孤品集中区中心':source==='plan'?'规则筛选':source==='stats'?'统计筛选':'手动筛选';
    return (selection||[item.地图种子]).map(seed=>({seed:+seed,map,source,label,resourceWindow,
      manual:item.scanSnapshot && {params:item.scanSnapshot,leader:item.领袖键,game:item.游戏种子,ai:item.随机AI,minors:item.城邦数},
      excludedCities:item.领袖键?(item.排除城邦||''):undefined,
      wonders:plots.length?[]:ids,plots:plots.map(pair=>pair.split(':').map(Number))}));
  }
  function check(items) {
    if(!Array.isArray(items)||!items.length||items.length>10000) throw Error('请选择 1 至 10,000 张地图。');
    const first=items[0], seen=new Set();
    const map=first.map, size=mapSizes.get(String(map.size));
    if(!size||![...mapTypes.values()].includes(map.script)) throw Error('地图类型或尺寸不受支持。');
    const off=map.excludedWonders||'';
    if(typeof off!=='string' || (off && off.split('|').some(n=>![...names.values()].includes(n)))) throw Error('无法识别自然奇观池。');
    for(const key in fields) {
      const n=map[key];
      if(!Number.isInteger(n) || (key==='ley' ? n<0||n>1 : key!=='size' && (n<1||n>(key==='rainfall'?4:3)))) throw Error('无效的'+fields[key]);
    }
    for(const c of items) {
      if(!Number.isInteger(c.seed)||c.seed< -2147483648||c.seed>2147483647) throw Error('地图种子无效。');
      if(seen.has(c.seed)) throw Error('同图的多个位置请分别查询。');
      seen.add(c.seed);
      if(c.map.script!==map.script||(c.map.excludedWonders||'')!==off||Object.keys(fields).some(k=>c.map[k]!==map[k])) throw Error('地图设置不同，请分批查询。');
      if(!Array.isArray(c.wonders)||!Array.isArray(c.plots)||c.wonders.length+c.plots.length>2 || (c.wonders.length&&c.plots.length)) throw Error('目标格式错误。');
      if(c.wonders.some(id=>!names.has(String(id)))||new Set(c.wonders).size!==c.wonders.length) throw Error('无法识别目标奇观。');
      for(const [x,y] of c.plots) if(!Number.isInteger(x)||!Number.isInteger(y)||x<0||y<0||x>=size.width||y>=size.height) throw Error('目标超出地图。');
      if(c.plots.length!==first.plots.length || c.wonders.join()!==first.wonders.join()) throw Error('目标类型或奇观不同，请分批查询。');
    }
    return first;
  }
  function opening(items,leaders) {
    const c=items[0], o=c.opening;
    if (items.length!==1 || c.source!=='stats' || !o || c.plots.length!==1 || c.map.excludedWonders || c.excludedCities)
      throw Error('复现仅接受一个统计开局和一个目标格。');
    const size=mapSizes.get(String(c.map.size));
    const leader=['随机文明','RANDOM'].includes(o.leader) ? 'RANDOM' :
      leaders.find(l=>l.name===o.leader || l.key===o.leader)?.key;
    const ai=o.ai ?? size.ai, minors=o.minors ?? size.minors;
    const valid=(n,lo,hi)=>Number.isInteger(n) && n>=lo && n<=hi;
    if (!leader || !valid(o.game,-2147483648,2147483647) || !valid(ai,1,size.maxAI) ||
        !valid(minors,0,size.maxMinors) || typeof o.water!=='boolean' || !valid(o.tile,0,size.width*size.height-1))
      throw Error('统计记录的领袖、种子、人数或出生格无效，请核对原方案。');
    return {leader,game:o.game,ai,minors,water:o.water,tile:o.tile};
  }
  return {fields,fromRow,check,opening};
})();

// 单张图或手动选择时共用一对坐标；批量从统计榜转入时按种子绑定，防止重排后错位。
const pointEditor = (() => {
  const controls=['pointX','pointY','pointX2','pointY2'];
  const enabled=()=>$('targetMode').value==='plot';
  const size=()=>mapSizes.get($('startsForm').elements.namedItem('size').value);
  const current=()=>+$('previewSeed').value;
  let points=new Map(), shared=[], multiple=false, dimensions, labels=new Map();
  function reset(entries=[],notes=[]) {
    points=new Map(entries);multiple=points.size>1;
    shared=multiple?[]:entries[0]?.[1]||[];
    labels=new Map(notes);
    $('targetMode').value=entries.length?'plot':'wonder';
  }
  function get(seed=current()) {return multiple ? points.get(seed)||[] : shared;}
  function valid([x,y]) {
    const s=size();
    return Number.isInteger(x)&&Number.isInteger(y)&&x>=0&&x<s.width&&y>=0&&y<s.height;
  }
  function fill() {
    const s=size();
    if(s!==dimensions) {
      dimensions=s;
      for(const [i,id] of controls.entries()) {
        $(id).replaceChildren();options(id,0,(i%2?s.height:s.width)-1,'',i<2?'请选择':'不指定');
      }
    }
    const list=get().flat();
    controls.forEach((id,i)=>{
      const value=list[i], limit=i%2?s.height:s.width;
      $(id).value=Number.isInteger(value) && value>=0 && value<limit ? value : '';
    });
  }
  function change(id) {
    if(!controls.includes(id)) return;
    const [x,y,a,b]=controls.map(k=>$(k).value===''?null:+$(k).value);
    const next=[[x,y]];
    if(a!==null || b!==null) next.push([a,b]);
    if(multiple) points.set(current(),next);else shared=next;
  }
  function warning(seeds) {
    if(!enabled()) return '';
    const count=get().length;
    for(const seed of seeds) {
      const plots=get(seed);
      if(!plots.length || !plots.every(valid))
        return `请在出生点条件中为地图 ${seed} 选择有效的 X、Y 坐标。`;
      if(plots.length!==count) return '同批每张图的目标数量需一致，请切换预览并补全坐标。';
      if(count===2 && plots[0].join()===plots[1].join()) return '主目标和第二目标不能相同。';
    }
    return '';
  }
  function append(body,seeds) {
    if(enabled()) body.set('targets',(multiple?seeds:[seeds[0]]).map(seed=>get(seed).map(p=>p.join(':')).join('+')).join(','));
  }
  function restore(seeds,raw) {
    reset(raw?raw.split(',').map((pair,i)=>[seeds[i],pair.split('+').map(p=>p.split(':').map(Number))]):[]);
  }
  function render(target,second) {
    const plot=enabled();
    controls.forEach(id=>showField(id,plot));
    $('pointNote').hidden=!plot;
    $('pointNote').textContent=multiple?'各图独立定位。切换右侧预览可编辑该图坐标。':'可在大地图点击地块，再选「查此格附近」。多图手动选点时共用坐标。';
    const heading=labels.get(current());
    const values=plot?get().map(p=>valid(p)?`(${p.join(', ')})`:'坐标待补全'):[target,second].filter(Boolean).map(id=>names.get(id));
    $('targetBrief').hidden=!heading && !values.length;
    const distances=[$('startDistance').value,$('startSecondDistance').value];
    const text=values.length?values.map((v,i)=>v+(distances[i]!==''?' ≤ '+distances[i]+' 格':'')).join(' · '):'不限位置';
    const info=element('span');
    if(heading) info.append(element('small','来源：'+heading));
    info.append(text);
    $('targetBrief').replaceChildren(info,element('span','修改目标 ›'));
  }
  function choose(pair,second) {
    const next=enabled()?get().slice():[];
    next[second && next.length?1:0]=pair;
    if(multiple) points.set(current(),next);
    else shared=next;
    $('targetMode').value='plot';
    fill();
  }
  return {reset,fill,change,warning,append,restore,render,enabled,get,valid,choose,clearLabels:()=>labels.clear()};
})();
