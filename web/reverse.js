'use strict';
// 批量反查只扩展找图表单，单图页和预览始终按命中行的具体参数回放。
const reversePanel = (() => {
  const field = key => form.elements.namedItem(key);
  const checkboxes = id => [...$(id).querySelectorAll('input[type=checkbox]')];
  const selected = id => checkboxes(id).filter(box=>box.checked).map(box=>box.value);
  const layers = [
    ['autoLevels','资源丰富度','resources','resource-list'],
    ['autoStarts','起始位置','start','start-list'],
    ['autoLey','秘密结社（地脉）','ley','ley-list']
  ];
  const filters = ['pre-min-res','pre-lux','pre-singletons','pre-monopolies'];
  const enabled = () => $('reverseEnabled').checked;
  const preference = key => key==='distance' ? '综合排序（奇观距离优先）' : [...$('prefer').options].find(op=>op.value===key)?.text || '';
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
  let mapSeeds=[], autoRandom=false;
  function seedInput() {
    const list = $('preset').value==='list';
    showField('first',!list);
    showField('seedList',list);
    $('preset').parentElement.classList.toggle('wide',list);
    $('count').disabled = list;
    if (!list) {
      if ($('preset').value) $('count').value=$('preset').value;
      return '';
    }
    const seeds = $('seedList').value.trim().split(/[\s,，]+/).filter(Boolean);
    if (!seeds.length) {$('count').value=0;$('listNote').textContent='';return '请粘贴地图种子。';}
    const invalid = seeds.findIndex(s=>! /^-?\d+$/.test(s) || Number(s)<-2147483648 || Number(s)>2147483647);
    if (invalid>=0) {$('listNote').textContent='';return `清单第 ${invalid+1} 项不是有效的地图种子。`;}
    mapSeeds=[...new Set(seeds.map(Number))];
    $('count').value=mapSeeds.length;
    $('listNote').textContent=`共 ${number(mapSeeds.length)} 张，已去重。使用同一套地图设置。`;
    return mapSeeds.length>10000?'网页清单最多 10,000 张。':'';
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
    $('clearLeaders').onclick = () => {for (const box of checkboxes('leaderList')) box.checked=false;sync();};
    $('leaderSearch').oninput = filterLeaders;
    $('seedList').oninput = ()=>sync();
    $('civilization').addEventListener('change',()=>{autoRandom=false;});
    $('leaderSearch').onkeydown = e => {if(e.key==='Enter') e.preventDefault();};
    for (const id of ['games','count','game']) $(id).addEventListener('input',()=>{if(enabled()) sync();});
    options('aiLow',1,19,' 个',null,9);options('aiHigh',1,19,' 个',null,11);
    options('cityLow',0,24,' 个',null,15);options('cityHigh',0,24,' 个',null,18);
    for (const id of filters) options(id,1,id==='pre-min-res'?60:28,['pre-min-res','pre-lux'].includes(id)?' 份':' 种','不限');
  }
  function reset() {
    filterLeaders();
    autoRandom=false;
    $('civilization').options[0].disabled=false;
    $('civilization').value='';
  }
  function toggle() {
    const active = enabled();
    $('reverseSettings').open = active;
    $('civilization').options[0].disabled = active;
    if (!active && autoRandom) {
      $('civilization').value='';
      autoRandom=false;
      updateLeaders();
    }
    if (active && !$('leader').value) {
      autoRandom=true;
      $('civilization').value='RANDOM';
      updateLeaders();
    }
    if (active && $('leaderMode').value==='some' && !selected('leaderList').length) {
      const current=checkboxes('leaderList').find(box=>box.value===$('leader').value);
      if (current) current.checked = true;
    }
  }
  function range(key,changed) {
    const low=$(key+'Low'), high=$(key+'High');
    if (+low.value > +high.value) {
      if(changed===high.id) low.value=high.value;
      else high.value=low.value;
    }
    return Array.from({length:+high.value-low.value+1},(_,i)=>+low.value+i);
  }
  function syncPlan(changed) {
    const active = enabled();
    $('reverseSettings').hidden = !active;
    $('games').disabled = !active;
    if (!active) return {};
    const mode = $('leaderMode').value;
    const leaders = mode==='all' ? ['all'] : mode==='one' ? [$('leader').value] : selected('leaderList');
    const count = mode==='all' ? $('leaderList').childElementCount : leaders.length;
    $('leaderPicker').hidden = mode!=='some';
    $('prefer').options[0].text = $('wonder').value ? '离奇观最近' : '综合排序（垄断、孤品、资源）';
    $('leaderCount').textContent = `已选 ${count} 位领袖`;
    const names = checkboxes('leaderList').filter(box=>box.checked).map(box=>box.parentElement.textContent);
    $('leaderNames').textContent = names.slice(0,4).join('、')+(names.length>4?' 等':'');
    $('leaderNames').title = names.join('、');
    const aiMode = $('aiMode').value, cityMode = $('cityMode').value;
    const ai = +$('ai').value || 2*$('size').value+1;
    const city = $('minors').value==='' ? 3*(+$('size').value+1) : +$('minors').value;
    for (const end of ['Low','High']) {
      showField('ai'+end, aiMode==='range');
      showField('city'+end, cityMode==='range');
    }
    const ais = aiMode==='range' ? range('ai',changed) : [0,-1,1,-2,2].filter(d=>Math.abs(d)<=+aiMode).map(d=>ai+d).filter(n=>n>0&&n<20);
    const cities = cityMode==='range' ? range('city',changed) : [city];
    showField('ai',aiMode!=='range');showField('minors',cityMode!=='range');
    const values = Object.fromEntries(layers.map(([id,,key,param])=>{
      const picks = selected(id);
      return [param,picks.length ? picks : [field(key).value]];
    }));
    const pre = $('preFilter').checked;
    for (const id of filters) showField(id,pre);
    $('preNote').hidden = !pre;
    const scope = $('wonder').value ? `主奇观 ${$('from').value}–${$('radius').value} 环` : '全图';
    $('preNote').textContent = `预筛${scope}的天然资源。沿用水上、指定奢侈品和改良上限。可能跳过补放后才达标的地图。`;
    const games = +$('games').value;
    const layerCount = Object.values(values).reduce((n,list)=>n*list.length,1);
    const perMap = games*count*ais.length*cities.length*layerCount;
    const total = perMap*+$('count').value;
    $('reverseSummary').textContent = `每图最多 ${number(perMap)} 组`;
    const large = perMap>10000 || total>1000000;
    $('reverseCost').classList.toggle('large',large);
    $('reverseCost').textContent = `${number(count)} 位领袖 × ${number(games)} 个游戏种子 × ${number(ais.length*cities.length)} 组人数 × ${number(layerCount)} 组地图设置。若全部通过初筛，最多尝试 ${number(total)} 组。${large?'建议先缩小张数或提高地形门槛。':''}`;
    let warning = '';
    if (!count) warning='请在「自动配置搜索」中至少勾选一位领袖。';
    else if (!Number.isInteger(games) || games<1 || games>10000) warning='每图游戏种子数应为 1 至 10,000。';
    else if (pre && field('monopoly-resource').value && (+$('pre-singletons').value>1||+$('pre-monopolies').value>1)) warning='限定奢侈品时，天然孤品和垄断下限最多为 1 种。';
    return {leaders,ais,cities,values,warning};
  }
  function append(body) {
    if ($('preset').value==='list') body.set('seed-list',mapSeeds.join(','));
    if (!enabled()) return;
    const {leaders,ais,cities,values} = syncPlan();
    for (const key of ['leader','ai','minors','flex','resources','start','ley']) body.delete(key);
    body.set('leaders',leaders.join(','));
    body.set('ai-list',ais.join(','));body.set('minor-list',cities.join(','));
    for (const [key,list] of Object.entries(values)) body.set(key,list.join(','));
    for (const key of ['games','prefer','keep']) body.set(key,$(key).value);
    if ($('preFilter').checked) for (const id of filters) if ($(id).value) body.set(id,$(id).value);
  }
  function open(item) {
    autoRandom=false;
    $('mapType').value=mapKey(item);$('preset').value='1';$('first').value=item.地图种子;
    for (const [key,cn] of Object.entries({size:'尺寸',temperature:'气温',age:'世界年龄',rainfall:'降雨',sea:'海平面',resources:'资源量',start:'开局',ley:'地脉',game:'游戏种子',ai:'随机AI',minors:'城邦数',wonder:'主奇观编号',second:'第二奇观编号'})) {
      if (item[cn]!==undefined) field(key).value=item[cn];
    }
    for (const [id] of layers) for (const box of checkboxes(id)) box.checked=false;
    $('aiMode').value=$('cityMode').value='0';$('leaderMode').value='one';
    $('civilization').value=!item.领袖键 || item.领袖键==='RANDOM'?'RANDOM':item.文明;
    updateLeaders();
    if (item.领袖键) $('leader').value=item.领袖键;
    $('preFilter').checked = false;
    $('water').checked = item.计水上==='1';
    $('natural').checked = item.仅天然==='1';
    $('around').value = item.资源中心==='主奇观'?'wonder':'start';
    for (const [key,cn] of Object.entries({from:'起始环',radius:'结束环','max-improvements':'每种改良上限','monopoly-resource':'限定奢侈编号',singletons:'孤品下限',monopolies:'垄断下限'})) {
      const value = item[cn];
      if (value!==undefined) field(key).value=value==='0'&&key!=='max-improvements'?(key==='from'?'1':key==='radius'?'3':''):value;
    }
    $('reverseEnabled').checked = true;
    toggle();sync();
    $('reverseEnabled').scrollIntoView({block:'center'});
  }
  function progress(s) {
    $('reverseProgress').hidden = !s.perMap;
    if (!s.perMap) return;
    $('trialSummary').textContent = `进入反查 ${number(s.candidates)} 张 · 已尝试 ${number(s.trials)} 组 · 达标 ${number(s.passed)} 组`;
    const rate = s.elapsed ? s.trials/s.elapsed : 0;
    $('trialNote').textContent = `每图上限 ${number(s.perMap)} 组 · 平均 ${number(Math.round(rate))} 组/秒` +
      (s.error?' · 反查出错':s.cancelled?' · 已保留中断时的最佳结果，部分地图未查完。':s.running?` · 当前已安排 ${number(s.scheduled)} 组，随初筛结果增加。`:' · 已完成反查');
  }
  return {setup,reset,toggle,sync:syncPlan,append,open,progress,preference,seedInput};
})();
