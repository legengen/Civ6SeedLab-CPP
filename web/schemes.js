'use strict';
// 编辑区只复用一份手动表单。共享设置不进模板，历史结果也不读取正在编辑的草稿。
const schemeUI=(()=>{
  const commonKeys=new Set(['map','size','temperature','age','rainfall','sea','resources','start','ley',
    'exclude-wonders','first','count','threads','seed-list']);
  const part=(obj,common)=>Object.fromEntries(Object.entries(obj).filter(([key])=>commonKeys.has(key)===common));
  const defaultName='方案 1';
  let draft=[],active=0,group=0,original=[],selected=0;
  const dialog=$('schemeLibrary');
  const hasVariants=()=>draft.length>1 || draft.some(s=>s.groups.length>1);
  const checks=() => [...$('checkRows').children];
  const centers={start:'玩家出生点',wonder:'主自然奇观',second:'第二自然奇观',window:'同一逐格中心',world:'全图'};
  const metrics={total:'资源总数',lux:'奢侈资源',same:'任一同种最多'};
  const clone=value=>JSON.parse(JSON.stringify(value));
  function button(label,fn) {
    const b=element('button',label,'subtle');b.type='button';b.onclick=fn;return b;
  }
  function changed() {
    form.dispatchEvent(new Event('input',{bubbles:true}));
    sync();
  }
  function addCheck(text) {
    const row=element('div',null,'check-row');
    const fallback=$('scanAround').value;
    const [center,from,to,metric,op,n]=text?text.split(':'):
      [['plot','settle'].includes(fallback)?'window':fallback||($('wonder').value?'wonder':'world'),'1','3','total','ge','1'];
    function field(key,title,type,value,choices) {
      const label=element('label',title),control=document.createElement(type==='list'?'select':'input');
      control.dataset.key=key;
      if (type==='list') {
        for(const [id,name] of Object.entries(choices)) control.add(new Option(name,id));
        if(key==='metric') for(const opt of $('resource').querySelectorAll('optgroup')) control.append(opt.cloneNode(true));
      } else {
        control.type='number';control.min=key==='value'?0:1;control.max=key==='value'?6996:128;
      }
      control.required=true;control.value=value;label.append(control);row.append(label);
      return control;
    }
    field('center','统计中心','list',center,centers);
    const resource=field('metric','指标 / 资源','list',metric,metrics);
    resource.onchange=()=>{if(['3','5','23','32','51'].includes(resource.value)) $('water').checked=true;};
    field('from','起始环','number',center==='world'?1:from);
    field('to','结束环','number',center==='world'?3:to);
    field('op','比较','list',op,{ge:'至少',le:'至多'});
    field('value','数量','number',n);
    row.append(button('移除',()=>{row.remove();changed();}));
    $('checkRows').append(row);
    row.addEventListener('input',()=>sync());
    return row;
  }
  function checkValues(row) {
    const values=Object.fromEntries([...row.querySelectorAll('[data-key]')].map(f=>[f.dataset.key,f.value]));
    if(values.center==='world') values.from=values.to='0';
    return values;
  }
  function warning() {
    const enabled={start:$('scanWithStarts').checked,wonder:!!$('wonder').value,second:!!$('second').value,
      window:['plot','settle'].includes($('scanAround').value),world:true};
    let issue='';
    $('addCheck').disabled=checks().length>=16;
    for(const row of checks()) {
      const c=checkValues(row);
      const limit=c.center==='window'?4:128;
      for(const op of row.querySelector('[data-key=center]').options) op.disabled=!enabled[op.value];
      for(const f of row.querySelectorAll('[data-key=from],[data-key=to]')) {
        f.disabled=c.center==='world';f.max=limit;
      }
      if(!enabled[c.center]) issue='新增要求的统计中心未启用，请重新选择。';
      else if(+c.from>+c.to || +c.to>limit) issue=`请检查新增要求的环数，最大 ${limit} 环。`;
      else if(['3','5','23','32','51'].includes(c.metric) && c.op==='ge' && +c.value && !$('water').checked)
        issue='新增要求需要水上资源，请选择「计入」。';
    }
    return issue;
  }
  function describe(text) {
    return text.split(';').map(line=>{
      const [center,from,to,metric,op,n]=line.split(':');
      return centers[center]+(center==='world'?'':` ${from}–${to} 环`)+` · ${metrics[metric]||resourceNames.get(+metric)} ${op==='ge'?'≥':'≤'} ${n}`;
    }).join('；');
  }
  function read() {
    const body=new URLSearchParams();appendFields(body,form);
    if($('preset').value==='list') body.set('seed-list',parseSeedList($('seedList').value).seeds.join(','));
    if(checks().length) body.set('checks',checks().map(row=>{
      const c=checkValues(row);return [c.center,c.from,c.to,c.metric,c.op,c.value].join(':');
    }).join(';'));
    return Object.fromEntries(body);
  }
  function capture() {
    const all=read();draft[active].groups[group]=part(all,false);return part(all,true);
  }
  function encode(scheme) {
    const value=new URLSearchParams({name:scheme.name});
    scheme.groups.forEach((p,i)=>value.set('group'+(i+1),new URLSearchParams(p)));
    return value.toString();
  }
  function decode(text) {
    const values=new URLSearchParams(text), groups=[];
    for(let i=1;values.has('group'+i);i++) groups.push(Object.fromEntries(new URLSearchParams(values.get('group'+i))));
    return {name:values.get('name'),groups};
  }
  function serialize(common,items) {
    const body=new URLSearchParams(common);
    items.forEach((scheme,i)=>body.set('scheme'+(i+1),encode(scheme)));
    return body;
  }
  function submit() {
    const common=capture();
    // 保持默认单方案的请求、CSV 和历史分页兼容。
    if(draft.length===1 && draft[0].name===defaultName && draft[0].groups.length===1)
      return new URLSearchParams({...common,...draft[0].groups[0]});
    return serialize(common,draft);
  }
  // 单方案默认不占用一整行切换器。菜单放在弹窗顶层，窄屏也不会被表单裁掉。
  const menu=$('schemeMenu');
  function positionMenu() {
    const rect=$('schemeMenuButton').getBoundingClientRect();
    menu.style.top=`${rect.bottom+8}px`;
    menu.style.right=`min(${innerWidth-rect.right}px, 100vw - var(--menu-width) - 12px)`;
  }
  menu.onbeforetoggle=e=>{if(e.newState==='open') positionMenu();};
  menu.addEventListener('click',e=>{if(e.target.closest('button')) menu.hidePopover();},true);
  window.addEventListener('resize',()=>{if(menu.matches(':popover-open')) positionMenu();});
  function paint() {
    const current=draft[active];
    const multiple=draft.length>1, alternatives=current.groups.length>1;
    const named=multiple || current.name!==defaultName;
    $('schemeLine').hidden=!named && !alternatives;
    $('schemeSwitch').hidden=!named;
    $('schemeSelect').replaceChildren(...draft.map((s,i)=>new Option(s.name,i)));
    $('schemeSelect').value=active;
    $('alternativeGroups').hidden=!alternatives;
    $('groupSelect').replaceChildren(...current.groups.map((p,i)=>new Option(`第 ${i+1} 套 / 共 ${current.groups.length} 套`,i)));
    $('groupSelect').value=group;
    $('addGroup').disabled=current.groups.length>=8;
    $('addScheme').disabled=draft.length>=16;
    $('schemeHint').textContent=(multiple?`共 ${draft.length} 个方案，分别保留结果。`:'')+
      (alternatives?'当前方案按顺序匹配，只保留首套命中的结果。':'填写的条件需同时满足，留空不限。');
  }
  function load(common,i,j) {
    active=i;group=j;
    const p=draft[i].groups[j];
    $('checkRows').replaceChildren();restoreScan({...common,...p});
    if(p.checks) for(const line of p.checks.split(';')) addCheck(line);
    paint();sync();
  }
  function reset() {
    draft=[{name:defaultName,groups:[{}]}];active=group=0;
    $('checkRows').replaceChildren();paint();
  }
  function restore(params) {
    const common=part(params,true);
    original=[];selected=0;
    for(let i=1;params['scheme'+i];i++) original.push(decode(params['scheme'+i]));
    draft=original.length?clone(original):[{name:defaultName,groups:[part(params,false)]}];
    load(common,0,0);
    if(!original.length) displayConditions(params);
    else original.forEach(s=>s.groups.forEach((p,j)=>displayConditions({...common,...p},
      `${s.name} · 第 ${j+1} 套`,s!==original[0]||j!==0,!j && s===original[0])));
  }
  function snapshot(item) {
    return item.方案编号 ? original[+item.方案编号-1].groups[+item.条件组-1] : scanSnapshot;
  }
  function nextName() {
    let i=1;while(draft.some(s=>s.name===`方案 ${i}`)) i++;return `方案 ${i}`;
  }
  function valid() {
    if(form.reportValidity() && $('warning').hidden) return true;
    paint();return false;
  }
  $('schemeSelect').onchange=()=>{const i=+$('schemeSelect').value;if(valid()) load(capture(),i,0);};
  $('groupSelect').onchange=()=>{const j=+$('groupSelect').value;if(valid()) load(capture(),active,j);};
  $('addScheme').onclick=()=>{
    if(!valid()) return;
    const common=capture();
    draft.push({name:nextName(),groups:[{leader:'RANDOM',game:'93300000',wonder:'15',around:'start',from:'1',radius:'3'}]});
    load(common,draft.length-1,0);changed();
  };
  $('addGroup').onclick=()=>{
    if(!valid()) return;
    const common=capture(),groups=draft[active].groups;
    groups.push({...groups[group]});load(common,active,groups.length-1);changed();
  };
  $('removeGroup').onclick=()=>{
    if(!confirm(`移除当前方案的第 ${group+1} 套条件？`)) return;
    const common=capture();draft[active].groups.splice(group,1);load(common,active,0);changed();
  };
  $('addCheck').onclick=()=>{
    const row=addCheck();changed();
    row.querySelector('select').focus({preventScroll:true});
    row.scrollIntoView({block:'nearest'});
  };

  // 方案库存 SQLite。只交换条件数据，导入后先由同一套 C++ 参数解析器检查。
  const post=(path,body)=>request('/api/schemes/'+path,{method:'POST',body});
  const error=e=>{$('libraryError').textContent=e?.message||'';};
  let saved=[];
  function checked() {return [...$('savedSchemes').querySelectorAll('input:checked')].map(box=>decode(saved[box.value].form));}
  function syncLibrary() {
    const n=checked().length;
    $('loadSchemes').disabled=!n || n>16;
    $('appendSchemes').disabled=!n || n+draft.length>16;
  }
  function paintLibrary() {
    error();const list=$('runningSchemes');list.replaceChildren();
    draft.forEach((s,i)=>{
      const line=element('div',null,'library-row');
      const name=button(s.name,()=>{load(capture(),i,0);dialog.close();});
      name.className='edit-scheme';name.title='切换到此方案';
      const rename=button('改名',()=>{
        const value=prompt('方案名称',s.name)?.trim();if(!value || value===s.name)return;
        if(draft.some(x=>x.name===value)||/^[=+@-]|[,"|\u0000-\u001f]/.test(value)||new TextEncoder().encode(value).length>96)
          return error(Error('名称重复或格式不正确，请换个名称。'));
        s.name=value;paint();paintLibrary();changed();
      });
      const copy=button('复制',()=>{
        const common=capture();draft.push({...clone(s),name:nextName()});load(common,draft.length-1,0);paintLibrary();changed();
      });copy.disabled=draft.length>=16;
      const save=button('保存',async()=>{
        if(saved.some(x=>x.name===s.name) && !confirm(`替换本机方案「${s.name}」？`))return;
        try {await post('save',serialize({size:$('size').value},[s]));await showLibrary();} catch(e){error(e);}
      });
      const remove=button('移除',()=>{
        const common=capture();draft.splice(i,1);load(common,i<active?active-1:Math.min(active,draft.length-1),0);paintLibrary();changed();
      });remove.disabled=draft.length===1;
      line.append(name,element('span',s.groups.length+' 套条件','note'),rename,copy,save,remove);list.append(line);
    });
    const library=$('savedSchemes');library.replaceChildren();
    if(!saved.length) library.append(element('p','还没有保存的方案。点击上方“保存”即可复用。','note'));
    saved.forEach((s,i)=>{
      const line=element('div',null,'library-row'),label=element('label',null,'check');
      const box=document.createElement('input');box.type='checkbox';box.value=i;box.onchange=syncLibrary;
      label.append(box,element('span',s.name));
      const remove=button('删除',async()=>{
        if(!confirm(`删除本机保存的「${s.name}」？不影响历史任务。`))return;
        try {await post('delete',new URLSearchParams({name:s.name}));await showLibrary();}catch(e){error(e);}
      });
      line.append(label,element('span',decode(s.form).groups.length+' 套条件','note'),remove);library.append(line);
    });
    syncLibrary();
  }
  async function showLibrary() {
    try {saved=await request('/api/schemes');paintLibrary();if(!dialog.open)dialog.showModal();}
    catch(e) {showError(e.message);}
  }
  $('manageSchemes').onclick=()=>{capture();showLibrary();};
  $('closeLibrary').onclick=()=>dialog.close();
  async function use(items,append=false) {
    if(!items.length||items.length>16||items.some(s=>typeof s.name!=='string'||!Array.isArray(s.groups)||!s.groups.length||s.groups.length>8))
      throw Error('需要 1–16 个方案，每个方案含 1–8 组条件。');
    const common=capture(),next=append?[...draft,...items]:items;
    await post('check',serialize(common,next));
    const leaders=new Set([...$('scanLeader').options].map(o=>o.value));
    for(const s of items) for(const g of s.groups)
      if(g.leader && !leaders.has(g.leader)) throw Error(`${s.name} 的领袖请使用完整的 LEADER_ 键或 RANDOM。`);
    if(!append && !confirm('用所选方案替换当前编辑的筛选条件？共享地图设置与历史任务不变。'))return;
    const index=append?draft.length:0;
    draft=next.map(s=>decode(encode(s)));load(common,index,0);changed();dialog.close();
  }
  $('appendSchemes').onclick=()=>use(checked(),true).catch(error);
  $('loadSchemes').onclick=()=>use(checked()).catch(error);
  $('exportSchemes').onclick=()=>{
    const a=document.createElement('a');a.download='文明VI-筛选方案.json';
    a.href=URL.createObjectURL(new Blob([JSON.stringify({version:1,schemes:draft},null,2)],{type:'application/json'}));
    a.click();setTimeout(()=>URL.revokeObjectURL(a.href),3000);
  };
  $('importSchemes').onclick=()=>$('schemeFile').click();
  $('schemeFile').onchange=async()=>{
    const file=$('schemeFile').files[0];if(!file)return;
    try {
      if(file.size>1024*1024)throw Error('方案文件不能超过 1 MiB。');
      const data=JSON.parse(await file.text());
      if(data.version!==1||!Array.isArray(data.schemes))throw Error('无法识别此方案文件。');
      await use(data.schemes);
    } catch(e) {error(e);}
    finally {$('schemeFile').value='';}
  };

  // 总览每图一行。方案页按自己的 SQLite 下标翻页，不能从最近 250 行里临时过滤。
  function view(status) {
    const bar=$('schemeResults');bar.hidden=!status.schemes;
    if(!status.schemes) return status;
    const panes=[{name:'全部命中',hits:status.hits},...status.schemes];
    if(!panes[selected])selected=0;
    if(bar.childElementCount!==panes.length) {
      bar.replaceChildren(...panes.map((_,i)=>button('',()=>{
        if(selected===i)return;
        selected=i;changeSchemeView();
      })));
    }
    panes.forEach((p,i)=>{
      const b=bar.children[i];b.textContent=`${p.name} · ${number(p.hits)}`;
      b.setAttribute('aria-pressed',String(selected===i));
    });
    return {...status,scheme:selected,rowTotal:panes[selected].hits};
  }
  function mixed() {return original.length>0 && (!selected || original[selected-1].groups.length>1);}
  function clear() {selected=0;original=[];$('schemeResults').hidden=true;}
  function label(item) {
    const s=original[+item.方案编号-1];
    return s ? s.name+(s.groups.length>1?` · 第 ${item.条件组} 套`:'') : '';
  }
  function otherHits(item) {
    if(selected || !item.命中方案编号)return [];
    return item.命中方案编号.split('|').filter(id=>id!==item.方案编号).map(id=>original[+id-1].name);
  }
  return {reset,restore,submit,warning,describe,snapshot,view,mixed,clear,label,otherHits,
    selected:()=>selected,count:()=>draft.length,hasVariants,hasChecks:()=>!!$('checkRows').childElementCount};
})();
