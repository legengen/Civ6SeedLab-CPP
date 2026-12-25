'use strict';
// 页签只控制显示，未选中页的参数仍参与提交。
function showPanel(id) {
  const panel = $(id).closest('form');
  for (const tab of panel.querySelectorAll('[role=tab]')) {
    const key = tab.getAttribute('aria-controls'), active = key === id;
    tab.tabIndex = active ? 0 : -1;
    tab.setAttribute('aria-selected', String(active));
    $(key).hidden = !active;
  }
}

function appendFields(body, panel) {
  for (const [key, value] of new FormData(panel)) {
    // CLI 省略上限时默认 2 处，清空须显式传 any，零表示只靠坐城。
    if (value !== '') body.append(key, value);
    else if (key === 'max-improvements') body.set(key, 'any');
  }
}

function syncRings(panel, changed) {
  const {from, radius} = panel.elements;
  if (!from.validity.valid || !radius.validity.valid || +from.value <= +radius.value) return;
  if (changed === radius.id) from.value = radius.value;
  else radius.value = from.value;
}

// 领袖字段是否进入请求就是开局开关；不新增任务类型，旧的纯地图任务也能原样续跑。
const manualScan = (() => {
  let lastSize;
  function sizeOptions(params) {
    const size=mapSizes.get($('size').value);
    if (size!==lastSize || params) {
      lastSize=size;
      for (const [id,low,high,base] of [['scanAI',1,size.maxAI,size.ai],['scanMinors',0,size.maxMinors,size.minors]]) {
        const field=$(id), old=params?(params[field.name]??''):field.value;
        field.replaceChildren();
        options(id,low,high,' 个',`默认（${base} 个）`);
        // 共享尺寸变小时，切回旧方案必须看到原人数，不能悄悄改成新尺寸的默认值。
        if (+old>high) field.add(new Option(`${old} 个（超出上限）`,old));
        field.value=old;
      }
    }
    return size;
  }
  function setup(data) {
    for (const l of [...data.leaders].sort((a,b)=>compare(a.civilization,b.civilization)||compare(a.name,b.name)))
      $('scanLeader').add(new Option(`${l.civilization} · ${l.name}`,l.key));
    for (const id of ['scanDistance','scanSecondDistance','scanCityGap']) options(id,0,128,' 格','不限');
    for (const button of $('ringPresets').querySelectorAll('button')) button.onclick=()=>{
      $('from').value=1;$('radius').value=button.dataset.ring;
      $('radius').dispatchEvent(new Event('change',{bubbles:true}));
    };
  }
  function update(wonder,second,changed) {
    const opening=$('scanWithStarts').checked, size=sizeOptions();
    const minors=$('scanMinors').value===''?size.minors:+$('scanMinors').value;
    $('scanOpening').disabled=$('scanOpening').hidden=!opening;
    showField('scanDistance',opening && wonder);
    showField('scanSecondDistance',opening && second);
    showField('scanCityGap',opening && wonder && minors>0);
    showField('scanNatural',opening);
    showField('scanReport',!opening);
    const around=$('scanAround');
    for (const op of around.options) {
      if (!op.value) op.text=wonder?'主自然奇观':'全图';
      op.disabled=op.hidden=op.value==='start'?!opening:op.value==='wonder'?!(opening && wonder):!op.value && opening;
    }
    if (!around.selectedOptions.length || around.selectedOptions[0].disabled) around.value=opening?'start':'';
    const local=['plot','settle'].includes(around.value), global=!opening && !wonder && !local;
    for (const id of ['clusterFilters','continentFilters']) $(id).disabled=$(id).hidden=opening || local;
    $('scanModeHint').textContent=opening?'选领袖和游戏种子，每图直接预测开局。只看天然图或大陆孤品请切换到「只筛地图」。'
      :'不分配文明和城邦，不计开局补放。命中后仍可反查出生点。';
    for (const id of ['from','radius']) {
      showField(id,!global);
      $(id).max=local?4:128;
    }
    $('ringPresets').hidden=global;
    syncRings(form,changed);
    const a=+$('from').value,b=+$('radius').value;
    const layer=!opening?'天然资源':$('scanNatural').checked?'开局保留的天然资源':'开局资源（含补放，* 标记）';
    const range=a===b?`第 ${a} 环`:`第 ${a}–${b} 环`;
    const center=around.selectedOptions[0].text;
    // 单格的第 d 环最多 6d 格。多格奇观按整个轮廓取并集，不能套用这个上限。
    const single=local || around.value==='start';
    const limit=3*(b*(b+1)-a*(a-1));
    $('scope').textContent=global?'未指定奇观，按全图合计天然资源。要限制在一格周围，请改选上方统计中心。':
      `${center} · ${range} · ${layer}。`+(single?`不含中心，最多 ${limit} 格。`:'按距奇观最近占格的距离统计，重叠只计一次。')+
      (local?'可选第 1 至第 4 环，所有资源条件须在同一处满足。'+(opening?'该处不一定靠近玩家。':''):'');
    let warning='';
    if (opening && (+$('scanAI').value>size.maxAI || minors>size.maxMinors))
      warning=`${size.name}地图最多 ${size.maxAI} 个随机 AI、${size.maxMinors} 个城邦，请调整人数或地图尺寸。`;
    else if (local && (a>4 || b>4)) warning='任意地块和可坐城格只支持第 1 至第 4 环，请调整环数。';
    else if (single && a>=1 && b>=a && ['min-res','lux','horses','same-resource','min'].some(id=>!$(id).disabled && +$(id).value>limit))
      warning=`${range}最多 ${limit} 格，资源下限超出范围。请扩大环数或降低下限。`;
    return {global,regional:!opening && !local,cities:opening?[minors]:[],warning};
  }
  function restore(params) {
    $('scanWithStarts').checked=!!params.leader;
    if (params.size) $('size').value=params.size;
    sizeOptions(params);
    $('scanAround').value=params.leader?'start':'';
  }
  return {setup,update,restore};
})();

// 原生控件保留为唯一数据源，复用回填、校验、重置和序列化逻辑。
const choices = new Map();
function addChoices(control, texts, stacked = false) {
  const original = control.parentElement, row = document.createElement('div');
  const title = texts?.[0] || original.firstChild.textContent.trim();
  row.className = 'choice-row wide' + (stacked ? ' stacked' : '');
  row.hidden = original.hidden;
  row.setAttribute('role', 'group');
  row.setAttribute('aria-label', title);
  const caption = document.createElement('span'), buttons = document.createElement('div');
  caption.textContent = title;
  buttons.className = 'choices';
  original.replaceWith(row);
  control.setAttribute('aria-label', title);
  row.append(caption, control, buttons);
  choices.set(control, {buttons, texts});
}
function refreshChoices(panel) {
  for (const [field, state] of choices) {
    if (field.form !== panel) continue;
    const {buttons, texts} = state;
    const list = texts ? texts.slice(1) : Array.from(field.options, o => o.text);
    const compact = list.length <= 3;
    field.hidden = compact;
    buttons.hidden = !compact;
    if (!compact) continue;
    const signature = JSON.stringify(list);
    if (state.signature !== signature) {
      state.signature = signature;
      buttons.replaceChildren(...list.map((text, index) => {
        const button = document.createElement('button');
        button.type = 'button';
        button.textContent = text;
        button.onclick = () => {
          if (field.id==='leaderMode' && field.options[index].value==='some') {
            $('editLeaders').click();
            return;
          }
          if (field.type === 'checkbox') field.checked = index === 1;
          else field.selectedIndex = index;
          field.dispatchEvent(new Event('change', {bubbles:true}));
        };
        return button;
      }));
    }
    const selected = field.type === 'checkbox' ? Number(field.checked) : field.selectedIndex;
    Array.from(buttons.children).forEach((button, i) => {
      button.disabled = field.disabled || !!field.options?.[i]?.disabled;
      button.setAttribute('aria-pressed', String(i === selected));
    });
  }
}
function setupPanels() {
  addChoices($('scanWithStarts'),['出生点筛选','只筛地图','同时筛出生点']);
  addChoices($('scanNatural'),['资源来源','含开局补放','仅保留的天然资源'],true);
  for (const field of document.querySelectorAll('.map-settings select,#startAround,#cityMode')) addChoices(field);
  addChoices($('leaderMode'), null, true);
  for (const id of ['water','startWater']) addChoices($(id), ['水上资源','不计入','计入'], id==='water');
  addChoices($('startNatural'), ['资源来源','全部资源','仅保留的天然资源']);
  addChoices($('preFilter'), ['天然资源预筛','关闭','开启']);
  for (const panel of [form, $('startsForm')]) {
    const tabs = [...panel.querySelectorAll('[role=tab]')];
    tabs.forEach((tab, i) => {
      tab.onclick = () => showPanel(tab.getAttribute('aria-controls'));
      tab.onkeydown = event => {
        const next = {ArrowLeft:(i+tabs.length-1)%tabs.length, ArrowRight:(i+1)%tabs.length, Home:0, End:tabs.length-1}[event.key];
        if (next === undefined) return;
        event.preventDefault();
        tabs[next].click();tabs[next].focus();
      };
    });
    // 浏览器会依次触发多个 invalid 事件，只打开第一个无效字段所在页。
    panel.addEventListener('invalid', event => {
      if (panel.querySelector('input:invalid,select:invalid,textarea:invalid') === event.target) {
        showPanel(event.target.closest('.panel-page').id);
      } else event.preventDefault();
    }, true);
    showPanel(tabs[0].getAttribute('aria-controls'));
    refreshChoices(panel);
  }
}

// 只提交未勾选的名称。全选与旧任务完全相同；选择控件的展示顺序不参与游戏抽签。
const pools = (()=>{
  const lists=new Map();
  let current;
  const boxes=()=>[...$('poolList').querySelectorAll('input')];
  const excluded=input=>input.value.split(',').filter(Boolean);
  function update() {
    const search=$('poolSearch').value.trim().toLowerCase();
    let count=0;
    for (const box of boxes()) {
      box.parentElement.hidden=!box.parentElement.textContent.toLowerCase().includes(search);
      if (box.checked) count++;
    }
    const minimum=current.minimum ?? (current.city?0:1);
    $('poolCount').textContent=`已启用 ${count} / ${current.list.length}`+(count<minimum?` · 至少选 ${minimum} 个`:'');
    $('applyPool').disabled=count<minimum;
  }
  function edit(entry) {
    current=entry;
    const disabled=new Set(entry.off ?? excluded(entry.input));
    $('applyPool').textContent=entry.preview?'预览新地图':'应用名单';
    $('poolTitle').textContent=entry.title;
    $('poolHint').textContent=entry.city ? '预测名单。禁用某家通常只换身份，不会腾出原地块。想改变占位请调整城邦数。自选名单仍待实机复核。' :
      '决定哪些自然奇观参与生成，不保证出现。更改名单可能改变资源和出生点。只想找含指定奇观的图，请改用筛选条件。';
    if(entry.preview) $('poolHint').textContent=entry.city ?
      `保持 ${entry.minimum} 个城邦。勾选的是候选名单，超过名额时随机抽取。换名单通常只换身份，不会腾出原位置。自选名单仍待实机复核。` :
      '只重算当前种子，不修改筛选任务。勾选表示允许生成，不保证出现；资源和出生点也可能变化。';
    $('poolSearch').value='';
    $('poolList').replaceChildren(...entry.list.map(({name,category})=>{
      const label=element('label',null,'check'),box=document.createElement('input');
      box.type='checkbox';box.value=name;box.checked=!disabled.has(name);
      const text=category?`${category} · ${name}`:name;
      label.append(box,document.createTextNode(entry.present?.has(name)?`${text} · 已生成`:text));
      return label;
    }));
    update();$('poolPicker').showModal();$('poolList').scrollTop=0;
  }
  function setup(data) {
    const cities=[...data.cityStates].sort((a,b)=>compare(a.category,b.category)||compare(a.name,b.name));
    for (const key of ['map','start','city','scanCity']) {
      const city=key==='city'||key==='scanCity', button=$(key+'Pool'),input=$(key+'Exclusions');
      const entry={button,input,city,title:city?'城邦池':'自然奇观池',list:city?cities:data.wonders};
      lists.set(input,entry);button.onclick=()=>edit(entry);
    }
    $('poolSearch').oninput=$('poolList').onchange=update;
    for (const id of ['enablePool','clearPool']) $(id).onclick=()=>{
      for (const box of boxes()) box.checked=id==='enablePool';
      update();
    };
    $('poolPicker').onclose=()=>{if (!$('poolPicker').open) current=null;};
    $('cancelPool').onclick=()=>$('poolPicker').close();
    $('applyPool').onclick=()=>{
      const off=boxes().filter(box=>!box.checked).map(box=>box.value);
      const {preview,input}=current;
      $('poolPicker').close();
      if(preview) return preview(off);
      input.value=off.join(',');
      input.dispatchEvent(new Event('change',{bubbles:true}));
    };
  }
  function sync(panel,cities=[]) {
    let warning='';
    for (const {input,button,list,title,city} of lists.values()) {
      if(input.form!==panel) continue;
      const off=excluded(input), n=list.length-off.length;
      button.textContent=title+' · '+(off.length?`启用 ${n} / ${list.length}`:'全部随机');
      button.title=off.length?'排除：'+off.join('、'):'点击自定义生成名单';
      if(city && cities.some(count=>count>n)) warning=`只启用了 ${n} 家城邦，请扩大城邦池或减少城邦数。`;
      if(!city && !(panel!==form && pointEditor.enabled())) {
        for (const key of ['wonder','second']) {
          const name=names.get(panel.elements[key].value);
          if(off.includes(name)) warning=`${name}已从自然奇观池排除，请重新启用或更换目标。`;
        }
      }
    }
    return warning;
  }
  function describe(item) {
    return [['排除奇观',item.排除奇观],['排除城邦',item.排除城邦]].filter(([,v])=>v)
      .map(([k,v])=>`${k}：${v.replaceAll('|','、')}`);
  }
  function tryPool(item,city,present,preview) {
    const list=[...lists.get($(city?'cityExclusions':'mapExclusions')).list];
    list.sort((a,b)=>Number(present.has(b.name))-Number(present.has(a.name)));
    const off=(item[city?'排除城邦':'排除奇观']||'').split('|');
    edit({title:`手选${city?'城邦':'奇观'} · ${item.地图种子}`,city,list,off,present,preview,minimum:city?+item.城邦数:1});
  }
  return {setup,sync,describe,tryPool};
})();

// 结果只展示这批任务提交时的条件，不能用当前表单的值代替。
const conditionButton = element('button','本次条件','subtle');
conditionButton.type='button';conditionButton.id='viewConditions';conditionButton.hidden=true;
$('clearButton').before(conditionButton);
const conditions = document.createElement('dialog');
conditions.id='conditions';conditions.setAttribute('aria-labelledby','conditionsTitle');
conditions.innerHTML=`<div class="heading"><h2 id="conditionsTitle">本次筛选条件</h2><button type="button" class="subtle">关闭</button></div><div class="condition-list"></div>`;
document.body.append(conditions);
conditions.querySelector('button').onclick=()=>conditions.close();
conditionButton.onclick=()=>{conditions.showModal();conditions.lastElementChild.scrollTop=0;};
function clearConditions() {
  conditions.close();conditionButton.hidden=true;
}
function displayConditions(options,title='筛选条件',append=false,shared=true) {
  const params={...options,waterText:options.water?'计入':'不计入',openingText:options.leader?'同时筛出生点':'只筛地图'};
  params.around ||= params.leader?'start':params.wonder?'wonder':'全图';
  if(form.elements.namedItem('collect')) params.collectText=options.collect?'继续收集':'停止筛选';
  if(params['cluster-singletons'] && !params['cluster-radius']) params['cluster-radius']='10';
  if(params.report==='auto' && !params.monopolies && !params.singletons && !params['monopoly-resource'] &&
    !params['continent-singletons'] && !params['cluster-singletons']) delete params['max-improvements'];
  const list=conditions.lastElementChild;
  if(!append) list.replaceChildren();
  const has=key=>params[key]!=null && params[key]!=='';
  function section(title, fields) {
    const dl=element('dl');
    for(const [key,label,unit=''] of fields) {
      if (!has(key)) continue;
      const raw=String(params[key]);
      const field=form.elements.namedItem(key);
      const option=field?.options && [...field.options].find(o=>o.value===raw);
      let value=option?.text ?? raw+unit;
      if (key==='exclude-wonders'||key==='exclude-city-states') value='排除：'+raw.replaceAll(',','、');
      if (key==='count') value=Number(raw) ? number(raw)+' 张' : '不限张数';
      if (key==='max-improvements' && raw==='any') value='不限';
      if (key==='around') value=({start:'出生点',wonder:'主奇观',plot:'任意地块',settle:'可坐城格'})[raw] || raw;
      if (key==='checks') value=schemeUI.describe(raw);
      if (key==='leader') value=[...civilizations.values()].flat().find(l=>l.key===raw)?.name ?? (raw==='RANDOM'?'随机文明':raw);
      if (['natural','flex'].includes(key)) value='开启';
      dl.append(element('dt',label),element('dd',value));
    }
    if(dl.childElementCount) list.append(element('h3',title),dl);
  }
  section(title,[
    ['hemisphere','出生半球'],['checks','附加资源条件'],
    ['openingText','筛选方式'],['report','结果明细'],['same-resource','任一同种资源至少',' 份'],
    ['wonder','主自然奇观'],['second','第二自然奇观'],['max-gap','奇观间距上限'],['hills','丘陵至少',' 格'],['forest','森林或雨林至少',' 格'],['both','带森林或雨林的丘陵至少',' 格'],
    ['around','统计中心'],['from','起始环',' 环'],['radius','结束环',' 环'],['resource','指定资源'],['min','指定资源至少',' 份'],['min-res','资源总数至少',' 份'],['lux','奢侈资源至少',' 份'],['horses','马至少',' 份'],
    ['cluster-singletons','区域孤品至少',' 种'],['cluster-radius','扩张半径上限',' 环'],
    ['continent-singletons','每洲孤品至少',' 种'],['min-continents','达标大陆至少',' 洲'],
    ['waterText','水上资源'],['singletons','孤品至少',' 种'],['monopolies','可垄断至少',' 种'],['monopoly-resource','限定奢侈品'],['max-improvements','每种改良上限',' 处']
  ]);
  section('自定义规则',[['filter','筛选公式'],['score','评分公式']]);
  section('出生点',[['leader','领袖'],['game','游戏种子'],['ai','随机 AI'],['minors','城邦数'],['exclude-city-states','城邦池'],['natural','仅天然资源'],['flex','浮动 AI'],['max-distance','主奇观距离上限',' 格'],['second-distance','第二奇观距离上限',' 格'],['min-city-gap','城邦间距下限',' 格']]);
  if(shared) {
    section('地图设置',[['map','地图类型'],['size','地图尺寸'],['temperature','气温'],['age','世界年龄'],['rainfall','降雨量'],['sea','海平面'],['resources','资源丰富度'],['start','起始位置'],['ley','地脉'],['exclude-wonders','自然奇观池']]);
    section('扫描设置',[['first',document.querySelector('label:has(#first)').firstChild.textContent.trim()],['count','扫描张数'],['threads','线程数'],['collectText','命中后'],['seed-list','地图种子清单']]);
  }
  conditionButton.hidden=false;
}

function restoreScan(params) {
  form.reset();autoWater.delete(form);
  manualScan.restore(params);
  // 旧网页任务总会传改良上限并生成全部明细；续跑仍使用后端保存的原始表单。
  if (!params.leader && !params.report && params['max-improvements']) form.elements.report.value='full';
  for (const [key,value] of Object.entries(params)) {
    const field=form.elements.namedItem(key);
    if (!field) continue;
    if (field.type==='checkbox') field.checked=['on','1','true'].includes(String(value));
    else field.value=value==='any'?'':value;
  }
  if (!params.wonder) $('wonder').value='';
  if (params['seed-list']) {
    $('preset').value='list';$('seedList').value=params['seed-list'].replaceAll(',','\n');
  } else {
    $('preset').value=[...$('preset').options].some(o=>o.value===params.count)?params.count:'';
  }
}
