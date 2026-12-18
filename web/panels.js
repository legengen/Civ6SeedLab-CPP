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
function displayConditions(options) {
  const params={...options,waterText:options.water?'计入':'不计入'};
  if(form.elements.namedItem('collect')) params.collectText=options.collect?'继续收集':'停止筛选';
  if(params['cluster-singletons'] && !params['cluster-radius']) params['cluster-radius']='10';
  if(!params.monopolies && !params['monopoly-resource']) delete params['max-improvements'];
  const list=conditions.lastElementChild;
  list.replaceChildren();
  const has=key=>params[key]!=null && params[key]!=='';
  function section(title, fields) {
    const dl=element('dl');
    for(const [key,label,unit=''] of fields) {
      if (!has(key)) continue;
      const raw=String(params[key]);
      const field=form.elements.namedItem(key);
      const option=field?.options && [...field.options].find(o=>o.value===raw);
      let value=option?.text ?? raw+unit;
      if (key==='count') value=Number(raw) ? number(raw)+' 张' : '不限张数';
      if (key==='max-improvements' && raw==='any') value='不限';
      if (key==='around') value=raw==='start'?'出生点':'主奇观';
      if (key==='leader') value=[...civilizations.values()].flat().find(l=>l.key===raw)?.name ?? (raw==='RANDOM'?'随机文明':raw);
      if (['natural','flex'].includes(key)) value='开启';
      dl.append(element('dt',label),element('dd',value));
    }
    if(dl.childElementCount) list.append(element('h3',title),dl);
  }
  section('筛选条件',[
    ['wonder','主自然奇观'],['second','第二自然奇观'],['max-gap','奇观间距上限'],['hills','丘陵至少',' 格'],['forest','森林或雨林至少',' 格'],['both','带森林或雨林的丘陵至少',' 格'],
    ['around','统计中心'],['from','起始环',' 环'],['radius','结束环',' 环'],['resource','指定资源'],['min','指定资源至少',' 份'],['min-res','资源总数至少',' 份'],['lux','奢侈资源至少',' 份'],['horses','马至少',' 份'],
    ['cluster-singletons','区域孤品至少',' 种'],['cluster-radius','扩张半径上限',' 环'],
    ['continent-singletons','每洲孤品至少',' 种'],['min-continents','达标大陆至少',' 洲'],
    ['waterText','水上资源'],['singletons','孤品至少',' 种'],['monopolies','可垄断至少',' 种'],['monopoly-resource','限定奢侈品'],['max-improvements','每种改良上限',' 处']
  ]);
  section('自定义规则',[['filter','筛选公式'],['score','评分公式']]);
  section('出生点',[['leader','领袖'],['game','游戏种子'],['ai','随机 AI'],['minors','城邦数'],['natural','仅天然资源'],['flex','浮动 AI'],['max-distance','主奇观距离上限',' 格'],['second-distance','第二奇观距离上限',' 格'],['min-city-gap','城邦间距下限',' 格']]);
  section('地图设置',[['map','地图类型'],['size','地图尺寸'],['temperature','气温'],['age','世界年龄'],['rainfall','降雨量'],['sea','海平面'],['resources','资源丰富度'],['start','起始位置'],['ley','地脉']]);
  section('扫描设置',[['first',document.querySelector('label:has(#first)').firstChild.textContent.trim()],['count','扫描张数'],['threads','线程数'],['collectText','命中后'],['seed-list','地图种子清单']]);
  conditionButton.hidden=false;
}

function restoreScan(params) {
  form.reset();autoWater.delete(form);
  for (const [key,value] of Object.entries(params)) {
    const field=form.elements.namedItem(key);
    if (!field) continue;
    if (field.type==='checkbox') field.checked=!!value;
    else field.value=value==='any'?'':value;
  }
  if (!params.wonder) $('wonder').value='';
  if (params['seed-list']) {
    $('preset').value='list';$('seedList').value=params['seed-list'].replaceAll(',','\n');
  } else {
    $('preset').value=[...$('preset').options].some(o=>o.value===params.count)?params.count:'';
  }
}
