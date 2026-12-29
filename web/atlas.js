'use strict';
const atlasUI = (()=>{
  const modal=$('atlasDialog'), list=$('atlasList');
  const active=()=>modal.open;
  const colors=['#edbb81','#8fc9a7','#b6afe2','#e5a7ae','#c7c6ac','#d4ce7b','#b3cab3'];
  const rain=['','干旱','标准','潮湿','随机'];
  const xy=i=>`(${i%world.width}, ${Math.floor(i/world.width)})`;
  const label=t=>resourceNames.get(t.id);
  const tag=(text,cls)=>element('span',text,cls);
  const button=(text,click,cls)=>{
    const b=element('button',text,cls);b.type='button';b.onclick=click;return b;
  };
  const note=text=>element('p',text,'a-note');
  let model,view,zone,byZone,colored,scarce,dist,pending,cluster;
  const pageSize=30;
  const choice=(key,value)=>[...form.elements[key].options].find(o=>o.value===String(value))?.text;
  function settings(item) {
    const size=mapSizes.get(String(item.尺寸))?.name;
    const ignored=ignoredClimate(mapKey(item));
    const choices=Object.entries(candidates.fields).filter(([k])=>k!=='size' && !ignored.includes(k)).map(([k,key])=>{
      const text=choice(k,item[key]);
      if (k==='rainfall' && +item[key]===4) return `随机降雨（本图${rain[world.atlas.rain]}）`;
      return k==='age' && +item[key]===1?text:`${key}${text}`;
    });
    return [size+item.地图类型,...choices,...pools.describe(item),item.领袖键?`预测开局 · ${item.领袖} · 游戏种子 ${item.游戏种子} · AI ${item.随机AI} · 城邦 ${item.城邦数}${item.仅天然==='1'?' · 隐藏补放':' · 最终资源'}`:'天然资源'].join(' · ');
  }
  function fromCandidate(c,radius) {
    const item={地图种子:String(c.seed),地图类型:[...mapTypes].find(([,v])=>v===c.map.script)[0]};
    for (const [k,key] of Object.entries(candidates.fields)) item[key]=String(c.map[k]);
    item.排除奇观=c.map.excludedWonders;
    if (radius) item.聚类半径=radius;
    return openPreview(item,null,true);
  }
  function fromURL() {
    const params=new URLSearchParams(location.search);
    if (!params.has('atlas')) return;
    // 链接只读一张图，不提交任务，也不覆盖当前表单或已保存的扫描参数。
    try {
      const map={script:params.get('map')||'lakes',size:5,temperature:3,age:1,rainfall:3,sea:2,resources:3,start:3,ley:1};
      for (const key in candidates.fields) if (params.has(key)) map[key]=Number(params.get(key));
      map.excludedWonders=(params.get('exclude-wonders')||'').replaceAll(',','|');
      const seed=params.get('atlas');
      if (!/^-?\d+$/.test(seed)) throw Error('地图种子无效');
      const r=params.has('cluster-radius')?Number(params.get('cluster-radius')):undefined;
      if (r!==undefined && (!Number.isInteger(r)||r<1||r>128)) throw Error('聚类半径应为 1 到 128 的整数');
      fromCandidate(candidates.check([{map,seed:+seed,wonders:[],plots:[]}]),r);
    } catch (e) {window.alert('地图参数错误：'+e.message);}
  }
  $('analyzeSeed').onclick=()=>{
    if (!$('first').reportValidity()) return;
    const map={script:$('mapType').value,excludedWonders:$('mapExclusions').value.replaceAll(',','|')};
    for(const k in candidates.fields) map[k]=+form.elements[k].value;
    const radius=schemeUI.clusterRadius();
    if(radius!=null && (!Number.isInteger(+radius)||+radius<1||+radius>128))return window.alert('聚类半径请填 1 到 128 的整数。');
    fromCandidate({map,seed:+$('first').value},radius);
  };
  // 分布只读取已持久化的反查行，不发起新搜索。整个视图固定在同一任务版本和行数快照。
  const parseRow=(columns,line)=>{
    const values=parseCSV(line);
    return Object.fromEntries(columns.map((name,i)=>[name,values[i]]));
  };
  function notice(text='') {
    $('atlasNotice').hidden=!text;$('atlasNotice').textContent=text;
  }
  function cancel() {pending?.abort();pending=null;notice();}
  function begin(message) {
    cancel();pending=new AbortController();notice(message);return pending.signal;
  }
  async function query(task,args,signal,progress) {
    const params=new URLSearchParams({jobId:task.jobId,revision:task.revision,rows:task.rowTotal,...args});
    for (;;) {
      const data=await request('/api/reverse/distribution?'+params,{signal});
      if (data.indexed===data.rowTotal) return data;
      progress?.(`整理出生点 ${number(data.indexed)} / ${number(data.rowTotal)}`);
    }
  }
  async function distribution(task,group,refresh=false) {
    const initial=!active(), trigger=$('showDistribution');
    if (initial) {closePreview();trigger.disabled=true;trigger.textContent='读取出生点…';}
    const signal=begin('正在读取出生点…');
    if (initial) previewRequest=pending;
    try {
      if (refresh || (initial && task.running)) {
        const latest=await request('/api/reverse/status',{signal});
        if (latest.jobId!==task.jobId || latest.revision!==task.revision) throw Error('任务已变更，请从出生方案重新打开分布。');
        task=latest;
      }
      const data=await query(task,group==null?{}:{group},signal,text=>{
        if (initial) trigger.textContent=text;else notice(text);
      });
      const columns=parseCSV(data.header), sample=parseRow(columns,data.sample);
      // 只拿原始地图设置。不能把样例的玩家、奇观目标和最终资源带到聚合图里。
      const item={地图类型:sample.地图类型,地图种子:sample.地图种子,排除奇观:sample.排除奇观};
      for (const name of Object.values(candidates.fields)) item[name]=sample[name];
      const base=await loadPreviewWorld(item,signal);
      if (signal.aborted) return;
      const points=new Map(data.points.map(([x,y,n])=>[y*base.width+x,n]));
      const layer=data.layers.find(l=>l.group===data.group);
      dist={task,columns,base,item,points,layer,tile:-1,rows:[],offset:0,chosen:null};
      const select=$('atlasLayer');
      select.replaceChildren(...data.layers.map(l=>new Option(
        `${l.seed} · 资源${choice('resources',l.resources)} · ${choice('start',l.start)}开局 · 地脉${choice('ley',l.ley)} · ${number(l.count)} 组`,l.group)));
      select.value=layer.group;select.disabled=data.layers.length===1;
      world=base;previewItem=item;selected=-1;
      $('mapBody').hidden=false;
      notice();
      if (initial) open(dist);
      else {view='spawns';zone=-1;setWorld();fitMap();render();}
    } catch (e) {
      if (!signal.aborted) {
        if (initial) window.alert('无法读取出生点分布：'+e.message);
        else notice(e.message);
      }
    } finally {
      if (initial) {trigger.disabled=false;trigger.textContent='出生点分布';}
    }
  }
  $('atlasLayer').onchange=()=>{
    const group=+$('atlasLayer').value;
    $('atlasLayer').value=dist.layer.group;
    distribution(dist.task,group);
  };
  $('atlasRefresh').onclick=()=>distribution(dist.task,dist.layer.group,true);
  async function selectPoint(i,offset=0) {
    if (!dist || !dist.points.has(i)) return;
    const d=dist, signal=begin('正在读取该格的开局设置…');
    try {
      const args={group:d.layer.group,x:i%d.base.width,y:Math.floor(i/d.base.width),offset,limit:pageSize};
      const data=await query(d.task,args,signal);
      if (signal.aborted) return;
      d.tile=i;d.offset=offset;d.rows=data.rows.map(line=>parseRow(d.columns,line));
      view='spawns';zone=-1;cluster=false;selected=i;
      notice();render();
    } catch(e) {if (!signal.aborted) notice(e.message);}
  }
  async function selectOpening(row) {
    const d=dist,signal=begin('正在重建这套开局…');
    try {
      // 即使原查询选择了「仅天然」，核对具体开局时仍显示补偿和清理后的整张资源图。
      const item={...row,仅天然:'0'};
      const opening=await loadPreviewWorld(item,signal);
      if (signal.aborted) return;
      if (opening.player!==d.tile) throw Error('本版预测坐标与历史记录不同，未叠加本局。请重新查询。');
      d.chosen=row;world=opening;previewItem=item;selected=opening.player;
      notice();setWorld();render(false);
    } catch(e) {if (!signal.aborted) notice(e.message);}
  }
  function aggregate(clear) {
    cancel();view='spawns';zone=-1;
    if (clear) {dist.tile=-1;dist.rows=[];dist.offset=0;}
    dist.chosen=null;world=dist.base;previewItem=dist.item;selected=dist.tile;
    setWorld();if (clear) fitMap();render();
  }
  $('atlasReturn').onclick=()=>aggregate(true);
  function setWorld() {
    model=new LuxuryAtlas(world,dist && !dist.chosen ? dist.points.keys() : []);
    byZone=[...model.regions].sort((a,b)=>b.singletons-a.singletons||b.types.length-a.types.length||b.land-a.land);
    cluster=false;
    const a=world.atlas, opening=world.player>=0;
    $('atlasTitle').textContent=(dist?(opening?'单局核对':'玩家出生点分布'):'大陆与奢侈品')+'  /  '+previewItem.地图种子;
    $('atlasSettings').textContent=settings(previewItem);
    $('atlasPlayers').textContent=opening?'▲ 玩家':dist?'▲ 可选出生点':'';
    $('atlasAI').hidden=!opening || !world.rivals.size;
    $('atlasMinors').hidden=!opening || !world.cities.size;
    $('atlasCopy').textContent=opening?'复制开局设置':'复制分布';
    $('atlasReturn').hidden=!(dist && opening);
    $('atlasToStart').hidden=$('atlasAllStarts').hidden=!!dist;
    $('atlasSpawns').hidden=$('atlasTabs').hidden=$('atlasLayers').hidden=!dist;
    const totals=opening ? [[a.singletons,'陆地孤品'],[world.rivals.size,'其他文明'],[world.cities.size,'城邦']] :
      dist ? [[a.singletons,'陆地孤品'],[dist.points.size,'出生位置'],[dist.layer.count,'本层方案']] :
      [[model.regions.length,'大陆'],[a.singletons,'陆地孤品'],[model.plots.size,'陆地奢侈品格']];
    $('atlasTotals').replaceChildren(...totals.map(([n,title])=>{
      const el=element('div');el.append(element('strong',number(n)),tag(title));return el;
    }));
  }
  function open(distribution=null) {
    if (!world || active()) return;
    dist=distribution;view=dist?'spawns':'lands';zone=-1;colored=true;scarce=false;notice();setWorld();
    $('atlasColor').setAttribute('aria-pressed','true');$('atlasScarce').setAttribute('aria-pressed','false');
    $('atlasStage').append(canvas);$('atlasReadout').append($('tileInfo'));
    modal.showModal();$('atlasClose').focus({preventScroll:true});
    if (!(selected>=0)) selected=world.player;
    fitMode=true;resizeMap();
    if (previewItem.聚类半径 && world.atlas.expansion.plots.length) focusCluster();
    render();
  }
  function close() {
    cancel();
    if (!model) return;
    modal.close();
    $('mapLegend').before(canvas,$('tileInfo'));
    model=dist=byZone=null;
    if (dialog.open && world) {fitMode=true;resizeMap();}
    list.replaceChildren();$('atlasLayer').replaceChildren();
  }
  $('viewAtlas').onclick=()=>open();
  function dismiss() {
    // 从普通预览进来要归还画布；单独分析则连同结果行的选中态一起清理。
    if (dialog.open) close();else clearPreview();
  }
  $('atlasClose').onclick=dismiss;
  modal.oncancel=e=>{e.preventDefault();dismiss();};
  $('atlasColor').onclick=()=>{
    colored=!colored;$('atlasColor').setAttribute('aria-pressed',String(colored));scheduleDraw();
  };
  $('atlasScarce').onclick=()=>{
    scarce=!scarce;$('atlasScarce').setAttribute('aria-pressed',String(scarce));scheduleDraw();
  };
  $('atlasFit').onclick=()=>{zone=-1;cluster=false;render();fitMap();};
  $('atlasMinus').onclick=()=>zoom(1/1.35);$('atlasPlus').onclick=()=>zoom(1.35);
  function locatePlot(i) {
    selected=i;fitMode=false;[cx,cy]=position(i);scale=limit(Math.min(width/19,height/13),18,44);
    limitView();pick(i);scheduleDraw();
    if(matchMedia('(max-width:790px)').matches) $('atlasStage').scrollIntoView({block:'center'});
  }
  function focusZone(id) {
    zone=id;
    if (id<0) {fitMap();return;}
    // 在东西循环的最宽空隙切开，避免接缝两侧的产地被缩到整图两端。
    const r=model.regions[id], plots=[...r.positions,...r.types.flatMap(t=>t.plots)];
    if (!plots.length) model.zones.forEach((r,i)=>{if(r===id) plots.push(i);});
    fitPlots(plots);
  }
  function fitPlots(plots) {
    if (!plots.length) return fitMap();
    const span=world.width*point, points=plots.map(position), xs=points.map(p=>p[0]).sort((a,b)=>a-b), ys=points.map(p=>p[1]);
    let left=xs[0],gap=left+span-xs.at(-1);
    if (world.wrapX!==false) for (let j=1;j<xs.length;j++) if (xs[j]-xs[j-1]>gap) {left=xs[j];gap=xs[j]-xs[j-1];}
    const low=Math.min(...ys),high=Math.max(...ys);
    cx=left+(span-gap)/2;cy=(low+high)/2;
    scale=limit(Math.min(width/(span-gap+10),height/(high-low+9)),fitScale(),38);
    fitMode=false;limitView();scheduleDraw();
  }
  function pick(i,click=false) {
    selected=i;
    const here=$('atlasSite');
    $('mapPoint').disabled=$('atlasToStart').disabled=i<0;
    const opening=world.player>=0;
    if (i<0) $('tileInfo').textContent='悬停查看地形、淡水与单格产出';
    else describe(i);
    if (opening) {
      here.replaceChildren(element('strong',`${previewItem.文明} · ${previewItem.领袖} ${xy(world.player)}`),
        note(`游戏种子 ${previewItem.游戏种子} · AI ${previewItem.随机AI} · 城邦 ${previewItem.城邦数} · ${previewItem.仅天然==='1'?'隐藏补放':'* 开局补放'}`));
    } else if (dist) {
      const n=dist.points.get(i);
      here.replaceChildren(element('strong',n?`${xy(i)} · ${number(n)} 组方案`:'点击绿色三角，查看该格的出生方案'),
        note('底图为天然资源。选定一组后才显示该局的其他文明、城邦和最终资源。'));
      if (n && click) selectPoint(i);
    } else {
      const t=model.plots.get(i);
      here.replaceChildren(element('strong',i<0?'先看大陆，再查出生点':`${xy(i)} · ${model.regions[model.zones[i]]?.name||'水域'}`),
        note(t?`${label(t)} · 全球 ${t.world} 份${t.world===1?' · 孤品':''}`:'可反查整张地图，也可选一格限定附近出生。'));
    }
  }
  $('atlasAllStarts').onclick=()=>{
    const [candidate]=candidates.fromRow(previewItem);
    startPanel.receive([{...candidate,plots:[],wonders:[],label:'全图出生点分布'}],true);
  };
  const plotButton=i=>button(xy(i)+(world.tiles[i][7]?' *':''),()=>locatePlot(i),'a-coord');
  $('atlasToStart').onclick=()=>{
    if (selected<0) return;
    close();pickMapPoint(false);
  };
  function focusCluster() {
    const a=world.atlas.expansion;
    zone=-1;cluster=true;selected=a.center;fitPlots([a.center,...a.plots]);
  }
  function lands() {
    const a=world.atlas.expansion;
    if (a.plots.length) {
      const box=element('div',null,'a-summary');
      box.append(element('strong',`孤品集中区 · ${a.actual} 环 ${a.plots.length} 种`),
        note(`在 ${a.radius} 环内比较，同一陆块，跨 ${a.continents} 个大陆。`),
        button(cluster?'返回全图':`定位 ${xy(a.center)}`,()=>{
          if (cluster) {cluster=false;fitMap();} else focusCluster();
          render();
        },'a-link'));
      list.append(box);
    }
    list.append(note('点击大陆展开产地坐标。紫色为全球仅一份的陆地奢侈品，水上资源只计入全球总数。'));
    for (const r of byZone) {
      const card=element('div',null,'a-card');
      const head=button('',()=>{
        const before=card.getBoundingClientRect().top;
        cluster=false;focusZone(zone===r.id?-1:r.id);
        render(false);
        const now=$('land-'+r.id).getBoundingClientRect().top;
        list.scrollTop+=now-before;
        if (zone===r.id) $('land-'+r.id).scrollIntoView({block:'nearest'});
      },'a-land');
      card.id='land-'+r.id;
      head.setAttribute('aria-expanded',String(zone===r.id));
      const title=element('div',null,'a-line');
      const dot=element('i');dot.style.background=colors[r.id%colors.length];
      const starts=dist && !dist.chosen ? ` · ${r.positions.length} 处出生` : '';
      title.append(dot,element('b',r.name),tag(`${r.singletons} 种孤品${starts}`,'a-score'),tag(zone===r.id?'−':'+'));
      head.append(title);
      const goods=element('div',null,'a-wrap');
      for(const t of r.types) goods.append(tag(label(t)+(t.world===1?'':' ×'+t.plots.length),t.world===1?'a-single':'a-plain'));
      if(!r.types.length) goods.append(tag('无陆地奢侈品','a-plain'));
      head.append(goods);card.append(head);
      const wonders=element('div',null,'a-wrap a-wonders');
      for(const [id,i] of r.wonders) wonders.append(button('✦ '+names.get(String(id)),()=>locatePlot(i)));
      if(wonders.childElementCount) card.append(wonders);
      if(zone===r.id) {
        if (r.positions.length) {
          const row=element('div',null,'a-wrap a-local');
          for (const i of r.positions) row.append(button(`▲ ${xy(i)}`,()=>{locatePlot(i);selectPoint(i);},'a-coord'));
          card.append(row);
        }
        card.append(note(`${r.land} 格陆地 · 本洲 / 全球`));
        for (const t of r.types) {
          const box=element('div',null,'a-product');
          const row=element('div',null,'a-wrap');
          for (const i of t.plots) row.append(plotButton(i));
          box.append(element('b',label(t)),tag(`${t.plots.length} / ${t.world} 份`),tag(t.water?`含水上 ${t.water} 份`:''),row);
          if (t.world===1 && world.cityStates.length) {
            const {gap,city}=nearestCity(world,t.plots);
            row.append(button(`${city.name} · ${gap===0?'占据此格':gap+' 格'}`,()=>locatePlot(city.tile),'a-coord'));
          }
          card.append(box);
        }
      }
      list.append(card);
    }
  }
  function spawns() {
    const {task,points,tile,offset,rows,chosen}=dist;
    if (!task.keepAll) list.append(element('p','仅展示已保留的方案。要看完整分布，请选择「保留全部命中」重新查询。','a-warning'));
    if (task.running || task.cancelled || task.error) list.append(note(`${task.running?'查询中':'查询未完成'} · 当前快照共 ${number(task.rowTotal)} 组，刷新可读取新结果。`));
    if (tile<0) {
      list.append(note('按出生坐标合并本层的全部已存方案。点击地图绿点或下方位置，查看可用的文明与种子。'));
      for (const [i,n] of points) {
        const b=button('',()=>{locatePlot(i);selectPoint(i);},'a-point');
        b.append(tag('▲','a-green'),element('b',xy(i)),tag(model.regions[model.zones[i]]?.name||'水域'),tag(`${number(n)} 组`,'a-score'));
        list.append(b);
      }
      return;
    }
    const count=points.get(tile), head=element('div',null,'a-line a-pages');
    head.append(button('‹ 全部位置',()=>aggregate(true),'a-link'),button(xy(tile),()=>locatePlot(tile),'a-coord'),tag(`${number(count)} 组`,'a-score'));
    list.append(head);
    if (chosen) {
      const box=element('div',null,'a-summary');
      box.append(element('strong',`${chosen.领袖} · ${chosen.游戏种子}`),
        note(`当前只显示这组配置的预测开局。${chosen.仅天然==='1'?'原筛选仅统计天然资源，此处包含补放。':''}`),
        button('对照天然资源',()=>aggregate(false),'a-link'));
      list.append(box);
    } else list.append(note('选择下方任一配置，在同一张图上核对该局的其他文明、城邦和最终资源。'));
    if (count>pageSize) {
      const bar=element('div',null,'a-line a-pages');
      const prev=button('上一页',()=>selectPoint(tile,offset-pageSize)), next=button('下一页',()=>selectPoint(tile,offset+pageSize));
      prev.disabled=!offset;next.disabled=offset+pageSize>=count;
      bar.append(prev,tag(`${number(offset+1)}–${number(offset+rows.length)} / ${number(count)}`),next);list.append(bar);
    }
    for (const row of rows) {
      const b=button('',()=>selectOpening(row),'a-opening');
      b.setAttribute('aria-pressed',String(chosen===row));
      b.append(element('strong',`${row.文明} · ${row.领袖}${row.领袖键==='RANDOM'?'（随机）':''}`),
        tag(`游戏种子 ${row.游戏种子}　AI ${row.随机AI} · 城邦 ${row.城邦数}`),
        tag(`资源${choice('resources',row.资源量)} · ${choice('start',row.开局)}开局 · 地脉${choice('ley',row.地脉)}`));
      list.append(b);
    }
  }
  function render(reset=true) {
    for(const b of $('atlasTabs').children) b.setAttribute('aria-pressed',String(b.dataset.view===view));
    const scroll=list.scrollTop;
    list.replaceChildren();(view==='lands'?lands:spawns)();
    list.scrollTop=reset?0:scroll;
    pick(selected);scheduleDraw();
  }
  for(const b of $('atlasTabs').children) b.onclick=()=>{
    cancel();view=b.dataset.view;cluster=false;zone=-1;render();
  };
  $('atlasCopy').onclick=async()=>{
    let value;
    if (world.player>=0) value=startPanel.settings(previewItem,false)+'\n预测出生点 '+xy(world.player);
    else {
      const lines=[`地图种子 ${previewItem.地图种子}`,settings(previewItem)];
      for(const r of byZone) {
        const parts=r.types.map(t=>`${label(t)}${t.world===1?'（孤品）':`${t.plots.length}/${t.world}`} ${t.plots.map(xy).join(' ')}`);
        lines.push(`${r.name} · ${r.singletons} 种孤品：${parts.join('、')||'无陆地奢侈品'}`);
      }
      if (dist) {
        lines.push(`本层已保存 ${number(dist.layer.count)} 组${dist.task.keepAll?'':'（只保留优选）'}`);
        for (const [i,n] of dist.points) lines.push(`${xy(i)} · ${n} 组`);
      }
      value=lines.join('\n');
    }
    const last=previewItem, caption=$('atlasCopy').textContent;
    await copyText(value,caption.slice(2));
    if (last!==previewItem) return;
    $('atlasCopy').textContent='已复制';
    setTimeout(()=>{if(last===previewItem) $('atlasCopy').textContent=world.player>=0?'复制开局设置':'复制分布';},1600);
  };
  function base(i,fill) {
    if (!colored) return null;
    const id=model.zones[i];
    return id<0?fill:zone<0||zone===id?colors[id%colors.length]:'#dbe1da';
  }
  const matches=i=>dist && !dist.chosen ? dist.points.get(i) : 0;
  function overlay(visible) {
    const icon=(x,y,txt,color,size)=>{
      const half=txt.length*size*.5+4;
      ctx.fillStyle=color;ctx.beginPath();ctx.roundRect(x-half,y-size*.72,half*2,size*1.44,4);ctx.fill();
      text(txt,x,y,'white',size);
    };
    const a=cluster?world.atlas.expansion:null;
    const marks=[],players=[];
    for (const [i,x,y] of visible) {
      if (a) {
        if (model.distance(a.center,i)>a.actual) polygon(vertices,x,y,scale+.4,'#f7faf495');
        if (a.plots.includes(i)) polygon(vertices,x,y,scale*.97,'#ffeff1b8','#74204f',2);
        if (i===a.center) polygon(vertices,x,y,scale*.77,'#feffce','#1d5a4b',2);
      }
      const t=model.plots.get(i), [,,,,,w,r,added]=world.tiles[i];
      if (w) {
        polygon(vertices,x,y,scale*.95,'#feebac','#ab711c',1);
        if (world.anchors.get(w)===i) {
          const full=scale>=15;
          marks.push([x,y,full?names.get(String(w)):'✦','#835610',full?11:9]);
        }
      }
      if (t && (!scarce || t.world===1)) {
        const single=t.world===1, color=single?'#712558':'#344754';
        ctx.fillStyle=color;ctx.strokeStyle='white';ctx.lineWidth=1.1;
        const size=limit(scale*.44,3,7);
        if(single) polygon([[0,-1],[1,0],[0,1],[-1,0]],x,y,size*1.32,color,'white',1.2);
        else {ctx.beginPath();ctx.arc(x,y,size*.78,0,2*Math.PI);ctx.fill();ctx.stroke();}
        if (scale>=15 || (a?.plots.includes(i) && scale>=10)) marks.push([x,y+scale*.3,label(t)+(added?'*':''),color,limit(scale*.43,10,13)]);
      } else if (!scarce && world.player>=0 && r>=0 && scale>=20) {
        marks.push([x,y+scale*.32,resourceNames.get(r)+(added?'*':''),added?'#966124':'#4e624b',10]);
      }
      const count=matches(i);
      if (i===world.player || count || world.rivals.has(i) || world.cities.has(i)) {
        const color=i===world.player || count?'#006342':world.rivals.has(i)?'#b73532':'#d66a0b';
        players.push([x,y,color]);
      }
      if (world.siteRanks?.has(i)) polygon(vertices,x,y,scale*.8,null,'#ffcf36',limit(scale*.12,2,5));
      if (i===selected) {
        polygon(vertices,x,y,Math.max(scale*.96,7),null,'#16392c',4);
        polygon(vertices,x,y,Math.max(scale*.96,7),null,'#fff7ae',2);
      }
    }
    for (const mark of marks) icon(...mark);
    // 出生标记最后绘制，避免大地图缩小时被资源名或奇观遮住。
    for (const [x,y,color] of players) {
      const size=limit(scale*.55,4.8,12);
      polygon([[0,-1],[.92,.72],[-.92,.72]],x,y-(scale>14?scale*.32:0),size,color,'white',1.3);
    }
  }
  return {open,close,active,pick,base,overlay,fromURL,fromCandidate,distribution,matches};
})();
