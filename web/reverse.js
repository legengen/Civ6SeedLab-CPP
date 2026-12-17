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
  function filterLeaders() {
    const keyword = $('leaderSearch').value.trim();
    for (const label of $('leaderList').children) label.hidden = !label.textContent.includes(keyword);
  }
  function setup(data) {
    for (const l of [...data.leaders].sort((a,b)=>compare(a.civilization,b.civilization)||compare(a.name,b.name))) {
      makeCheck($('leaderList'),`${l.civilization} · ${l.name}`,l.key);
    }
    $('leaderMode').options[2].text = `全部固定领袖（${data.leaders.length} 位）`;
    for (const [id,title,key] of layers) {
      const chips = element('div',null,'chips');
      for (const option of field(key).options) makeCheck(chips,option.text,option.value);
      $(id).append(element('label',title+' · 可多选'),chips);
    }
    $('clearLeaders').onclick = () => {
      for (const box of checkboxes('leaderList')) box.checked=false;
      $('leaderMode').dispatchEvent(new Event('change',{bubbles:true}));
    };
    $('leaderSearch').oninput = filterLeaders;
    $('leaderSearch').onkeydown = e => {if(e.key==='Enter') e.preventDefault();};
    options('startThreads',1,128,' 线程','自动分配');
    options('aiLow',1,19,' 个',null,9);options('aiHigh',1,19,' 个',null,11);
    options('cityLow',0,24,' 个',null,15);options('cityHigh',0,24,' 个',null,18);
    for (const id of filters) options(id,1,id==='pre-min-res'?60:28,['pre-min-res','pre-lux'].includes(id)?' 份':' 种','不限');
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
    const active = $('startMode').value==='auto';
    const mode = active ? $('leaderMode').value : 'one';
    $('reverseSettings').hidden = $('reverseCost').hidden = !active;
    $('startThreads').disabled = !active;
    showField('games',active);
    showField('gamePreset',!active);
    showField('gameCount',!active && !$('gamePreset').value);
    showField('leaderMode',active);
    showField('startCiv',mode==='one');showField('startLeader',mode==='one');
    showField('startFlex',!active);
    $('leaderPicker').hidden = mode!=='some';
    if (!active) {
      showField('startAI',true);showField('startMinors',true);
      return {cities:[field('minors').value===''?1:+field('minors').value]};
    }
    const leaders = mode==='all' ? ['all'] : mode==='one' ? [field('leader').value] : selected('leaderList');
    const count = mode==='all' ? $('leaderList').childElementCount : leaders.length;
    $('prefer').options[0].text = field('wonder').value ? '离奇观最近' : '综合排序（垄断、孤品、资源）';
    $('leaderCount').textContent = `已选 ${count} 位领袖`;
    const names = checkboxes('leaderList').filter(box=>box.checked).map(box=>box.parentElement.textContent);
    $('leaderNames').textContent = names.slice(0,4).join('、')+(names.length>4?' 等':'');
    $('leaderNames').title = names.join('、');
    const aiMode = $('aiMode').value, cityMode = $('cityMode').value;
    const ai = +field('ai').value || 2*field('size').value+1;
    const city = field('minors').value==='' ? 3*(+field('size').value+1) : +field('minors').value;
    for (const end of ['Low','High']) {
      showField('ai'+end, aiMode==='range');
      showField('city'+end, cityMode==='range');
    }
    const ais = aiMode==='range' ? range('ai',changed) : [0,-1,1,-2,2].filter(d=>Math.abs(d)<=+aiMode).map(d=>ai+d).filter(n=>n>0&&n<20);
    const cities = cityMode==='range' ? range('city',changed) : [city];
    showField('startAI',aiMode!=='range');showField('startMinors',cityMode!=='range');
    const values = Object.fromEntries(layers.map(([id,,key,param])=>{
      const picks = selected(id);
      return [param,picks.length ? picks : [field(key).value]];
    }));
    const pre = $('preFilter').checked;
    for (const id of filters) showField(id,pre);
    $('preNote').hidden = !pre;
    const scope = field('wonder').value ? `主奇观 ${field('from').value}–${field('radius').value} 环` : '全图';
    $('preNote').textContent = `预筛${scope}的天然资源。沿用水上、指定奢侈品和改良上限。可能跳过补放后才达标的地图。`;
    const games = +$('games').value;
    const layerCount = Object.values(values).reduce((n,list)=>n*list.length,1);
    const perMap = games*count*ais.length*cities.length*layerCount;
    const total = perMap*mapCount;
    $('reverseSummary').textContent = `每图最多 ${number(perMap)} 组`;
    const large = perMap>10000 || total>1000000;
    $('reverseCost').classList.toggle('large',large);
    $('reverseCost').textContent = `${number(mapCount)} 张地图 × ${number(perMap)} 组，最多尝试 ${number(total)} 组。` +
      `每图 ${number(count)} 位领袖 × ${number(games)} 个游戏种子 × ${number(ais.length*cities.length)} 组人数 × ${number(layerCount)} 组资源设置。` +
      (large ? '组合较多，可先缩小范围试跑。' : '');
    let warning = '';
    if (!count) warning='请至少勾选一位领袖。';
    else if (!Number.isInteger(games) || games<1 || games>10000) warning='每图游戏种子数应为 1 至 10,000。';
    else if (pre && field('monopoly-resource').value && (+$('pre-singletons').value>1||+$('pre-monopolies').value>1)) warning='限定奢侈品时，天然孤品和垄断下限最多为 1 种。';
    return {leaders,ais,cities,values,warning,total};
  }
  function append(body,seeds) {
    const {leaders,ais,cities,values} = syncPlan(seeds.length);
    body.set('seed-list',seeds.join(','));
    for (const key of ['leader','ai','minors','flex','resources','start','ley']) body.delete(key);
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
    if (next.jobId!==status?.jobId || next.rowTotal!==status.rowTotal) {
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
    return request(api+'stop',{method:'POST',body:new URLSearchParams({jobId:status.jobId})});
  }
  return {setup,sync:syncPlan,start,stop,poll};
})();
