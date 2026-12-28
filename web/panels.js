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
  }
  function update() {
    const opening=$('scanWithStarts').checked, size=sizeOptions();
    const minors=$('scanMinors').value===''?size.minors:+$('scanMinors').value;
    $('scanOpening').disabled=$('scanOpening').hidden=!opening;
    showField('scanReport',!opening);
    $('scanReport').disabled=busy || opening;
    $('scanModeHint').textContent=opening?'选领袖和游戏种子，每图直接预测开局。只看天然图或大陆孤品请切换到「只筛地图」。'
      :'不分配文明和城邦，不计开局补放。命中后仍可反查出生点。';
    let warning='';
    if (opening && (+$('scanAI').value>size.maxAI || minors>size.maxMinors))
      warning=`${size.name}地图最多 ${size.maxAI} 个随机 AI、${size.maxMinors} 个城邦，请调整人数或地图尺寸。`;
    return {cities:opening?[minors]:[],warning};
  }
  function restore(params) {
    $('scanWithStarts').checked=!!params.leader;
    if (params.size) $('size').value=params.size;
    sizeOptions(params);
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
  for (const field of document.querySelectorAll('.map-settings select,#startAround,#cityMode')) addChoices(field);
  addChoices($('leaderMode'), null, true);
  addChoices($('startWater'),['水上资源','不计入','计入']);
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
        const details=event.target.closest('details');
        if(details) details.open=true;
      } else event.preventDefault();
    }, true);
    showPanel(tabs[0].getAttribute('aria-controls'));
    refreshChoices(panel);
  }
}

// 计算方式是本机偏好，不随地图条件保存或切换。只向启动／续跑接口发送，预览和反查无需关心。
const computeUI=(()=>{
  const field=$('computeBackend'),note=$('computeHint'),key='seedlab.compute';
  let info,refreshing=false;
  function select(value) {
    const match=[...field.options].find(o=>o.value===value && !o.disabled);
    if(!match)return;
    for(const o of field.options)o.defaultSelected=o===match;
    field.value=value;
  }
  function hint(){
    if(!info)return;
    const device=info.device?.replace(/^NVIDIA /,'');
    const profile=info.maps?.[$('mapType').value];
    const minimum=profile?.autoMin?.[+$('size').value]??info.autoMin;
    if(!info.available) note.textContent=`${info.reason}，使用 CPU。`;
    else if(field.value==='cpu') note.textContent='仅使用 CPU，不启用显卡加速。';
    else if($('preset').value==='list') note.textContent='种子清单使用 CPU。GPU 仅支持连续扫描。';
    else if(field.value==='auto' && +$('count').value<minimum)
      note.textContent=`本次使用 CPU。连续扫描 ${number(minimum)} 张起自动启用 GPU。`;
    else if(+$('count').value<minimum) note.textContent=`${device} 与 CPU 协同计算。扫描量较小时，启动显卡可能更慢。`;
    else note.textContent=profile?.cpuLand
      ? `CPU 先生成海陆，${device} 负责山脉、气候和大陆分区。`
      : `${device} 从地图种子开始生成地形，CPU 接续河流、奇观和筛选。`;
  }
  async function setup(){
    try {info=await request('/api/compute');}
    catch {info={available:false,offline:true,reason:'无法检测显卡'};}
    if(info.autoMin===0)return; // 常规纯 CPU 构建不显示无法启用的设置。
    if(info.autoMin)document.title+=' · GPU 实验版';
    field.querySelector('[value=gpu]').disabled=!info.available;
    try {select(localStorage.getItem(key));} catch {}
    field.onchange=()=>{
      select(field.value);hint();
      try {localStorage.setItem(key,field.value);} catch {}
    };
    $('count').addEventListener('input',hint);
    addChoices(field,null,true);
    field.parentElement.setAttribute('aria-describedby',note.id);
    $('computeBlock').hidden=false;
    hint();refreshChoices(form);
  }
  function status(s){
    // 只在新增已编译的尺寸或边界时刷新，避免任务轮询重复传输全部地图配置。
    if(info?.available && s.gpuCache!=null && info.gpuCache!==s.gpuCache && !refreshing){
      refreshing=true;
      request('/api/compute').then(data=>{info=data;hint();}).catch(()=>{}).finally(()=>{refreshing=false;});
    }
    const label={cpu:'CPU',gpu:'GPU + CPU','gpu-cpu':'GPU → CPU',initializing:s.running?'正在初始化 GPU':'GPU 初始化未完成'}[s.backend];
    const el=$('computeStatus');
    el.hidden=!label || (!s.autoMin && s.backend==='cpu');
    el.textContent=el.hidden?'':[s.revision?'本段 '+label:label,s.backendDetail].filter(Boolean).join(' · ');
    el.title=el.textContent;
  }
  return {setup,hint,status,query:()=>'?backend='+(info?.offline?'cpu':field.value)};
})();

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
  const params={...requirements.normalize(options),waterText:requirements.flag(options.water)?'计入':'不计入',openingText:options.leader?'同时筛出生点':'只筛地图'};
  params.around ||= params.leader?'start':params.wonder?'wonder':'全图';
  if(form.elements.namedItem('collect')) params.collectText=options.collect?'继续收集':'停止筛选';
  if(params['cluster-singletons'] && !params['cluster-radius']) params['cluster-radius']='10';
  if(params.report==='auto' && !/:(singletons|monopolies):/.test(params.checks||'') &&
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
      if (key==='checks') value=requirements.describe(raw,params);
      if (key==='wonder' || key==='second') value=names.get(raw)||raw;
      if (key==='leader') value=[...civilizations.values()].flat().find(l=>l.key===raw)?.name ?? (raw==='RANDOM'?'随机文明':raw);
      if (['natural','flex'].includes(key)) value='开启';
      dl.append(element('dt',label),element('dd',value));
    }
    if(dl.childElementCount) list.append(element('h3',title),dl);
  }
  section(title,[
    ['hemisphere','出生半球'],['checks','筛选条件'],
    ['openingText','筛选方式'],['report','结果明细'],
    ['wonder','主自然奇观'],['second','第二自然奇观'],['max-gap','奇观间距上限'],['hills','丘陵至少',' 格'],['forest','森林或雨林至少',' 格'],['both','带森林或雨林的丘陵至少',' 格'],
    ['around','汇总中心'],['from','汇总起始环',' 环'],['radius','汇总结束环',' 环'],
    ['cluster-singletons','区域孤品至少',' 种'],['cluster-radius','扩张半径上限',' 环'],
    ['continent-singletons','每洲孤品至少',' 种'],['min-continents','达标大陆至少',' 洲'],
    ['waterText','明细计水上'],['max-improvements','汇总改良上限',' 处']
  ]);
  section('自定义规则',[['filter','筛选公式'],['score','评分公式']]);
  section('出生点',[['leader','领袖'],['game','游戏种子'],['ai','随机 AI'],['minors','城邦数'],['exclude-city-states','城邦池'],['natural','明细仅天然'],['flex','浮动 AI'],['max-distance','主奇观距离上限',' 格'],['second-distance','第二奇观距离上限',' 格'],['min-city-gap','城邦间距下限',' 格']]);
  if(shared) {
    section('地图设置',[['map','地图类型'],['size','地图尺寸'],['temperature','气温'],['age','世界年龄'],['rainfall','降雨量'],['sea','海平面'],['resources','资源丰富度'],['start','起始位置'],['ley','地脉'],['exclude-wonders','自然奇观池']]);
    section('扫描设置',[['first',document.querySelector('label:has(#first)').firstChild.textContent.trim()],['count','扫描张数'],['threads','线程数'],['collectText','命中后'],['seed-list','地图种子清单']]);
  }
  conditionButton.hidden=false;
}

function restoreScan(params) {
  form.reset();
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
