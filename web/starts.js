'use strict';
// 天然候选只带入地图；统计开局可按原参数核对一次。批量查询和历史任务始终独立维护。
const startPanel = (() => {
  const panel = $('startsForm');
  const keys = candidates.fields;
  const field = key => panel.elements.namedItem(key);
  const scriptName = () => field('map').selectedOptions[0].text;
  const mapInput = () => ({地图类型:scriptName(),排除奇观:field('exclude-wonders').value.replaceAll(',','|'),...Object.fromEntries(Object.entries(keys).map(([k,v]) => [v,field(k).value]))});
  let entered = false, running = false, stopRequested = false, mapVersion = 0, timer;
  let terrain = null, present = new Set(), best = [];
  let seeds = [], seedWarning = '', ranked = null;
  let leaders=[], checking=null;
  const previewSeed = () => $('previewSeed').value;
  const choiceText = (key,value) => [...field(key).options].find(o=>o.value===value)?.text || '';
  const checks=requirements.editor(true);
  let hemisphere='',autoWater=false;
  function inherit(params={},plot=false) {
    // 坐标反查的目标已经变了，不能把逐格条件套到玩家出生点上。
    autoWater=false;
    const p=plot?{}:requirements.normalize(params,true);
    hemisphere=params.hemisphere||'';
    checks.load(p,true);
    $('keepChecks').checked=!!(p.checks || hemisphere);
  }

  function message(text='') {
    $('startsPageError').textContent=text;$('startsPageError').hidden=!text;
    $('startError').textContent = text;
    $('startError').hidden = !text;
  }
  function updateOptions(changed) {
    syncClimate(panel);
    syncRings(panel,changed);
    const plot=pointEditor.enabled();
    const target=plot?'':field('wonder').value, second=field('second');
    showField('startWonder',!plot);
    if (!plot && (!target || second.value===target)) second.value='';
    pointEditor.render(target,second.value);
    for (const op of second.options) op.disabled=!!target && op.value===target;
    $('startDistance').disabled=!plot&&!target;showField('startSecond',!!target);
    showField('startSecondDistance',!!target||plot);
    $('startSecondDistance').disabled=plot?pointEditor.get().length<2:!second.value;
    if (!target) field('around').value='start';
    showField('startAround',!!target);
    const inherited=checks.includeInherited($('keepChecks').checked);
    $('inheritedFilters').hidden=!hemisphere && !inherited;
    $('inheritedText').textContent=[hemisphere && (hemisphere==='south'?'南半球':'北半球'),
      inherited && `${inherited} 条筛选条件`].filter(Boolean).join(' · ');
    const plan = reversePanel.sync(seeds.length,changed);
    showField('startGap',(plot||!!target) && plan.cities.some(n=>n>0));
    refreshChoices(panel);
    $('fixedNote').textContent = !seeds.length ? '可粘贴种子清单，重复的种子只查一次。' : seeds.length===1 ?
      '将从起始游戏种子连续查询，可在「保留方案」中选择全部命中。' :
      `共 ${number(seeds.length)} 张地图，已去重。所有地图共用同一套地图设置。`;
    // 单图缺失目标时保留原选择并阻止提交，不能悄悄放宽为不限距离。
    const missing=terrain && !plot && seeds.length===1 ?
      [target,second.value].filter(id=>id && !present.has(id)).map(id=>names.get(id)) : [];
    const poolWarning=pools.sync(panel,plan.cities);
    const checkWarning=checks.warning();
    const warning = poolWarning || seedWarning || pointEditor.warning(seeds) || checkWarning ||
      (missing.length ? `本图没有${missing.join('、')}，请改选目标或核对地图设置。` : '') ||
      plan.warning || '';
    $('startWarning').textContent = warning;
    $('startWarning').hidden = !warning || running;
    $('runStarts').disabled = !terrain || running || !!checking || !!warning;
    $('runStarts').textContent = running ? '正在查询…' : ranked ? '按当前条件新建' : '开始查询';
    $('fixedAtlas').disabled = $('viewFixed').disabled = $('viewMini').disabled = !terrain;
    if (!ranked && !running) $('queryCount').textContent = `0 / ${number(plan.total)} 组`;
    if (terrain) {
      $('startHint').textContent = plot?'以金色标记格计算六角距离，不换算移动回合。坐标不作为资源统计中心。':seeds.length>1 ? '多图可选全部奇观。缺少所选奇观的地图会跳过。' :
        `本图共 ${present.size} 座奇观` + (missing.length ? '，请核对目标。' : target ? '，金色标记为主奇观。' : '，可选择一座来比较距离。');
    }
  }
  // 缩略图直接读取预览接口的图层。世界坐标从南向北递增，屏幕行号则相反。
  function drawTerrain() {
    const canvas = $('miniMap'), context = canvas.getContext('2d');
    context.clearRect(0,0,canvas.width,canvas.height);
    if (!terrain) return;
    const {width:w,height:h,tiles} = terrain, r = Math.min(716/((w+1)*point),382/(h*stepY+1));
    const pos = i => {
      const y = Math.floor(i/w);
      return [370+(i%w+.5*(y&1)-w/2+.25)*point*r,205+((h-1)/2-y)*stepY*r];
    };
    const marked = new Map();
    tiles.forEach(([b,e,f,lake,,wonder],i) => {
      const [x,y] = pos(i);
      let fill = terrainColors[lake?7:b];
      if (e === 2) fill = '#87887a';
      else if (f === 5 || f === 6) fill = e === 1 ? '#337253' : '#4c865d';
      else if (f === 3) fill = '#daedef';
      else if (b >= 2 && e === 1) fill = ['#8eaf72','#bba972','#d1b67e','#91a58d','#dce3ec'][b-2];
      context.beginPath();
      for (const [dx,dy] of vertices) context.lineTo(x+dx*(r+.34),y+dy*(r+.34));
      context.closePath();context.fillStyle=fill;context.fill();
      if (wonder && !marked.has(wonder)) marked.set(wonder,i);
    });
    if(pointEditor.enabled()) {
      for(const [a,b] of pointEditor.get()) {
        if(a==null || b==null || a>=w || b>=h) continue;
        const [x,y]=pos(b*w+a);
        context.beginPath();context.arc(x,y,15,0,Math.PI*2);context.fillStyle='#ffcf57';context.fill();
        context.strokeStyle='#664307';context.lineWidth=3;context.stroke();
        context.beginPath();context.arc(x,y,5,0,Math.PI*2);context.fillStyle='#664307';context.fill();
      }
      return;
    }
    const target = +field('wonder').value;
    for (const [id,i] of [...marked].sort(([a],[b]) => (a===target)-(b===target))) {
      const [x,y] = pos(i), main = id===target;
      context.beginPath();context.arc(x,y,main?13:6,0,Math.PI*2);
      context.fillStyle=main?'#ffd266':'#fffdeb';context.fill();
      context.strokeStyle=main?'#744300':'#355349';context.lineWidth=main?4:2;context.stroke();
      if (main) {
        context.beginPath();context.arc(x,y,20,0,Math.PI*2);
        context.strokeStyle='#fffbd7';context.lineWidth=3;context.stroke();
      }
    }
  }
  function fixedPreview() {
    if (!previewSeed()) return;
    if (ranked?.snapshot && !ranked.changed) return openPreview({...best[0],fixed:true});
    const plot=pointEditor.enabled(), [first,second]=plot?pointEditor.get().map(p=>pointEditor.valid(p)?p:null):[];
    openPreview({...mapInput(),fixed:true,地图种子:previewSeed(),主奇观编号:plot?'':field('wonder').value,
      第二奇观编号:plot?'':field('second').value,目标坐标:first?.join(':'),第二目标坐标:second?.join(':'),计水上:$('startWater').checked?'1':'0'});
  }
  function readSeeds(keepPreview=false) {
    const parsed = parseSeedList($('fixedMap').value);
    seeds = parsed.seeds;seedWarning = parsed.warning;
    const previous = previewSeed();
    $('previewPicker').hidden = seeds.length<2;
    $('previewSeed').replaceChildren(...seeds.map((seed,i)=>new Option(`${i+1} / ${seeds.length} · ${seed}`,seed)));
    if (keepPreview && previous && seeds.includes(+previous)) $('previewSeed').value=previous;
  }
  function climateText(script, labels) {
    const skipped = ignoredClimate(script);
    const parts = {temperature:`气温${labels[1]}`,age:`世界年龄${labels[2]}`,rainfall:`降雨${labels[3]}`,sea:`海平面${labels[4]}`};
    return Object.entries(parts).filter(([k])=>!skipped.includes(k)).map(([,v])=>v);
  }
  // 只核对统计里的一个开局。单图接口不创建任务，不读写批量查询的分页、历史或断点。
  function checkOpening(settings,opening,data) {
    const {leader,game,ai,minors,water,tile}=opening;
    const s=data.opening;
    if (!s || s.seed!==+settings.地图种子 || s.game!==game || s.leader!==leader || s.ai!==ai ||
        s.minors!==minors || data.map!==mapKey(settings)) throw Error('本机返回的开局参数与统计记录不同。');
    const w=data.width, x=tile%w, y=Math.floor(tile/w);
    if (data.player!==tile)
      throw Error(`统计出生格 (${x}, ${y})，本机预测 (${data.player%w}, ${Math.floor(data.player/w)})，请核对引擎版本。`);
    const [a,b]=opening.target;
    const distance=t=>LuxuryAtlas.hexDistance(w,t,b*w+a,data.wrapX);
    return {...settings,游戏种子:String(game),领袖键:leader,文明:s.civilization,领袖:s.name,
      随机AI:String(ai),城邦数:String(minors),出生X:String(x),出生Y:String(y),玩家回退:String(s.fallback),
      计水上:String(+water),资源中心:'出生点',起始环:'1',结束环:'3',资源总数:String(s.total),
      奢侈数:String(s.lux),马数:String(s.horses),资源明细:s.detail,目标坐标:`${a}:${b}`,距目标:String(distance(tile)),
      目标距最近城邦:data.cities.length ? String(Math.min(...data.cities.map(distance))) : ''};
  }
  function cancelCheck() {
    if (checking) {checking=null;$('queryState').textContent='等待查询';}
    if (ranked?.snapshot) ranked.changed=true;
  }
  function refreshMap(delay=0,opening=null) {
    const version = ++mapVersion;
    checking=opening;
    clearTimeout(timer);
    terrain = null;
    pointEditor.fill();updateOptions();drawTerrain();
    const seed = previewSeed();
    const labels = Object.keys(keys).map(k => field(k).selectedOptions[0].textContent);
    const meta = [labels[0],...climateText(field('map').value,labels),`资源${labels[5]}`,`${labels[6]}开局`,`地脉${labels[7]}`];
    if(field('exclude-wonders').value) meta.push('自选奇观池');
    $('fixedMeta').replaceChildren(...meta.map(text=>element('span',text)));
    $('fixedType').textContent = `${scriptName()} · 地图种子`;
    $('fixedSeed').replaceChildren(seed ? seedButton(seed,'地图种子') : '—');
    $('startHint').textContent = seed ? '正在读取本图奇观…' : '请填写有效的地图种子。';
    $('startWonder').disabled=$('startSecond').disabled=true;
    if (!seed) return;
    const body = new URLSearchParams({map:field('map').value,first:seed,count:'1'});
    for (const k in keys) body.set(k,field(k).value);
    if(field('exclude-wonders').value) body.set('exclude-wonders',field('exclude-wonders').value);
    const snapshot=opening && {...mapInput(),地图种子:seed};
    if (opening) {
      const {leader,game,ai,minors,water}=opening;
      for (const [k,v] of Object.entries({leader,game,ai,minors,water:+water,around:'start',from:1,radius:3})) body.set(k,v);
    }
    timer = setTimeout(async () => {
      try {
        const data = await request('/api/preview',{method:'POST',body});
        if (version !== mapVersion) return;
        terrain = data;
        present = new Set(data.tiles.map(tile=>tile[5]).filter(Boolean).map(String));
        // 多图清单不能根据预览中的某一张图删掉其他地图的目标奇观。
        for (const [select,label] of [[$('startWonder'),'不限奇观'],[$('startSecond'),'不指定']]) {
          const target = select.value;
          select.replaceChildren(new Option(label,''));
          for (const [id,name] of names) if (seeds.length>1 || present.has(id)) select.add(new Option(name,id));
          if (target && seeds.length===1 && !present.has(target)) select.add(new Option(`${names.get(target)}（本图缺少）`,target));
          select.value=target;
        }
        $('startWonder').disabled=false;
        updateOptions();drawTerrain();
        if (opening && checking===opening) {
          const row=checkOpening(snapshot,opening,data);
          checking=null;
          best=[row];ranked={snapshot:true,rowTotal:1};
          $('queryState').textContent='统计开局已复现';
          $('queryCount').textContent=`${row.领袖} · 出生 (${row.出生X}, ${row.出生Y})`;
          $('queryBar').style.width='100%';
          render();updateOptions();
          if (!$('startsPage').hidden && matchMedia('(max-width:790px)').matches) $('startsWorkspace').scrollIntoView();
        }
      } catch (err) {
        if (version !== mapVersion || (opening && checking!==opening)) return;
        if (opening) {
          checking=null;$('queryState').textContent='统计开局未能复现';
          message('复现失败：'+err.message);updateOptions();return;
        }
        $('startHint').textContent = '地图载入失败';message(err.message);
      }
    }, delay);
  }
  function setTargets(main='',second='') {
    for (const [select,value] of [[$('startWonder'),main],[$('startSecond'),second]]) {
      select.replaceChildren(new Option('不限',''));
      if (value) {select.add(new Option(names.get(value),value));select.value=value;}
    }
  }
  function open(item,selection,point) {
    if (item) {
      try {receive(candidates.fromRow(item,selection,point));}
      catch (err) {window.alert('未能转入出生点查询：'+err.message);}
      return;
    }
    workspaceUI.show('starts');
    if (entered || running) return;
    entered=true;
    for (const key in keys) field(key).value=form.elements.namedItem(key).value;
    field('map').value=$('mapType').value;
    field('exclude-wonders').value=$('mapExclusions').value;
    setTargets();readSeeds();refreshMap();
  }
  function receive(items,allStarts=false,replay=false) {
    const first=candidates.check(items);
    const opening=replay ? candidates.opening(items,leaders) : null;
    const manual=first.source==='maps' && !allStarts && first.manual;
    workspaceUI.show('starts');
    if (running) {message('当前查询还在进行，请等待完成或暂停后再换图。');return;}
    cancelCheck();
    entered=true;message();showPanel('queryOptions');
    for(const key in keys) field(key).value=first.map[key];
    field('map').value=first.map.script;
    field('exclude-wonders').value=(first.map.excludedWonders||'').replaceAll('|',',');
    if (first.excludedCities!=null || first.source==='stats')
      field('exclude-city-states').value=(first.excludedCities||'').replaceAll('|',',');
    $('fixedMap').value=items.map(c=>c.seed).join('\n');
    setTargets(...first.wonders.map(String));
    if(pointEditor.enabled()) $('startDistance').value=$('startSecondDistance').value=$('startGap').value='';
    const plots=first.plots.length?items.map(c=>[c.seed,c.plots]):[];
    inherit(manual?manual.params:{},!!plots.length);
    pointEditor.reset(plots,items.map(c=>[c.seed,c.label]));
    if(first.source==='stats'||plots.length||allStarts||manual) {
      // 不把之前任务的资源重抽、城邦门槛和预筛悄悄带到统计样本上。
      for(const box of panel.querySelectorAll('#autoLevels input,#autoStarts input,#autoLey input,#preFilter')) box.checked=false;
      $('startGap').value=$('startSecondDistance').value='';
      $('startDistance').value=plots.length?'3':'';
      $('prefer').value='distance';
      field('around').value='start';
    }
    if (allStarts || opening || manual || first.resourceWindow) {
      // 从大陆图进入时，保留领袖、人数和游戏种子范围，不把上一轮局部筛选带到全图。
      field('report-luxury').value='';
      field('from').value='1';field('radius').value='3';
      field('max-improvements').value='2';
      $('startNatural').checked=$('startWater').checked=false;
      $('keep').value=allStarts||opening?'all':'1';
    }
    if (manual) {
      // 复用命中行和原始任务，不从可能已修改的找图表单读取。多图浮动时不能套用首图的 AI 数。
      reversePanel.syncSize();
      const {params,leader,game,ai,minors}=manual;
      $('leaderMode').value=leader==='RANDOM'?'random':'some';
      $('leaderKeys').value=leader==='RANDOM'?'':leader;
      $('firstGame').value=game;
      const flex=items.length>1 && !!params.flex;
      $('aiMode').value=flex?'2':'0';$('cityMode').value='0';
      $('startAI').value=flex?(params.ai||''):ai;$('startMinors').value=minors;
      $('lockPlayer').checked=false;
      $('startWater').checked=requirements.flag(params.water);$('startNatural').checked=requirements.flag(params.natural);
      // 坐标反查只要求靠近目标；不得把目标窗口的资源门槛误加在玩家出生格上。
      if (!plots.length) {
        field('report-luxury').value=params['monopoly-resource']||'';
        for (const key of ['around','from','radius','max-improvements','max-distance','second-distance','min-city-gap']) {
          if (params[key]!=null) field(key).value=params[key]==='any'?'':params[key];
        }
      }
    }
    if (opening) {
      reversePanel.syncSize();
      $('leaderMode').value=opening.leader==='RANDOM'?'random':'some';
      $('leaderKeys').value=opening.leader==='RANDOM'?'':opening.leader;
      $('firstGame').value=opening.game;$('games').value='1';
      $('aiMode').value=$('cityMode').value='0';
      $('startAI').value=opening.ai;$('startMinors').value=opening.minors;
      $('lockPlayer').checked=false;$('startWater').checked=opening.water;
      $('startDistance').value='';opening.target=first.plots[0];
      taskUI.update('starts',null);resetOutput();
      $('queryState').textContent='正在核对统计开局…';
    } else if (ranked && !ranked.snapshot) $('queryState').textContent='地图已切换 · 下方为上次结果';
    else resetOutput();
    readSeeds();refreshMap(0,opening);
    if (!opening) studio.open('starts');
  }
  async function setup(data) {
    leaders=data.leaders;
    checks.load();
    for (const key in keys) {
      const label = form.elements.namedItem(key).parentElement.cloneNode(true);
      label.querySelector('select').removeAttribute('id');
      $('fixedSettings').append(label);
    }
    for (const id of ['startDistance','startSecondDistance','startGap']) options(id,0,128,' 格','不限');
    reversePanel.setup(data);
    $('startsTab').onclick = () => open();
    $('knownMap').onclick = () => {open();showPanel('queryOptions');studio.open('starts');};
    $('targetBrief').onclick=()=>{showPanel('startFilters');$('startFilters').scrollTop=0;};
    $('viewMini').onclick = $('viewFixed').onclick = fixedPreview;
    $('fixedAtlas').onclick = () => openPreview({...mapInput(),fixed:true,地图种子:previewSeed()},null,true);
    $('showDistribution').onclick = () => atlasUI.distribution(ranked);
    $('previewSeed').onchange = () => {
      refreshMap();
      if (dialog.open) fixedPreview();
    };
    $('stopStarts').onclick = async () => {
      stopRequested = true;
      $('stopStarts').disabled = true;
      $('stopStarts').textContent = '正在暂停…';
      try {await reversePanel.stop();}
      catch (err) {
        message(err.message);stopRequested=false;
        $('stopStarts').disabled=false;$('stopStarts').textContent='暂停查询';
      }
    };
    panel.addEventListener('input', e => {
      if (checking) {cancelCheck();updateOptions();}
      if (e.target.id==='fixedMap') {closePreview();pointEditor.clearLabels();readSeeds(true);refreshMap(180);}
      if (e.target.id==='games'||e.target.closest('#startCheckRows')) updateOptions();
    });
    panel.addEventListener('change', e => {
      cancelCheck();
      if(e.target.name==='water')autoWater=false;
      if(e.target.name==='report-luxury') {
        // 只撤销自动勾选，不覆盖玩家主动选择的水上统计。
        if(autoWater)$('startWater').checked=false;
        autoWater=requirements.sea(e.target.value) && !$('startWater').checked;
        if(autoWater)$('startWater').checked=true;
      }
      pointEditor.change(e.target.id);
      if (e.target.name==='wonder'||e.target.id==='targetMode'||e.target.id.startsWith('point')) drawTerrain();
      if (ranked) $('queryState').textContent = '条件已修改 · 下方为上次结果';
      if (e.target.name==='map' || e.target.name==='exclude-wonders' || Object.hasOwn(keys,e.target.name)) {closePreview();pointEditor.clearLabels();refreshMap(120);}
      else updateOptions(e.target.id);
    });
    panel.addEventListener('submit',run);
    taskUI.setup('starts',async()=>{
      stopRequested=false;resetOutput();taskUI.update('starts',null);await pollReverse(true);
    },lines=>{
      const columns=parseCSV(ranked.header);
      best=lines.map(line=>{
        const values=parseCSV(line);return Object.fromEntries(columns.map((key,i)=>[key,values[i]]));
      });render();
    });
    await pollReverse(true);
    if (location.hash==='#starts') open();
    $('knownMap').disabled = $('startsTab').disabled = false;
  }
  function settings(item, showLuxury=true) {
    const labels = Object.entries(keys).map(([key,keyCN]) => choiceText(key,item[keyCN]));
    const player = item.领袖键==='RANDOM' ? `随机（抽到${item.领袖}）` : item.领袖;
    return [`地图种子 ${item.地图种子}`,...(item.领袖键?[`游戏种子 ${item.游戏种子}`,`玩家 ${player}`]:[]),
      [item.地图类型,labels[0],...climateText(mapKey(item),labels)].join(' · '),
      `资源${labels[5]} · ${labels[6]}开局 · 秘密结社（地脉）${labels[7]}`,
      ...(item.领袖键?[`随机 AI ${item.随机AI} 个 · 城邦 ${item.城邦数} 个`]:[]),
      ...pools.describe(item),
      ...(showLuxury && item.垄断明细 ? ['开启垄断与公司',`${item.资源中心} ${item.起始环}–${item.结束环} 环候选（范围内/全图） ${item.垄断明细}`] : [])].join('\n');
  }
  function render() {
    startRange.begin(best);
    const hits = ranked?.rowTotal || 0;
    $('openingTotal').textContent = number(hits);
    $('showDistribution').hidden = !hits || !!ranked?.snapshot;
    $('saveReverse').hidden = !ranked?.file || !!ranked.error;
    $('openingTools').hidden = !hits && $('saveReverse').hidden;
    if(!hits)$('startView').hidden=true;
    $('startViewToggle').setAttribute('aria-expanded',String(!$('startView').hidden));
    $('openings').hidden = !hits;
    $('noStarts').hidden = !!hits;
    const target = best[0]?.目标坐标 ? '坐标反查' : best[0]?.主奇观 || '不限目标';
    const coverage = ranked?.keepAll ? '全部命中' : '保留方案';
    $('openingSummary').textContent = !hits ? '选择地图和领袖，比较不同开局' :
      ranked.snapshot ? '原统计参数 · 出生格已核对 · 可预览开局或复制完整设置' :
      `${target} · ${choiceTextForRank(ranked.prefer,!!(best[0]?.目标坐标||best[0]?.主奇观))} · 本页 ${best.length} 组，CSV 含${coverage}`;
    const out = document.createDocumentFragment();
    const headings = Array.from($('openings').querySelectorAll('th'),th=>th.textContent);
    for (const item of best) {
      const tr = element('tr');
      function cell(text,sub,cls) {
        const td = element('td',text,cls);
        td.dataset.label = headings[tr.children.length];
        if (sub) td.append(element('small',sub));
        tr.append(td);return td;
      }
      const seed = cell();
      for (const kind of ['地图','游戏']) {
        const btn=seedButton(item[kind+'种子'],kind+'种子');
        btn.dataset.kind=kind;seed.append(btn);
      }
      if (item.图内排名) seed.append(element('small',`图内第 ${item.图内排名} · ${number(item.本图达标)} 组达标`));
      if (item.反查完整==='0') seed.append(element('small','未查完，仅比较已查组合','warn'));
      const player = cell(item.文明+(item.领袖键==='RANDOM'?' · 随机':''),item.领袖);
      player.append(element('small',`(${item.出生X}, ${item.出生Y})${item.玩家回退==='1'?' · 回退':''}`));
      const dist=item.距目标||item.距主奇观, city=item.目标距最近城邦||item.主奇观距最近城邦;
      const distances=cell(dist?`${dist} 格`:'—',city?`城邦 ${city} 格`:item.城邦数==='0'?'无城邦':'',dist && +dist<=4?'close-start':'');
      if(item.目标坐标) distances.append(element('small',`目标 (${item.目标坐标.replace(':',', ')})`));
      if(item.距第二目标) distances.append(element('small',`(${item.第二目标坐标.replace(':',', ')}) ${item.距第二目标} 格`));
      if(item.距第二奇观) distances.append(element('small',`${names.get(item.第二奇观编号)} ${item.距第二奇观} 格`));
      const viewItem=startRange.view(item);
      const goods = startRange.active()?cell('',null,'details'):cell(`${item.资源总数} 份 · 奢侈 ${item.奢侈数} · ${item.计水上==='1'?'海陆':'陆地'}${item.仅天然==='1'?' · 仅天然':''}`,`${item.资源中心} ${item.起始环}–${item.结束环} 环 · ${item.资源明细 || '无'}`,'details');
      if (startRange.active()) {
        const report=element('div');goods.append(report);startRange.show(report,viewItem);
        if(item.孤品种数!=null)goods.append(element('small',`查询时：${item.资源中心} ${item.起始环}–${item.结束环} 环`));
      }
      if (item.最多同种资源) goods.append(element('small',`同种最多：${item.最多同种资源} × ${item.同种份数}`));
      requirements.showValues(goods,item);
      showLuxury(goods,item);
      goods.title = [item.资源明细,item.垄断明细].filter(Boolean).join('\n');
      const config = cell(`${item.随机AI} AI · ${item.城邦数} 城邦`,`资源${choiceText('resources',item.资源量)} · ${choiceText('start',item.开局)}开局`);
      config.append(element('small',`地脉${choiceText('ley',item.地脉)}`));
      const view = element('button','预览','btn preview'), copy = element('button','复制设置','btn check-start');
      bindPreviewRow(tr,view,viewItem);
      copy.title = settings(item);
      copy.onclick = () => copyText(settings(item),'双种子与游戏设置');
      const actions = element('div',null,'row');actions.append(view,copy);cell().append(actions);
      out.append(tr);
    }
    $('openingRows').replaceChildren(out);
  }
  function resetOutput() {
    cancelCheck();
    if (!$('startsPage').hidden) closePreview();
    best=[];ranked=null;
    $('reverseProgress').hidden=true;
    $('queryState').textContent = '等待查询';
    $('queryBar').style.width='0';
    $('noStartsTitle').textContent = '谁能在目标附近开局？';
    $('noStartsText').textContent = '填入地图种子，选择要尝试的设置，比较每张图的最佳方案。';
    render();
  }
  function setRunning(value) {
    running = value;
    $('startsFields').disabled = value;
    $('stopStarts').hidden = $('startsLive').hidden = !value;
    $('stopStarts').disabled = false;
    $('stopStarts').textContent = '暂停查询';
    updateOptions();
  }
  function choiceTextForRank(key,hasTarget) {
    if (key==='distance') return hasTarget?'离目标最近':'综合排序';
    return [...$('prefer').options].find(o=>o.value===key)?.text || '';
  }
  // 从任务原始参数恢复，不依赖浏览器标签页、控件排列或服务所在端口。
  async function restore(jobId) {
    const saved=await request('/api/reverse/conditions');
    if(saved.jobId!==jobId) throw Error('任务已切换，请刷新页面。');
    const args=new URLSearchParams(saved.form);
    panel.reset();
    inherit(Object.fromEntries(args));
    field('report-luxury').value=args.get('monopoly-resource')||'';
    if(args.has('size')) field('size').value=args.get('size');
    reversePanel.syncSize();setTargets(args.get('wonder'),args.get('second'));
    for(const [key,value] of args) {
      const el=field(key);
      if(el?.type==='checkbox') el.checked=value!=='0';
      else if(el) el.value=value==='any'?'':value;
    }
    $('fixedMap').value=(args.get('seed-list')||'').split(',').join('\n');
    const leaders=args.get('leaders')||args.get('leader')||'all';
    $('leaderMode').value=leaders==='all'?'all':leaders==='RANDOM'?'random':'some';
    $('leaderKeys').value=$('leaderMode').value==='some'?leaders:'';
    for(const id of ['games','prefer','keep','pre-min-res','pre-lux','pre-singletons','pre-monopolies']) {
      if(args.has(id)) $(id).value=args.get(id);
    }
    $('preFilter').checked=[...args.keys()].some(k=>k.startsWith('pre-'));
    for(const [key,param,base] of [['ai','ai-list','startAI'],['city','minor-list','startMinors']]) {
      if(!args.has(param)) continue;
      const list=args.get(param).split(',').map(Number);
      $(base).value=list[0];
      if(list.length===1) $(key+'Mode').value='0';
      else if(list.some((n,i)=>i && n<list[i-1])) {
        $(key+'Mode').value=Math.max(...list.map(n=>Math.abs(n-list[0])));
      } else {
        $(key+'Mode').value='range';$(key+'Low').value=Math.min(...list);$(key+'High').value=Math.max(...list);
      }
    }
    for(const [id,key,param] of [['autoLevels','resources','resource-list'],['autoStarts','start','start-list'],['autoLey','ley','ley-list']]) {
      if(!args.has(param))continue;
      const list=args.get(param).split(',');field(key).value=list[0];
      for(const box of $(id).querySelectorAll('input')) box.checked=list.length>1 && list.includes(box.value);
    }
    entered=true;readSeeds();pointEditor.restore(seeds,args.get('targets'));refreshMap();
  }
  async function pollReverse(initial=false) {
    try {
      const data=await reversePanel.poll();
      if (!data) {
        if (!initial) {setRunning(false);message('当前查询任务已结束，请检查本机服务。');}
        return;
      }
      const {status:s}=data;
      if (initial || (ranked && ranked.jobId!==s.jobId)) await restore(s.jobId);
      taskUI.update('starts',s);
      const repaint = best!==data.best || !s.running || !ranked;
      best=data.best;ranked=s;
      if (running!==s.running) setRunning(s.running);
      $('stopStarts').disabled=stopRequested || s.stopping;
      $('stopStarts').textContent=s.stopping || stopRequested?'正在暂停…':'暂停查询';
      $('queryState').textContent = s.error?'查询出错':s.running?'正在查询':s.cancelled?'已暂停查询':'查询完成';
      $('queryCount').textContent = `${number(s.completed)} / ${number(s.total)} 张 · ${number(s.hits)} 张命中`;
      const max=s.perMap*s.total;
      const progress = s.finished && !s.cancelled && !s.error ? 1 : Math.max(s.completed/s.total,s.trials/max);
      $('queryBar').style.width=`${100*progress}%`;
      $('reverseProgress').hidden=false;
      $('trialSummary').textContent = `已尝试 ${number(s.trials)} 组 · 达标 ${number(s.passed)} 组 · 保留 ${number(s.rowTotal)} 组`;
      $('trialNote').textContent = `每图最多 ${number(s.perMap)} 组 · 平均 ${number(Math.round(s.trials/(s.elapsed||1)))} 组/秒` +
        (s.cancelled?' · 已保存暂停前的结果。':s.running ? (s.keepAll?' · 正在分批写入全部命中。':' · 每张图处理完后更新榜单。'):'');
      $('noStartsTitle').textContent = s.running?'正在分配文明和城邦':s.error?'查询出错':s.cancelled?'已暂停，当前无命中':'这批没有符合条件的开局';
      $('noStartsText').textContent = s.running?'切换到其他页面后，查询会继续进行。':s.error || '可以放宽距离、资源或城邦限制，或增加游戏种子数。';
      if (s.error) message(s.error);
      if (repaint) render();
      if (s.running) setTimeout(()=>pollReverse(),450);
    } catch (err) {
      message(`查询进度获取失败。${err.message}`);
      if (running) setTimeout(()=>pollReverse(),1500);
    }
  }
  async function run(e) {
    e.preventDefault();
    if (!terrain || running || $('runStarts').disabled) return;
    if(!taskUI.confirmNew('starts'))return;
    const body = new URLSearchParams();
    appendFields(body,panel);pointEditor.append(body,seeds);
    checks.append(body);
    if($('keepChecks').checked && hemisphere)body.set('hemisphere',hemisphere);
    stopRequested=false;message();setRunning(true);
    $('stopStarts').disabled=true;
    try {
      await reversePanel.start(body,seeds);
      taskUI.started('starts');studio.close('starts');resetOutput();
      if (matchMedia('(max-width:790px)').matches) $('startsWorkspace').scrollIntoView();
      await pollReverse();
    } catch (err) {
      setRunning(false);message(err.message);
    }
  }
  function choosePoint(pair,second) {
    closePreview();
    if(running) {message('请先暂停当前查询。');return;}
    const editing=pointEditor.enabled();
    pointEditor.choose(pair.split(':').map(Number),second);
    if(!editing) $('startDistance').value='3';
    showPanel('startFilters');$('startFilters').scrollTop=0;
    $('targetMode').dispatchEvent(new Event('change',{bubbles:true}));
    studio.open('starts');
  }
  return {open,setup,settings,receive,choosePoint,render};
})();
