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
  let model,view,zone,byZone,colored,scarce,summary,plan,focusPlots;
  function settings(item) {
    const size=mapSizes.get(String(item.尺寸))?.name;
    const choices=Object.entries(candidates.fields).filter(([k])=>k!=='size').map(([k,key])=>{
      const text=[...form.elements[k].options].find(o=>o.value===String(item[key]))?.text;
      if (k==='rainfall' && +item[key]===4) return `随机降雨（本图${rain[world.atlas.rain]}）`;
      return k==='age' && +item[key]===1?text:`${key}${text}`;
    });
    return [size+item.地图类型,...choices,item.领袖键?`开局预测 · ${item.领袖} · 游戏种子 ${item.游戏种子} · AI ${item.随机AI} · 城邦 ${item.城邦数}${item.仅天然==='1'?' · 隐藏补放':''}`:'天然资源'].join(' · ');
  }
  function fromCandidate(c,radius) {
    const item={地图种子:String(c.seed),地图类型:[...mapTypes].find(([,v])=>v===c.map.script)[0]};
    for (const [k,key] of Object.entries(candidates.fields)) item[key]=String(c.map[k]);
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
      const seed=params.get('atlas');
      if (!/^-?\d+$/.test(seed)) throw Error('地图种子无效');
      const r=params.has('cluster-radius')?Number(params.get('cluster-radius')):undefined;
      if (r!==undefined && (!Number.isInteger(r)||r<1||r>128)) throw Error('扩张半径应为 1 到 128 的整数');
      fromCandidate(candidates.check([{map,seed:+seed,wonders:[],plots:[]}]),r);
    } catch (e) {window.alert('地图参数错误：'+e.message);}
  }
  $('analyzeSeed').onclick=()=>{
    if (!$('first').reportValidity()) return;
    const map={script:$('mapType').value};
    for(const k in candidates.fields) map[k]=+form.elements[k].value;
    if (!form.elements['cluster-radius'].validity.valid) return window.alert('扩张半径请填 1 到 128 的整数。');
    fromCandidate({map,seed:+$('first').value},form.elements['cluster-radius'].value);
  };
  function open() {
    if (!world || active()) return;
    model=new LuxuryLayout(world);
    byZone=[...model.regions].sort((a,b)=>b.singletons-a.singletons||b.potential-a.potential||a.land-b.land);
    view='lands';zone=-1;colored=true;scarce=false;
    const a=world.atlas;
    survey=a.expansion;
    const band=survey.bands.find(b=>b.limit===survey.radius && b.ids.length) || survey.bands.find(b=>b.ids.length);
    bandId=band?.limit??null;regionId=band?.ids[0]??survey.curve.at(-1);
    compareAreas=false;layoutId=8; // 三城、最多两处改良；仅预览，不覆盖手动布局。
    if (previewItem.聚类半径) view='expansion';
    summary=`${a.singletons} 种孤品 · ${a.potential} 种垄断潜力`;
    $('atlasTitle').textContent='大陆与奢侈品  /  '+previewItem.地图种子;
    $('atlasSettings').textContent=settings(previewItem);
    $('atlasPlayers').textContent=world.player<0?'':'▲ 出生单位 / 城邦';
    $('atlasTotals').replaceChildren(...[[model.regions.length,'大陆'],[a.singletons,'陆地孤品'],[a.potential,'垄断潜力']].map(([n,title])=>{
      const el=element('div');el.append(element('strong',n),tag(title));return el;
    }));
    $('atlasColor').setAttribute('aria-pressed','true');$('atlasScarce').setAttribute('aria-pressed','false');
    // 与地形预览共用画布、拖放坐标和单格产出，不再维护第二套六边形投影。
    $('atlasStage').append(canvas);$('atlasReadout').append($('tileInfo'));
    modal.showModal();$('atlasClose').focus({preventScroll:true});
    if (!(selected>=0)) selected=world.player;
    fitMode=true;resizeMap();
    if (view==='expansion') focusArea();
    render();
  }
  function close() {
    if (!model) return;
    modal.close();
    $('mapLegend').before(canvas,$('tileInfo'));
    model=plan=survey=null;
    if (dialog.open && world) {fitMode=true;resizeMap();}
    list.replaceChildren();
  }
  $('viewAtlas').onclick=open;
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
  $('atlasFit').onclick=()=>{zone=-1;render();fitMap();};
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
    const plots=model.regions[id].types.flatMap(t=>t.plots);
    if (!plots.length) model.zones.forEach((r,i)=>{if(r===id) plots.push(i);});
    fitPlots(plots);
  }
  function fitPlots(plots) {
    if (!plots.length) return fitMap();
    const span=world.width*point, points=plots.map(position), xs=points.map(p=>p[0]).sort((a,b)=>a-b), ys=points.map(p=>p[1]);
    let left=xs[0],gap=left+span-xs.at(-1);
    for (let j=1;j<xs.length;j++) if (xs[j]-xs[j-1]>gap) {left=xs[j];gap=xs[j]-xs[j-1];}
    const low=Math.min(...ys),high=Math.max(...ys);
    cx=left+(span-gap)/2;cy=(low+high)/2;
    scale=limit(Math.min(width/(span-gap+10),height/(high-low+9)),fitScale(),38);
    fitMode=false;limitView();scheduleDraw();
  }
  function pick(i) {
    selected=i;
    const here=$('atlasSite'), add=$('atlasAdd');
    $('mapPoint').disabled=$('atlasToStart').disabled=i<0;
    focusPlots=new Set(model.sites.get(i)||[]);
    if (i<0) {
      here.replaceChildren(element('strong','点击地图试坐一座城'),note('滚轮缩放，拖动平移。选中城址后查看三环内的陆地奢侈品。'));
      $('tileInfo').textContent='悬停查看地形、淡水与单格产出';add.disabled=true;return;
    }
    describe(i);
    const placed=model.centers.includes(i), conflict=model.conflict(i), warning=model.warning(i);
    const can=!!(world.tiles[i][8]&16), t=model.plots.get(i);
    const s=model.evaluate([i]);
    add.disabled=!placed && (!can || conflict!==undefined);
    add.textContent=placed?'移出布局':'加入布局';
    const head=can?`${xy(i)}  ${t?'直坐'+label(t):'可坐城'} · 三环 ${s.byType.size} 种 ${s.plots.size} 份 · 可垄断 ${s.count} 种 / 改良 ${s.work} 处`:`${xy(i)}  地形不可坐城`;
    here.replaceChildren(element('strong',head));
    const parts=[...s.byType.values()].map(p=>`${label(p.type)} ${p.plots.length}/${p.type.world} · ${cost(p)}`);
    if (can) {
      const center=view==='expansion' && region()?.center===i && currentTrial()?.cities.length;
      here.append(note(parts.join('　')||(center?'这里是区域中心，不要求在此坐城。点地图上的编号查看规划城址。':'三环内没有可用的陆地奢侈品')));
    }
    if (can && conflict!==undefined && !placed) here.append(tag(`与规划城市 ${xy(conflict)} 相距不足 4 格`,'a-alert'));
    if (warning) here.append(tag(`附近有${warning}出生点`,'a-alert'));
  }
  const cost=p=>p.lack ? `缺 ${p.lack} 份` : p.cost>2 ? `需 ${p.cost} 改（超限）` : p.cost ? `${p.cost} 改` : '直坐达标';
  const plotButton=i=>button(xy(i)+(world.tiles[i][7]?' *':''),()=>locatePlot(i),'a-coord');
  $('atlasToStart').onclick=()=>{
    if (selected<0) return;
    close();pickMapPoint(false);
  };
  $('atlasAdd').onclick=()=>{
    const pos=model.centers.indexOf(selected);
    if (pos>=0) model.centers.splice(pos,1);else model.centers.push(selected);
    view='plan';zone=-1;render();
  };
  function locationLine(t) {
    const box=element('div',null,'a-product');
    const can=t.plots.some(i=>model.sites.has(i)), lack=t.need-t.plots.length;
    const status=lack>0?`缺 ${lack} 份`:(can?'直坐':'')+(t.need>Number(can)?`${can?' + ':''}${t.need-Number(can)} 改`:'');
    box.append(element('b',label(t)),tag(`${t.plots.length}/${t.world} · 需 ${t.need}`),tag(status,'a-cost'));
    const row=element('div',null,'a-wrap');
    for (const i of t.plots) row.append(plotButton(i));
    box.append(row);
    if (t.water) box.append(note(`全图含 ${t.water} 份水上产地，仅计入分母`));
    return box;
  }
  function lands() {
    list.append(note('点大陆看产地。孤品须全球仅一份，垄断潜力含孤品，按每种直坐一份、最多再改良两处独立估算。'));
    for (const r of byZone) {
      const card=element('div',null,'a-card');
      const head=button('',()=>{
        const before=card.getBoundingClientRect().top;
        focusZone(zone===r.id?-1:r.id);
        render(false);
        const now=$('land-'+r.id).getBoundingClientRect().top;
        list.scrollTop+=now-before;
        if (zone===r.id) $('land-'+r.id).scrollIntoView({block:'nearest'});
      },'a-land');
      card.id='land-'+r.id;
      head.setAttribute('aria-expanded',String(zone===r.id));
      const title=element('div',null,'a-line');
      const dot=element('i');dot.style.background=colors[r.id%colors.length];
      title.append(dot,element('b',r.name),tag(`${r.singletons} 孤 · ${r.potential} 垄断`,'a-score'),tag(zone===r.id?'−':'+'));
      head.append(title);
      const goods=element('div',null,'a-wrap');
      for(const t of r.types) goods.append(tag(label(t)+(t.world===1?'':' ×'+t.plots.length),t.world===1?'a-single':'a-plain'));
      if(!r.types.length) goods.append(tag('无陆地奢侈品','a-plain'));
      head.append(goods);card.append(head);
      const wonders=element('div',null,'a-wrap a-wonders');
      for(const [id,i] of r.wonders) wonders.append(button('✦ '+names.get(String(id)),()=>locatePlot(i)));
      if(wonders.childElementCount) card.append(wonders);
      if(zone===r.id) {
        card.append(note(`${r.land} 格陆地 · 本洲 / 全球 · 垄断所需份数`));
        const local=model.localTargets(r);
        if (local.length) {
          const run=button(`试排 ${local.length} 种非孤品各改 1 处`,()=>{
            const result=model.oneEach(r);
            if (!result.centers.length) {
              run.replaceWith(note(result.capped?'达到组合上限，未找到方案。':'只靠本洲目标产地坐城无法各改一处，可在多城布局里另选城址。'));
              return;
            }
            if (model.centers.length && !window.confirm('用本洲试排替换当前临时布局？')) return;
            model.centers=result.centers;zone=-1;view='plan';
            selected=-1;render();fitPlots([...plan.plots]);
          },'a-trial');
          run.title=local.map(label).join('、')+'：每种直坐至只差一份，且最后一份在三环内';
          card.append(run);
        }
        for (const t of r.types) card.append(locationLine(t));
        card.append(button('看本洲单城选址 →',()=>{view='sites';render();},'a-link'));
      }
      list.append(card);
    }
    list.append(note('水上产地不参与选址，但计入全球总数。跨洲奇观在所在各洲分别显示。地图颜色仅用于分区。'));
  }
  // 聚类由 C++ 在同一陆块的所有可坐格上计算。这里只展示证据，不重复排名或推测距离。
  let survey,bandId,regionId,layoutId,compareAreas;
  const region=()=>survey?.regions[regionId];
  const currentTrial=()=>region()?.layouts[layoutId];
  const areaCount=(area,trial)=>trial.work.length+trial.cities.filter(i=>area.plots.includes(i)).length;
  function focusArea() {
    zone=-1;
    if (!region()) return fitMap();
    selected=region().center;
    fitPlots([selected,...region().plots,...currentTrial().cities]);
  }
  function chooseArea(id,band,compare=false) {
    regionId=id;bandId=band;compareAreas=compare;focusArea();render();
  }
  function expansion() {
    const a=region(), candidate=currentTrial();
    if (!a) {
      list.append(note(survey.largest?'孤品所在陆块没有可用的扩张中心。':'本图没有可用的全球陆地孤品。水上资源只计入全球分母。'));
      return;
    }
    const presets=element('div',null,'a-radii');
    for (const {limit,ids,winners,uncertain} of survey.bands) {
      const id=compareAreas?winners[layoutId]:ids[0], area=survey.regions[id];
      const b=button('',()=>chooseArea(id,limit,compareAreas));
      const count=area && compareAreas?areaCount(area,area.layouts[layoutId]):area?.plots.length??0;
      const suffix=uncertain.includes(layoutId)?'+':'';
      b.append(tag(`${limit} 环内`),element('strong',compareAreas?`${count} 种${suffix}`:`${count} 孤`));
      b.disabled=!ids.length;b.setAttribute('aria-pressed',String(bandId===limit));presets.append(b);
    }
    list.append(presets);
    const band=survey.bands.find(b=>b.limit===bandId);
    const choices=band?[...band.ids]:[];
    // 预算优胜区可能与密度榜高度重叠而未展示。切回局部试排时保留它，不冒充最密集区。
    if (band && !compareAreas && !choices.includes(regionId)) choices.push(regionId);
    if (choices.length>1 && !compareAreas) {
      const alt=element('div',null,'a-wrap');
      for(const [index,id] of choices.entries()) {
        const name=index===band.ids.length?'预算选区':index?'备选 '+index:'最密集';
        const b=button(`${name} · ${survey.regions[id].plots.length} 孤`,()=>chooseArea(id,bandId));
        b.setAttribute('aria-pressed',String(regionId===id));alt.append(b);
      }
      list.append(alt);
    }
    const box=element('div',null,'a-region');
    const zones=[...new Set(a.plots.map(i=>model.regions[model.zones[i]]?.name||'未分洲'))];
    const head=element('div',null,'a-line');
    head.append(element('strong',`${a.plots.length} 种孤品 · 最远 ${a.radius} 环`),tag(`同陆块 ${a.landTotal} 孤`,'a-score'));
    box.append(head,note(zones.join(' · ')));
    const links=element('div',null,'a-wrap');
    for (const i of a.plots) {
      const b=button(label(model.plots.get(i)),()=>locatePlot(i),'a-single');b.title=xy(i);links.append(b);
    }
    const actions=element('div',null,'a-line');
    actions.append(button('中心 '+xy(a.center),()=>{focusArea();pick(selected);},'a-coord'),
      button('反查中心附近 →',()=>{pick(a.center);$('atlasToStart').click();},'a-go'));
    box.append(links,actions);list.append(box);
    const curve=element('details',null,'a-frontier');
    curve.append(element('summary',`最小覆盖半径 · 单块陆地最多 ${survey.largest} 孤`));
    const row=element('div',null,'a-wrap');
    for (const id of survey.curve) {
      const option=survey.regions[id];
      const b=button(`${option.plots.length} 孤 / ${option.radius} 环`,()=>chooseArea(id,null));
      b.setAttribute('aria-pressed',String(regionId===id));row.append(b);
    }
    curve.open=bandId===null;curve.append(note('每档都在全图重新选中心。若同一环新增多种，只列覆盖数最多的档。'),row);list.append(curve);
    if (band) {
      const chooseMode=element('div',null,'a-choice');
      for(const global of [false,true]) {
        const b=button(global?'全图按预算选区':'当前区域试排',()=>{
          compareAreas=global;
          if (global) regionId=band.winners[layoutId];
          focusArea();render(false);
        });
        b.setAttribute('aria-pressed',String(compareAreas===global));chooseMode.append(b);
      }
      list.append(chooseMode);
    }
    const partial=compareAreas?band.uncertain.includes(layoutId):candidate.capped;
    const yieldText=`${candidate.cap} 城、合计 ${candidate.budget} 改，${partial?'至少':''}可拿 ${areaCount(a,candidate)} / ${a.plots.length} 种。`;
    list.append(note(yieldText+(compareAreas?'点预算重新选区。':'点预算查看城址。')));
    const grid=element('div',null,'a-budget');
    grid.append(tag('最多'),tag('只直坐'),tag('再改 1 处'),tag('再改 2 处'));
    for (const [k,t] of a.layouts.entries()) {
      if (!t.budget) grid.append(tag(t.cap+' 城'));
      const target=compareAreas?survey.regions[band.winners[k]]:a;
      const amount=areaCount(target,target.layouts[k]);
      const partial=compareAreas?band.uncertain.includes(k):t.capped;
      const b=button(amount+' 种'+(partial?'+':''),()=>{
        layoutId=k;
        if(compareAreas) regionId=band.winners[k];
        focusArea();render(false);
      });
      b.setAttribute('aria-pressed',String(k===layoutId));
      b.setAttribute('aria-label',`${t.cap} 城，最多改良 ${t.budget} 处，${partial?'至少':''}${amount} 种孤品`);
      grid.append(b);
    }
    list.append(grid);
    const bill=element('div',null,'a-receipt');
    bill.append(element('strong',`${candidate.cities.length} 城 · 直坐 ${areaCount(a,candidate)-candidate.work.length} 种 · 改良 ${candidate.work.length} 处`));
    const costs=element('div',null,'a-wrap');
    candidate.cities.forEach((i,j)=>{
      const b=button(`${j+1}. ${a.plots.includes(i)?label(model.plots.get(i)):'城址'} ${xy(i)}`,()=>locatePlot(i),'a-coord');
      costs.append(b);
    });
    for (const i of candidate.work) costs.append(button('改 '+label(model.plots.get(i))+' '+xy(i),()=>locatePlot(i),'a-work'));
    bill.append(costs);
    if (compareAreas?band.uncertain.length:a.layouts.some(t=>t.capped)) bill.append(note('“+”表示搜索达到上限，显示已找到的可行数量，不保证最优。'));
    if (candidate.cities.some(i=>model.warning(i))) bill.append(tag('有规划城址靠近其他文明或城邦的出生点。','a-alert'));
    if (candidate.cities.length) bill.append(button('带入多城布局 →',()=>{
      if (model.centers.length && !window.confirm('用此方案替换当前临时布局？')) return;
      model.centers=[...candidate.cities];view='plan';selected=-1;render();fitPlots([...plan.plots]);
    },'a-link'),note('只带入城址。多城布局会重算三环内全部陆地奢侈品，每种最多改良 2 处。'));
    list.append(bill,note('仅计紫色外框内标出的目标孤品。改良是所有城市的合计上限；按同陆块三环、城心间距至少 4 格计算。中心用于定位，不强制建城；不模拟路线、扩地或抢地。'));
  }
  function sites() {
    const filter=element('select');filter.setAttribute('aria-label','按城市中心所在大陆筛选');
    filter.add(new Option('所有大陆',-1));
    for (const r of byZone) filter.add(new Option(r.name,r.id));
    filter.value=zone;filter.onchange=()=>{focusZone(+filter.value);render();};
    list.append(filter,note('按城心所在洲筛选，三环可跨洲。按达标种数、孤品、少改良优先；相同覆盖和直坐效果只列一个城址。'));
    const ranked=model.best(zone);
    if (!ranked.length) list.append(note('没有三环覆盖陆地奢侈品的可坐城地块。'));
    let offset=0;
    const next=button('查看更多',more,'a-link');
    function more() {
      next.remove();
      for (const {i,s} of ranked.slice(offset,offset+25)) {
        const card=button('',()=>locatePlot(i),'a-card a-site');
        const r=model.regions[model.zones[i]], t=model.plots.get(i);
        const head=element('div',null,'a-line');
        head.append(element('b',xy(i)),tag((r?.name||'')+(world.tiles[i][8]&1?' · 淡水':'')),tag(`${s.count} 垄断 · ${s.work} 改`,'a-score'));
        card.append(head,note([...s.byType.values()].map(p=>(t===p.type?'直坐':'')+label(p.type)+(p.hit?'':'（'+cost(p)+'）')).join('、')));
        if (model.warning(i)) card.append(tag(`附近有${model.warning(i)}出生点`,'a-alert'));
        list.append(card);
      }
      offset+=25;
      if (offset<ranked.length) list.append(next);
    }
    more();
  }
  function layout() {
    const actions=element('div',null,'a-wrap');
    const fill=save=>{model.extend(save);render();fitPlots([...plan.plots]);};
    actions.append(button('少城补齐',()=>fill(false)),button('省改良补齐',()=>fill(true)),button('清空布局',()=>{model.centers=[];render();}));
    list.append(actions,note('保留已选城址，按全图低成本品种贪心补位。城心间距至少 4 格；不模拟路线、扩地、其他玩家抢地或岛屿例外。不是最优解。'));
    const head=element('div',null,'a-summary');
    head.append(element('strong',`${model.centers.length} 城 · ${plan.count} 种达标 · ${plan.work} 处改良`),note(`含 ${plan.singles} 种孤品 · 城心直接控制 ${plan.pressed} 份 · 按产地去重`));
    list.append(head);
    if (!model.centers.length) {list.append(note('在地图或单城选址里选一格，点「加入布局」，也可直接点上方按钮自动试排。'));return;}
    for (const [j,i] of model.centers.entries()) {
      const line=element('div',null,'a-line a-center'), t=model.plots.get(i);
      const del=button('移除',()=>{model.centers.splice(j,1);render(false);},'a-link');
      line.append(button(`${j+1}. ${xy(i)}`,()=>locatePlot(i),'a-coord'),tag(t?'直坐'+label(t):'普通城址'),del);
      if (model.warning(i)) line.append(tag('近'+model.warning(i),'a-alert'));
      list.append(line);
    }
    list.append(element('h3','控制明细'));
    for(const p of [...plan.byType.values()].sort((a,b)=>Number(b.hit)-Number(a.hit)||a.type.world-b.type.world)) {
      const details=element('details',null,'a-supply');
      details.open=p.hit && plan.count<=5;
      const qty=`${p.plots.length}/${p.type.world} · 直坐 ${p.direct} · ${cost(p)}`;
      details.append(element('summary',label(p.type)+'　'+qty));
      const choices=p.plots.filter(i=>!model.centers.includes(i));
      if (p.cost && choices.length) {
        details.append(note('可改良产地（任选 '+Math.min(p.cost,choices.length)+' 处）'));
        for(const i of choices) details.append(plotButton(i));
      }
      for(const i of p.plots.filter(p=>model.centers.includes(p))) details.append(tag('直坐 '),plotButton(i));
      list.append(details);
    }
    if (plan.excess) list.append(note('单种需要超过 2 处改良时不计入达标数。'));
  }
  function render(reset=true) {
    plan=model.evaluate(model.centers);
    $('atlasTabs').lastElementChild.textContent='多城布局'+(model.centers.length?' · '+model.centers.length:'');
    for(const b of $('atlasTabs').children) b.setAttribute('aria-pressed',String(b.dataset.view===view));
    const scroll=list.scrollTop;
    list.replaceChildren();({lands,expansion,sites,plan:layout})[view]();
    list.scrollTop=reset?0:scroll;
    pick(selected);scheduleDraw();
  }
  for(const b of $('atlasTabs').children) b.onclick=()=>{
    view=b.dataset.view;
    if(view==='expansion') focusArea();
    if(view==='plan') {zone=-1;fitPlots([...plan.plots]);}
    render();
  };
  $('atlasCopy').onclick=async()=>{
    const lines=[`地图种子 ${previewItem.地图种子} · ${summary}`,$('atlasSettings').textContent];
    for(const r of byZone) {
      if (!r.types.length) continue;
      const parts=r.types.map(t=>`${label(t)}${t.world===1?'（孤品）':`${t.plots.length}/${t.world}`}`);
      lines.push(`${r.name} · ${r.singletons} 孤 / ${r.potential} 垄断潜力：${parts.join('、')}`+ [...r.wonders.keys()].map(id=>' · '+names.get(String(id))).join(''));
    }
    if (view==='expansion' && region()) {
      const a=region(), t=currentTrial();
      const partial=compareAreas?survey.bands.find(b=>b.limit===bandId).uncertain.includes(layoutId):t.capped;
      lines.push(`扩张中心 ${xy(a.center)}，${a.radius} 环同陆块 ${a.plots.length} 孤：${a.plots.map(i=>label(model.plots.get(i))+xy(i)).join('、')}`,
        `规划 ${t.cities.length} 城 ${t.cities.map(xy).join('、')||'—'}，改良 ${t.work.map(i=>label(model.plots.get(i))+xy(i)).join('、')||'无'}，可拿 ${areaCount(a,t)} 种孤品${partial?'（搜索未穷尽）':''}`);
    }
    if (selected>=0) lines.push($('atlasSite').innerText);
    if(model.centers.length && view!=='expansion') {
      lines.push(`规划 ${model.centers.length} 城：${model.centers.map(xy).join('、')}，达标 ${plan.count} 种，改良 ${plan.work} 处。`);
      for (const p of plan.byType.values()) if (p.hit) {
        const direct=p.plots.filter(i=>model.centers.includes(i));
        const work=p.plots.filter(i=>!model.centers.includes(i)).slice(0,p.cost);
        lines.push(`${label(p.type)}：${direct.length?'直坐 '+direct.map(xy).join('、'):''}${work.length?' 改良 '+work.map(xy).join('、'):''}`);
      }
    }
    lines.push('只算陆地产地，含水上全球分母。潜力按每种直坐一份、至多两改独立估算，不代表实际控制。');
    await copyText(lines.join('\n'),'大陆分析');
    $('atlasCopy').textContent='已复制';setTimeout(()=>$('atlasCopy').textContent='复制战报',1600);
  };
  function base(i,fill) {
    if (!colored) return null;
    const id=model.zones[i], c=id<0?fill:zone<0||zone===id?colors[id%colors.length]:'#dbe1da';
    return c;
  }
  function overlay(visible) {
    const icon=(x,y,txt,color,size)=>{
      const half=txt.length*size*.5+4;
      ctx.fillStyle=color;ctx.beginPath();ctx.roundRect(x-half,y-size*.72,half*2,size*1.44,4);ctx.fill();
      text(txt,x,y,'white',size);
    };
    const a=view==='expansion'?region():null, trial=a?currentTrial():null;
    const marks=[];
    for (const [i,x,y] of visible) {
      if (a) {
        const d=model.distance(a.center,i);
        if (d>a.radius) polygon(vertices,x,y,scale+.4,'#f7faf495');
        if (a.plots.includes(i)) polygon(vertices,x,y,scale*.97,'#ffeff1b8','#74204f',2);
        if (i===a.center) polygon(vertices,x,y,scale*.77,'#feffce','#1d5a4b',2);
      }
      if ((!a || selected!==a.center) && selected>=0 && (world.tiles[selected][8]&16) && model.distance(selected,i)<=3)
        polygon(vertices,x,y,scale,'#fffbd047','#fff7cbac',1);
      if (!a && model.centers.length && plan.plots.has(i)) polygon(vertices,x,y,scale*.92,null,'#144e42',2);
      const t=model.plots.get(i), w=world.tiles[i][5];
      if (w) {
        polygon(vertices,x,y,scale*.95,'#feebac','#ab711c',1);
        if (world.anchors.get(w)===i) {
          const full=scale>=15 && (!a || model.distance(a.center,i)>1);
          marks.push([x,y,full?names.get(String(w)):'✦','#835610',full?11:9]);
        }
      }
      if (t && (!scarce || t.world===1)) {
        const single=t.world===1, color=single?'#712558':'#344754';
        ctx.fillStyle=color;ctx.strokeStyle='white';ctx.lineWidth=1.1;
        const size=limit(scale*.44,3,7);
        if(single) polygon([[0,-1],[1,0],[0,1],[-1,0]],x,y,size*1.32,color,'white',1.2);
        else {ctx.beginPath();ctx.arc(x,y,size*.78,0,2*Math.PI);ctx.fill();ctx.stroke();}
        if (focusPlots.has(i) && scale>9) polygon(vertices,x,y,scale*.86,null,'#fff',2);
        if (scale>=15 || (a?.plots.includes(i) && scale>=10)) marks.push([x,y+scale*.24,label(t)+(world.tiles[i][7]?'*':''),color,limit(scale*.43,10,13)]);
      }
      if (i===world.player || world.rivals.has(i) || world.cities.has(i)) {
        const c=i===world.player?'#b23923':world.rivals.has(i)?'#275489':'#563d77';
        polygon([[0,-1],[.9,.65],[-.9,.65]],x,y-scale*.34,limit(scale*.43,5,11),c,'white',1.1);
      }
      if (a?.center===i) marks.push([x,y+scale*.7,'中心','#174838',10]);
      if (trial?.work.includes(i)) marks.push([x,y-scale*.45,'改','#9d5421',10]);
      const n=(trial?trial.cities:model.centers).indexOf(i);
      if (n>=0) marks.push([x,y-scale*.39,String(n+1),'#115544',scale<11?9:12]);
      if (i===selected) {
        polygon(vertices,x,y,Math.max(scale*.96,7),null,'#16392c',4);
        polygon(vertices,x,y,Math.max(scale*.96,7),null,'#fff7ae',2);
      }
    }
    for (const mark of marks) icon(...mark);
  }
  return {open,close,active,pick,base,overlay,fromURL,fromCandidate};
})();
