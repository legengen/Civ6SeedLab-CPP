'use strict';
// 批量反查只接收出生点页确认的固定地图清单，不读取找图范围或找图条件。
const reversePanel = (() => {
  const field = key => $('startsForm').elements.namedItem(key);
  const checkboxes = id => [...$(id).querySelectorAll('input[type=checkbox]')];
  const selected = id => checkboxes(id).filter(box=>box.checked).map(box=>box.value);
  const layers = [
    ['autoLevels','资源丰富度','resources','resource-list'],
    ['autoStarts','起始位置','start','start-list'],
    ['autoLey','秘密结社（地脉）','ley','ley-list']
  ];
  const filters = ['pre-min-res','pre-lux','pre-singletons','pre-monopolies'];
  function makeCheck(parent,text,value) {
    const label = element('label',null,'check'), box = document.createElement('input');
    box.type = 'checkbox';box.value = value;
    label.append(box,document.createTextNode(text));
    parent.append(label);
  }
  // 弹窗中的勾选是草稿，确认后才更新查询参数和预计组数。
  const chosenKeys = () => $('leaderKeys').value.split(',').filter(Boolean);
  function updatePicker() {
    const keyword = $('leaderSearch').value.trim().toLowerCase();
    let matches = 0;
    for (const label of $('leaderList').querySelectorAll('label')) {
      label.hidden = !label.textContent.toLowerCase().includes(keyword);
      if (!label.hidden) matches++;
    }
    const count = selected('leaderList').length;
    $('noLeaders').hidden = matches > 0;
    $('leaderCount').textContent = '已选 '+count+' 位';
    $('selectMatches').disabled = matches===0;
    $('applyLeaders').disabled = count===0;
  }
  function editLeaders() {
    const keys = new Set(chosenKeys());
    for (const box of checkboxes('leaderList')) box.checked=keys.has(box.value);
    $('leaderSearch').value='';
    updatePicker();
    $('leaderPicker').showModal();
    $('leaderList').scrollTop=0;
  }
  function setup(data) {
    for (const l of [...data.leaders].sort((a,b)=>compare(a.civilization,b.civilization)||compare(a.name,b.name))) {
      makeCheck($('leaderList'),`${l.civilization} · ${l.name}`,l.key);
    }
    const empty=element('p','没有匹配的文明或领袖','note');
    empty.id='noLeaders';$('leaderList').append(empty);
    for (const [id,title,key] of layers) {
      const chips = element('div',null,'chips');
      for (const option of field(key).options) makeCheck(chips,option.text,option.value);
      $(id).append(element('label',title+' · 可多选'),chips);
    }
    $('leaderSearch').oninput=updatePicker;
    $('leaderList').onchange=updatePicker;
    $('selectMatches').onclick=()=>{
      for (const box of checkboxes('leaderList')) if (!box.parentElement.hidden) box.checked=true;
      updatePicker();
    };
    $('clearLeaders').onclick=()=>{
      for (const box of checkboxes('leaderList')) box.checked=false;
      updatePicker();
    };
    $('editLeaders').onclick=editLeaders;
    $('cancelLeaders').onclick=()=>$('leaderPicker').close();
    $('applyLeaders').onclick=()=>{
      $('leaderKeys').value=selected('leaderList').join(',');
      $('leaderPicker').close();
      $('leaderMode').value='some';
      $('leaderMode').dispatchEvent(new Event('change',{bubbles:true}));
    };
    $('showCost').onclick=()=>$('costDialog').showModal();
    $('closeCost').onclick=()=>$('costDialog').close();
    options('startThreads',1,128,' 线程','自动分配');
    syncSize();
  }
  let currentSize;
  function syncSize() {
    const size = mapSizes.get(field('size').value);
    if (size===currentSize) return size;
    currentSize = size;
    // 换图时保留有效的固定人数（包括零城邦），越界则回到该尺寸默认值。
    for (const [id,key,min,max,base,delta] of [
      ['startAI','ai',1,size.maxAI,size.ai,2],
      ['startMinors','city',0,size.maxMinors,size.minors,3]
    ]) {
      const old = $(id).value;
      $(id).replaceChildren();
      options(id,min,max,' 个',`默认（${base} 个）`);
      if (old!=='' && +old<=max) $(id).value=old;
      $(key+'Low').replaceChildren();$(key+'High').replaceChildren();
      options(key+'Low',min,max,' 个',null,Math.max(min,base-delta));
      options(key+'High',min,max,' 个',null,base);
    }
    return size;
  }
  function range(key,changed) {
    const low=$(key+'Low'), high=$(key+'High');
    if (+low.value > +high.value) {
      if(changed===high.id) low.value=high.value;
      else high.value=low.value;
    }
    return Array.from({length:+high.value-low.value+1},(_,i)=>+low.value+i);
  }
  function syncPlan(mapCount,changed) {
    const mode = $('leaderMode').value;
    const leaders = mode==='all' ? ['all'] : mode==='random' ? ['RANDOM'] : chosenKeys();
    const boxes = checkboxes('leaderList');
    const count = mode==='all' ? boxes.length : leaders.length;
    $('prefer').options[0].text = pointEditor.enabled() ? '离目标最近' : field('wonder').value ? '离奇观最近' : '综合排序（垄断、孤品、资源）';
    const keys = new Set(leaders);
    const names = boxes.filter(box=>keys.has(box.value)).map(box=>box.parentElement.textContent);
    const summary = mode==='all' ? '全部 '+count+' 位固定领袖' : mode==='random' ? '按游戏种子随机选择文明' :
      names.length>1 ? '已选 '+count+' 位 · '+names.join('、') : names[0] || '请选择领袖';
    $('leaderNames').textContent=summary;
    $('leaderNames').title=summary;
    $('editLeaders').textContent=mode==='some'?'编辑选择':'选择领袖';
    const aiMode = $('aiMode').value, cityMode = $('cityMode').value;
    $('cityCaption').textContent=cityMode==='0'?'固定数量':'基准数量';
    $('aiCaption').textContent=aiMode==='0'?'固定数量':'基准数量';
    const size = syncSize();
    const ai = +field('ai').value || size.ai;
    const city = field('minors').value==='' ? size.minors : +field('minors').value;
    for (const end of ['Low','High']) {
      showField('ai'+end, aiMode==='range');
      showField('city'+end, cityMode==='range');
    }
    const ais = aiMode==='range' ? range('ai',changed) : [0,-1,1,-2,2].filter(d=>Math.abs(d)<=+aiMode).map(d=>ai+d).filter(n=>n>0&&n<=size.maxAI);
    const cities = cityMode==='range' ? range('city',changed) : [0,-1,1,-2,2]
      .filter(d=>Math.abs(d)<=+cityMode).map(d=>city+d).filter(n=>n>=0 && n<=size.maxMinors);
    showField('lockPlayer',cities.length>1);
    $('lockCaption').textContent=`仅保留玩家位置与 ${cities[0]} 城邦时相同的方案`;
    const gap=$('prefer').querySelector('[value="city-gap"]');
    gap.disabled=!(pointEditor.enabled() || field('wonder').value);
    if (gap.disabled && gap.selected) $('prefer').value='distance';
    showField('startAI',aiMode!=='range');showField('startMinors',cityMode!=='range');
    const values = Object.fromEntries(layers.map(([id,,key,param])=>{
      const picks = selected(id);
      return [param,picks.length ? picks : [field(key).value]];
    }));
    const pre = $('preFilter').checked;
    for (const id of filters) showField(id,pre);
    $('preNote').hidden = !pre;
    const scope = !pointEditor.enabled() && field('wonder').value ? `主奇观 ${field('from').value}–${field('radius').value} 环` : '全图';
    $('preNote').textContent = `预筛${scope}的天然资源。沿用水上、指定奢侈品和改良上限。可能跳过补放后才达标的地图。`;
    const games = +$('games').value;
    const layerCount = Object.values(values).reduce((n,list)=>n*list.length,1);
    const perMap = games*count*ais.length*cities.length*layerCount;
    const total = perMap*mapCount;
    const large = perMap>10000 || total>1000000;
    const keepAll = $('keep').value==='all';
    $('reverseCost').classList.toggle('large',large);
    $('costTotal').textContent = '预计尝试 '+number(total)+' 组';
    $('costDetails').textContent = `${number(mapCount)} 张地图 × ${number(perMap)} 组，最多尝试 ${number(total)} 组。` +
      `每图 ${number(count)} 位领袖 × ${number(games)} 个游戏种子 × ${number(ais.length*cities.length)} 组人数 × ${number(layerCount)} 组资源设置。` +
      (keepAll ? '全部命中保存在本机，暂停或完成后可翻页。' : '') +
      (large ? (keepAll ? '组合较多，请留意磁盘空间。' : '组合较多，可先缩小范围试跑。') : '');
    let warning = '';
    if (!count) warning='请至少勾选一位领袖。';
    else if (!Number.isInteger(games) || games<1 || games>100000) warning='每图游戏种子数应为 1 至 100,000。';
    else if (pre && field('report-luxury').value && (+$('pre-singletons').value>1||+$('pre-monopolies').value>1)) warning='限定奢侈品时，天然孤品和垄断下限最多为 1 种。';
    else if(pre && requirements.sea(field('report-luxury').value)) {
      if((+$('pre-singletons').value||+$('pre-monopolies').value) && !$('startWater').checked)warning='预筛指定水上奢侈品时，请在「反查排序与预筛范围」计入水上资源。';
      else if(+$('pre-monopolies').value && field('max-improvements').value==='0')warning='水上奢侈品无法坐城，请在「反查排序与预筛范围」放宽改良上限。';
    }
    return {leaders,ais,cities,values,warning,total};
  }
  function append(body,seeds) {
    const {leaders,ais,cities,values} = syncPlan(seeds.length);
    body.set('seed-list',seeds.join(','));
    for (const key of ['leader','ai','minors','resources','start','ley']) body.delete(key);
    body.set('leaders',leaders.join(','));
    body.set('ai-list',ais.join(','));body.set('minor-list',cities.join(','));
    for (const [key,list] of Object.entries(values)) body.set(key,list.join(','));
    for (const key of ['games','prefer','keep']) body.set(key,$(key).value);
    if ($('preFilter').checked) for (const id of filters) if ($(id).value) body.set(id,$(id).value);
  }
  // 开局查询独立轮询。任务标识随榜单一起核对，避免其他标签页换批次时混入旧结果。
  const api = '/api/reverse/';
  let status = null, best = [];
  async function poll() {
    const next = await request(api+'status');
    if (!next.jobId) {status=null;best=[];return null;}
    if (next.jobId!==status?.jobId || next.revision!==status.revision || next.rowTotal!==status.rowTotal) {
      if (next.rowTotal) {
        const data = await request(api+'best');
        if (data.jobId!==next.jobId) return poll();
        const columns = parseCSV(next.header);
        best = data.rows.map(line=>{
          const values = parseCSV(line);
          return Object.fromEntries(columns.map((key,i)=>[key,values[i]]));
        });
      } else best=[];
    }
    status = next;
    return {status,best};
  }
  async function start(body,seeds) {
    append(body,seeds);
    return request(api+'scan',{method:'POST',body});
  }
  function stop() {
    if (!status?.running) return;
    return request(api+'stop',{method:'POST',body:new URLSearchParams({jobId:status.jobId,revision:status.revision})});
  }
  return {setup,syncSize,sync:syncPlan,start,stop,poll};
})();
