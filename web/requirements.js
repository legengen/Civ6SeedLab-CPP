'use strict';
// 找图和反查共用同一组平级条件。显示范围不参与新条件的编解码，只在读取旧任务时继承一次。
const requirements=(()=>{
  const metrics={total:'资源总数',lux:'奢侈资源',strategic:'战略资源',bonus:'加成资源',same:'同种资源最多'};
  const centers={start:'玩家出生点',wonder:'主自然奇观',second:'第二自然奇观',settle:'任意可坐城格',plot:'任意地块',world:'全图'};
  const comparisons={ge:'≥',le:'≤',eq:'='};
  const surfaces={land:'仅陆地',water:'仅水域',all:'陆地和水域'};
  const sources={final:'含开局补放',natural:'仅保留的天然资源'};
  const local=center=>center==='plot'||center==='settle';
  const flag=v=>['on','1','true'].includes(String(v));
  const sea=id=>['3','5','23','32','51'].includes(id);
  const metricName=key=>metrics[key]||resourceNames.get(+key);
  // 恢复时将旧的五个独立下限和六字段列表展开为新行，不修改 SQLite 中原任务及续跑参数。
  function normalize(params,reverse=false) {
    const p={...params},lines=[];
    const center=local(p.around)?'window':p.around||((reverse||p.leader)?'start':p.wonder?'wonder':'world');
    const defaults=[flag(p.water)?'all':'land',flag(p.natural)?'natural':'final'];
    const add=(metric,n)=>lines.push([center,center==='world'?0:p.from||1,center==='world'?0:p.radius||3,metric,'ge',n,...defaults].join(':'));
    for(const [key,metric] of [['min-res','total'],['lux','lux'],['horses','42'],['same-resource','same']]) {
      if(+p[key]>0)add(metric,p[key]);
      delete p[key];
    }
    if(p.resource!=null && p.resource!=='')add(p.resource,p.min||1);
    delete p.resource;delete p.min;
    if(p.checks)for(const line of p.checks.split(';'))lines.push(line.split(':').length===6?[line,...defaults].join(':'):line);
    if(lines.length)p.checks=lines.join(';');
    return p;
  }
  function describe(text,around,opening) {
    return text.split(';').map(line=>{
      const [center,a,b,metric,op,n,surface,source]=line.split(':');
      const range=center==='world'?'':a===b?` 第 ${a} 环`:` ${a}–${b} 环`;
      return `${centers[center==='window'?around:center]}${range} · ${metricName(metric)} ${comparisons[op]} ${n}（${surfaces[surface]}${opening?'，'+sources[source]:''}）`;
    }).join('；');
  }
  function showValues(cell,item) {
    const text=item.条件实测 || item.附加资源实测;
    if(!text)return;
    for(const value of text.split(' · ')) {
      const title=value.replace(/^主奇观/,item.主奇观||'主奇观').replace(/^第二奇观/,names.get(item.第二奇观编号)||'第二奇观');
      cell.append(element('small',title,'check-value'));
    }
  }
  function button(text,fn,cls='',title=text) {
    const el=element('button',text,cls);el.type='button';el.title=title;el.setAttribute('aria-label',title);el.onclick=fn;return el;
  }
  // 搜索器只在添加或更换指标时打开。取消不会插入半条条件。
  let picker,search,list,groups,choose,current;
  function refresh() {
    const query=search.value.trim();list.replaceChildren();
    for(const [title,items] of groups) {
      const shown=items.filter(([,name])=>name.includes(query)||title.includes(query));
      if(!shown.length)continue;
      const section=element('section');section.append(element('h4',title));
      for(const [key,name] of shown) {
        const option=button(name,()=>{picker.close();choose(key);});
        option.dataset.metric=key;option.setAttribute('aria-pressed',String(key===current));section.append(option);
      }
      list.append(section);
    }
    if(!list.childElementCount)list.append(element('p','没有匹配的指标或资源','note'));
    list.scrollTop=0;
  }
  function setup(resources) {
    picker=element('dialog',null,'metric-picker');search=element('input');list=element('div',null,'metric-list');
    groups=[['汇总指标',Object.entries(metrics)]];
    for(const [group,name] of [['S','战略资源'],['L','奢侈资源'],['B','加成资源']])
      groups.push([name,resources.filter(r=>r.group===group).map(r=>[String(r.id),r.name])]);
    const head=element('div',null,'requirement-title');
    head.append(element('h3','选择指标或资源'),button('×',()=>picker.close(),'','关闭'));
    picker.setAttribute('aria-label','选择指标或资源');search.type='search';search.placeholder='搜索指标或资源名称';
    search.setAttribute('aria-label',search.placeholder);search.oninput=refresh;
    search.onkeydown=e=>{if(e.key==='Enter' && !e.isComposing){e.preventDefault();list.querySelector('button')?.click();}};
    picker.append(head,search,list);document.body.append(picker);
  }
  function pick(fn,selected) {
    choose=fn;current=selected;search.value='';refresh();picker.showModal();search.focus();
  }
  function editor(reverse=false) {
    const root=$(reverse?'startCheckRows':'checkRows'),addButton=$(reverse?'addStartCheck':'addCheck');
    const opening=()=>reverse||$('scanWithStarts').checked;
    const wonder=()=>reverse?($('targetMode').value==='plot'?'':$('startWonder').value):$('wonder').value;
    const second=()=>wonder() && $(reverse?'startSecond':'second').value;
    const rows=()=>[...root.children].filter(r=>!r.disabled);
    const get=(row,key)=>row.querySelector(`[data-key="${key}"]`);
    const values=row=>Object.fromEntries([...row.querySelectorAll('[data-key]')].map(f=>[f.dataset.key,f.value]));
    const changed=()=>root.dispatchEvent(new Event('change',{bubbles:true}));
    function insert(data,after) {
      const row=element('fieldset',null,'check-row'),line=element('div',null,'check-line');
      const extra=element('div',null,'check-extra'),summary=element('span',null,'check-summary');
      const range=element('div',null,'check-range'),quantity=element('div',null,'check-quantity');
      function control(key,label,items) {
        const el=element(items?'select':'input');el.dataset.key=key;el.setAttribute('aria-label',label);el.title=label;
        if(items) {
          for(const [value,title] of Object.entries(items))if(!reverse||!local(value)) el.add(new Option(title,value));
        } else {
          el.type='number';el.inputMode='numeric';el.min=key==='value'?0:1;el.max=key==='value'?6996:128;
        }
        el.required=true;el.value=data[key];return el;
      }
      const center=control('center','统计中心',centers),from=control('from','起始环'),to=control('to','结束环');
      const op=control('op','比较',comparisons),n=control('value','数量');
      const surface=control('surface','地块范围',surfaces),source=control('source','资源来源',sources);
      const metric=element('input');metric.type='hidden';metric.dataset.key='metric';metric.value=data.metric;
      const select=button(metricName(metric.value),()=>pick(key=>{
        metric.value=key;select.textContent=metricName(key);
        select.setAttribute('aria-label','更换指标或资源：'+metricName(key));
        if(sea(key) && surface.value==='land'){surface.value='water';surface.dataset.auto='1';}
        else if(surface.dataset.auto && !sea(key))surface.value='land';
        if(!sea(key))delete surface.dataset.auto;
        changed();
      },metric.value),'metric-button','更换指标或资源：'+metricName(metric.value));
      surface.onchange=()=>delete surface.dataset.auto;
      if(data.auto)surface.dataset.auto='1';
      range.append(from,element('span','–'),to,element('span','环'));
      quantity.append(op,n,element('span','份'));
      const more=button('···',()=>{
        extra.hidden=!extra.hidden;more.setAttribute('aria-expanded',String(!extra.hidden));
        if(!extra.hidden)extra.scrollIntoView({block:'nearest'});
      },'check-more','本条设置与复制');
      more.setAttribute('aria-expanded','false');extra.hidden=true;
      const remove=button('×',()=>{row.remove();changed();},'check-remove','删除条件');
      line.append(center,range,metric,select,quantity,more,remove);
      const scope=element('label','地块范围'),layer=element('label','资源来源');scope.append(surface);layer.append(source);
      const actions=element('div',null,'check-actions');
      function move(step) {
        const active=rows(),target=active[active.indexOf(row)+step];
        if(step<0)target.before(row);else target.after(row);
        changed();row.scrollIntoView({block:'nearest'});
      }
      actions.append(button('↑',()=>move(-1),'move-up','上移条件'),button('↓',()=>move(1),'move-down','下移条件'),
        button('复制',()=>{const copy=insert(values(row),row);changed();copy.scrollIntoView({block:'nearest'});},'copy-check','复制条件'));
      extra.append(scope,layer,actions);row.append(line,summary,extra);
      if(after)after.after(row);else root.append(row);
      return row;
    }
    addButton.onclick=()=>pick(metric=>{
      const around=$('scanAround').value;
      const center=!reverse && local(around)?around:opening()?'start':wonder()?'wonder':'world';
      const row=insert({center,from:1,to:3,metric,op:'ge',value:1,
        surface:sea(metric)?'water':'land',source:'final',auto:sea(metric)});
      changed();row.scrollIntoView({block:'nearest'});get(row,'value').select();
    });
    function load(params={},inherited=false) {
      root.replaceChildren();previous=undefined;
      if(!params.checks)return;
      for(const line of params.checks.split(';')) {
        const [key,a,b,metric,op,value,surface,source]=line.split(':');
        const row=insert({center:key==='window'?params.around:key,from:key==='world'?1:a,to:key==='world'?3:b,metric,op,value,surface,source});
        if(inherited)row.dataset.inherited='1';
      }
    }
    function includeInherited(include) {
      const inherited=root.querySelectorAll('[data-inherited]');
      for(const row of inherited)row.hidden=row.disabled=!include;
      return inherited.length;
    }
    function append(body) {
      const lines=rows().map(row=>{
        const {center,from,to,metric,op,value,surface,source}=values(row);
        return [local(center)?'window':center,center==='world'?0:from,center==='world'?0:to,metric,op,value,surface,source].join(':');
      });
      if(lines.length)body.set('checks',lines.join(';'));
    }
    // 逐格筛选的所有条件必须绑定同一格。最后一条移除时解除联动，不从首行推导明细。
    let previous;
    function syncCenter() {
      const around=$('scanAround'),modes=new Set(rows().map(row=>get(row,'center').value).filter(local));
      if(modes.size) {
        if(previous===undefined)previous=local(around.value)?(opening()?'start':''):around.value;
        around.value=modes.has('settle')?'settle':'plot';
      } else if(previous!==undefined) {around.value=previous;previous=undefined;}
      return modes.size>0;
    }
    function warning() {
      const active=rows(),enabled={start:opening(),wonder:!!wonder(),second:!!second(),plot:!reverse,settle:!reverse,world:true};
      root.classList.toggle('has-checks',!!active.length);addButton.disabled=root.childElementCount>=32;
      const windows=new Set();let issue='';
      for(const [i,row] of active.entries()) {
        row.setAttribute('aria-label',`资源条件 ${i+1}`);
        const c=values(row),limit=local(c.center)?4:128,world=c.center==='world';
        if(local(c.center))windows.add(c.center);
        const select=get(row,'center');
        for(const option of select.options) {
          const key=option.value;option.disabled=!enabled[key];
          const id=key==='wonder'?wonder():key==='second'?second():'';
          const label=id?names.get(id):centers[key]+(enabled[key]?'':'（未启用）');
          if(option.text!==label)option.text=label;
        }
        for(const key of ['from','to']) {const f=get(row,key);f.disabled=world;f.max=limit;}
        row.querySelector('.check-range').hidden=world;
        get(row,'source').parentElement.hidden=!opening();
        const badge=row.querySelector('.check-summary');
        badge.textContent=[c.surface!=='land' && surfaces[c.surface],opening() && c.source==='natural' && '仅天然'].filter(Boolean).join(' · ');
        badge.hidden=!badge.textContent;
        row.querySelector('.move-up').disabled=!i;row.querySelector('.move-down').disabled=i===active.length-1;
        row.querySelector('.copy-check').disabled=addButton.disabled;
        const max=3*(+c.to*(+c.to+1)-c.from*(c.from-1));
        let error='';
        if(!enabled[c.center])error='请启用对应的出生点或奇观，或更换统计中心。';
        else if(!world && (+c.from>+c.to || +c.to>limit || +c.from<1))error=`请检查起止环数，最多 ${limit} 环。`;
        else if(c.op!=='le' && +c.value>0) {
          if(sea(c.metric) && c.surface==='land')error='此资源只出现在水域，请在「···」中调整地块范围。';
          else if((local(c.center)||c.center==='start') && +c.value>max)error=`此范围最多 ${max} 格，请扩大环数或降低数量。`;
        }
        if(!issue && error)issue=`资源条件 ${i+1}：${error}`;
        row.classList.toggle('has-error',!!error);
      }
      return issue || (windows.size>1?'所有逐格条件需要同一个中心，请统一选择任意地块或任意可坐城格。':'');
    }
    return {load,append,warning,includeInherited,syncCenter,hasChecks:()=>!!rows().length};
  }
  return {setup,normalize,editor,describe,showValues,flag};
})();
