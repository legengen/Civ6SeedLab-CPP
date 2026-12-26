'use strict';
// 找图和反查共用同一组平级条件。输入框只接受目录中的正式名称，协议仍使用稳定的键。
const requirements=(()=>{
  const metrics={total:'资源总数',lux:'奢侈资源',strategic:'战略资源',bonus:'加成资源',same:'同种资源最多'};
  const scarcity={singletons:'孤品种数',monopolies:'可垄断种数'};
  const regions={cluster:'孤品集中区',continents:'每洲孤品种数'};
  const rare=key=>Object.hasOwn(scarcity,key),regional=key=>Object.hasOwn(regions,key);
  const improvementText=n=>n===''||n==='any'?'不限改良':+n===0?'仅坐城':`每种改良 ≤ ${n} 处`;
  const terrain={'wood-hills':'林丘',hills:'丘陵',trees:'森林或雨林',woods:'森林',rainforest:'雨林',
    'woods-hills':'森林丘陵','rain-hills':'雨林丘陵','grass-woods-hills':'草原森林丘陵',
    land:'陆地',grass:'草原',plains:'平原',desert:'沙漠',tundra:'冻土',snow:'雪地'};
  const targets={exists:'存在该奇观',distance:'距玩家出生点',city:'距最近城邦',gap:'距另一座奇观'};
  const centers={start:'玩家出生点',wonder:'自然奇观',settle:'任意可坐城格',plot:'任意地块',world:'全图'};
  const comparisons={ge:'≥',le:'≤',eq:'='};
  const surfaces={land:'仅陆地',water:'仅水域',all:'陆地和水域'};
  const sources={final:'含开局补放',natural:'仅保留的天然资源'};
  const local=center=>center==='plot'||center==='settle';
  const flag=v=>['on','1','true'].includes(String(v));
  const sea=id=>['3','5','23','32','51'].includes(id);
  const metricName=key=>metrics[key]||scarcity[key]||regions[key]||terrain[key]||targets[key]||resourceNames.get(+key);
  const isTerrain=key=>Object.hasOwn(terrain,key),isTarget=key=>Object.hasOwn(targets,key);
  // 旧表单的固定下限只展开一次。续跑不改写 SQLite 保存的原始参数。
  function normalize(params,reverse=false) {
    const p={...params},lines=[];
    const center=local(p.around)?'window':p.around||((reverse||p.leader)?'start':p.wonder?'wonder':'world');
    const defaults=[flag(p.water)?'all':'land',flag(p.natural)?'natural':'final'];
    const add=(metric,n,...limits)=>lines.push([center,center==='world'?0:p.from||1,center==='world'?0:p.radius||3,metric,'ge',n,...defaults,...limits].join(':'));
    for(const [key,metric] of [['hills','hills'],['forest','trees'],['both','wood-hills']]) {
      if(+p[key]>0)lines.push(`wonder:1:1:${metric}:ge:${p[key]}:land:final`);
      delete p[key];
    }
    for(const [key,metric] of [['min-res','total'],['lux','lux'],['horses','42'],['same-resource','same']]) {
      if(+p[key]>0)add(metric,p[key]);
      delete p[key];
    }
    if(p.resource!=null && p.resource!=='')add(p.resource,p.min||1);
    delete p.resource;delete p.min;
    // 旧的限定品种单独使用时，命令行隐含“可垄断 ≥ 1”。反查的 report-luxury 只影响排序与预筛。
    const luxury=String(p['monopoly-resource']??'')||'any';
    if(+p.singletons>0)add('singletons',p.singletons,luxury);
    if(+p.monopolies>0 || (luxury!=='any' && !+p.singletons))
      add('monopolies',+p.monopolies||1,luxury,p['max-improvements']??'2');
    delete p.singletons;delete p.monopolies;delete p['monopoly-resource'];
    if(p.checks)for(const line of p.checks.split(';'))lines.push(line.split(':').length===6?[line,...defaults].join(':'):line);
    // 旧版也允许只选逐格明细、不设置局部下限；用一条可删除的零门槛行保留该中心。
    if(!reverse && local(p.around) && !lines.some(l=>l.startsWith('window:')))add('total',0);
    if(lines.length)p.checks=lines.join(';');
    return p;
  }
  function describe(text,params) {
    return text.split(';').map(line=>{
      const [center,a,b,metric,op,n,surface,source,luxury='any',budget='2']=line.split(':');
      const range=center==='world'?'':a===b?` 第 ${a} 环`:` ${a}–${b} 环`;
      const title=['wonder','second'].includes(center)?names.get(String(params[center])):centers[center==='window'?params.around:center];
      const details=[surfaces[surface],params.leader && sources[source],luxury!=='any' && resourceNames.get(+luxury),
        metric==='monopolies' && improvementText(budget)].filter(Boolean);
      const scope=isTerrain(metric)?'格':`${rare(metric)?'种':''}（${details.join('，')}）`;
      return `${title}${range} · ${metricName(metric)} ${comparisons[op]} ${n}${scope}`;
    }).join('；');
  }
  function showValues(cell,item) {
    const text=item.条件实测 || item.附加资源实测;
    if(!text)return;
    for(const value of text.split(' · ')) {
      const title=value.replace(/ (\d+)–\1 环 /,' 第 $1 环 ').replace(/^主奇观/,item.主奇观||'主奇观').replace(/^第二奇观/,names.get(item.第二奇观编号)||'第二奇观');
      cell.append(element('small',title,'check-value'));
    }
  }
  function button(text,fn,cls='',title=text) {
    const el=element('button',text,cls);el.type='button';el.title=title;el.setAttribute('aria-label',title);el.onclick=fn;return el;
  }
  let catalog=[],worldCatalog=[],luxuries=[],serial=0;
  function setup(resources) {
    luxuries=resources.filter(r=>r.group==='L').map(r=>[String(r.id),r.name]);
    const base=[['汇总',Object.entries(metrics)],['奢侈品',Object.entries(scarcity)]],rest=[['地形',Object.entries(terrain)]];
    for(const [group,name] of [['S','战略资源'],['L','奢侈资源'],['B','加成资源']])
      rest.push([name,resources.filter(r=>r.group===group).map(r=>[String(r.id),r.name])]);
    catalog=[...base,...rest];worldCatalog=[...base,['大陆',Object.entries(regions)],...rest];
  }
  // 下拉列表仍在本行的 DOM 中，浮到顶层只为避免被可滚动的设置页裁剪。焦点始终留在输入框。
  function combo(key,placeholder,items,initial,commit) {
    const box=element('div',null,'check-combo '+key+'-combo'),input=element('input'),menu=element('div',null,'check-options');
    input.type='text';input.autocomplete='off';input.placeholder=placeholder;input.dataset.key=key;
    input.setAttribute('role','combobox');input.setAttribute('aria-label',placeholder);input.setAttribute('aria-autocomplete','list');
    menu.id='options-'+(++serial);menu.popover='manual';menu.setAttribute('role','listbox');menu.setAttribute('aria-label',placeholder);
    input.setAttribute('aria-controls',menu.id);input.setAttribute('aria-expanded','false');
    const open=()=>menu.matches(':popover-open');
    let selected=-1,previous='';
    function position() {
      const rect=box.getBoundingClientRect(),below=innerHeight-rect.bottom-12,above=rect.top-12;
      const up=below<230 && above>below, width=Math.min(innerWidth-24,Math.max(rect.width,228));
      Object.assign(menu.style,{width:width+'px',left:Math.min(innerWidth-width-12,Math.max(12,rect.left))+'px',
        maxHeight:Math.min(280,up?above:below)+'px',top:up?'auto':rect.bottom+5+'px',bottom:up?innerHeight-rect.top+5+'px':'auto'});
    }
    function close() {
      if(open())menu.hidePopover();
      input.setAttribute('aria-expanded','false');input.removeAttribute('aria-activedescendant');
      document.removeEventListener('scroll',move,true);window.removeEventListener('resize',position);
    }
    const move=e=>{if(e.target!==menu)position();};
    function mark(i) {
      if(selected>=0)menu.children[selected]?.setAttribute('aria-selected','false');
      selected=i;
      const option=menu.children[i];
      if(!option){input.removeAttribute('aria-activedescendant');return;}
      option.setAttribute('aria-selected','true');input.setAttribute('aria-activedescendant',option.id);
      if(option.offsetTop<menu.scrollTop)menu.scrollTop=option.offsetTop;
      if(option.offsetTop+option.offsetHeight>menu.scrollTop+menu.clientHeight)menu.scrollTop=option.offsetTop+option.offsetHeight-menu.clientHeight;
    }
    function set(value,name) {
      input.value=name||'';input.dataset.value=value||'';input.title=name||placeholder;
    }
    function choose(option) {
      if(!option?.dataset.value)return;
      set(option.dataset.value,option.dataset.name);previous=input.dataset.value;close();commit(previous);
    }
    function show(query='') {
      if(input.disabled || input.matches(':disabled'))return;
      const entries=items().flatMap(([category,list])=>list.map(([value,name])=>({value,name,category})));
      const q=query.trim().toLowerCase();
      const matches=entries.filter(e=>!q || (e.name+e.category+(e.value==='wood-hills'?'带树丘陵':'' )).toLowerCase().includes(q));
      if(q)matches.sort((a,b)=>Number(b.name===q)-Number(a.name===q));
      menu.replaceChildren();selected=-1;
      for(const {name,value,category} of matches) {
        const opt=element('div',name);opt.setAttribute('role','option');opt.id=menu.id+'-'+value;
        opt.dataset.value=value;opt.dataset.name=name;
        if(category)opt.append(element('small',value==='wood-hills'?'森林或雨林丘陵':category));
        opt.onclick=()=>choose(opt);menu.append(opt);
      }
      if(!matches.length)menu.append(element('small','没有匹配项','no-options'));
      position();
      if(!open()) {
        menu.showPopover();input.setAttribute('aria-expanded','true');
        document.addEventListener('scroll',move,true);window.addEventListener('resize',position);
      }
      menu.scrollTop=0;mark(q&&matches.length?0:matches.findIndex(e=>e.value===input.dataset.value));
    }
    input.onfocus=()=>{previous=input.dataset.value;input.select();show();};
    input.onclick=()=>{if(!open()){input.select();show();}};
    input.oninput=()=>{
      show(input.value);
      const exact=menu.firstElementChild?.dataset.name===input.value.trim()?menu.firstElementChild.dataset.value:'';
      input.dataset.value=exact;input.title=exact?input.value:placeholder;
      if(exact)commit(exact);
    };
    input.onblur=()=>{
      if(open() && !input.dataset.value && input.value.trim() && menu.childElementCount===1 && menu.firstElementChild.dataset.value)
        choose(menu.firstElementChild);
      close();
    };
    input.onkeydown=e=>{
      if(e.isComposing)return;
      if(e.key==='Enter') {e.preventDefault();if(open())choose(menu.children[selected]);}
      if(e.key==='Escape' && open()) {
        e.preventDefault();e.stopPropagation();close();
        const entry=items().flatMap(([,list])=>list).find(([value])=>value===previous);
        set(previous,entry?.[1]);commit(previous);
      }
      if(e.key==='ArrowDown'||e.key==='ArrowUp') {
        e.preventDefault();if(!open())show();
        const n=menu.childElementCount;if(!menu.firstElementChild?.dataset.value)return;
        mark(selected<0?(e.key==='ArrowDown'?0:n-1):(selected+(e.key==='ArrowDown'?1:-1)+n)%n);
      }
    };
    menu.onmousedown=e=>e.preventDefault();
    menu.ontoggle=()=>{if(!open())close();};
    const arrow=button('',()=>{if(open())close();else {input.focus();if(!open())show();}},'combo-arrow','展开'+placeholder);
    arrow.tabIndex=-1;arrow.onmousedown=e=>e.preventDefault();
    box.append(input,arrow,menu);
    set(initial,initial?items().flatMap(([,list])=>list).find(([v])=>v===initial)?.[1]||names.get(initial):'');
    return box;
  }
  function editor(reverse=false) {
    const root=$(reverse?'startCheckRows':'checkRows'),addButton=$(reverse?'addStartCheck':'addCheck');
    const opening=()=>reverse||$('scanWithStarts').checked;
    const rows=()=>[...root.children].filter(r=>!r.disabled);
    const get=(row,key)=>row.querySelector(`[data-key="${key}"]`);
    const values=row=>Object.fromEntries([...row.querySelectorAll('[data-key]')].map(f=>[f.dataset.key,f.dataset.value??f.value]));
    const changed=()=>root.dispatchEvent(new Event('change',{bubbles:true}));
    const blank=row=>!get(row,'center').value && !get(row,'metric').value && !get(row,'value').value;
    const active=()=>rows().filter(row=>!blank(row));
    const ids=()=>[$(reverse?'startWonder':'wonder').value,$(reverse?'startSecond':'second').value];
    let order=[],report={};
    function insert(data={},after) {
      data={center:'',from:'1',to:'1',metric:'',op:'ge',value:'',surface:'land',source:'final',luxury:'any',budget:'2',radius:'10',continents:'1',...data};
      const row=element('fieldset',null,'check-row'),line=element('div',null,'check-line');
      const extra=element('div',null,'check-extra'),summary=element('span',null,'check-summary');
      const range=element('div',null,'check-range'),quantity=element('div',null,'check-quantity');
      function control(key,label,items) {
        const el=element(items?'select':'input');el.dataset.key=key;el.setAttribute('aria-label',label);el.title=label;
        if(items) {
          for(const [value,title] of Object.entries(items))if(!reverse||!local(value))el.add(new Option(title,value));
        } else {
          el.type='number';el.inputMode='numeric';el.min=key==='value'?0:1;el.max=key==='value'?6996:128;
        }
        el.value=data[key];return el;
      }
      const center=control('center','统计中心',{'':'选择中心',...centers}),from=control('from','起始环'),to=control('to','结束环');
      const op=control('op','比较',comparisons),n=control('value','数量');n.placeholder='数量';
      const surface=control('surface','地块范围',surfaces),source=control('source','资源来源',sources);
      const budget=control('budget','每种改良上限（处）');budget.min=0;budget.max=6996;budget.placeholder='留空不限';
      budget.title='0 表示只靠坐城，留空不限制改良处数';
      const radius=control('radius','集中区半径'),continents=control('continents','达标大陆数');continents.max=6;
      const location=element('div',null,'check-center');
      function wonders() {
        const list=[...names];
        if(reverse) {
          const available=new Set([...$('startWonder').options].map(o=>o.value));
          return [['',list.filter(([id])=>available.has(id))]];
        }
        return [['',list.sort(([a],[b])=>Number(order.includes(b))-Number(order.includes(a)))]];
      }
      const wonder=combo('wonder','搜索奇观',wonders,data.wonder,id=>{
        // 反查另有坐标和排序目标，未占用的位置可由条件行直接补齐，不替换已有目标。
        if(reverse && id && !ids().includes(id)) {
          const field=!ids()[0]?$('startWonder'):!ids()[1]?$('startSecond'):null;
          if(field) {field.value=id;field.dispatchEvent(new Event('change',{bubbles:true}));}
        }
        changed();
      });
      const other=combo('other','另一座奇观',wonders,data.other,changed);
      location.append(center,wonder);
      const preset=element('select');preset.setAttribute('aria-label','统计范围');
      for(const [v,t] of [['1:1','一环'],['1:2','二环内'],['1:3','三环内'],['1:4','四环内'],['2:2','仅第二环'],['3:3','仅第三环'],['4:4','仅第四环'],['1:10','十环内'],['custom','自定义…']])
        preset.add(new Option(t,v));
      const bounds=element('div',null,'check-bounds');
      bounds.append(from,element('span','–'),to,element('span','环'));
      const initial=from.value+':'+to.value;
      preset.value=[...preset.options].some(o=>o.value===initial)?initial:'custom';
      preset.onchange=()=>{
        if(preset.value!=='custom')[from.value,to.value]=preset.value.split(':');
        else requestAnimationFrame(()=>from.select());
      };
      function regionField(title,input,unit) {
        const label=element('label',title,'check-region');label.append(input,element('span',unit));return label;
      }
      range.append(preset,bounds,regionField('半径',radius,'环'),regionField('至少',continents,'洲'));
      const catalogForRow=()=>{
        if(reverse)return catalog;
        if(center.value!=='wonder')return center.value==='world'?worldCatalog:catalog;
        const list=Object.entries(targets).filter(([key])=>opening() || !['city','distance'].includes(key));
        return [['奇观',list],...catalog];
      };
      function waterFor(id) {
        if(sea(id) && surface.value==='land'){surface.value='water';surface.dataset.auto='1';}
        else if(surface.dataset.auto && !sea(id))surface.value='land';
        if(!sea(id))delete surface.dataset.auto;
      }
      const luxury=combo('luxury','限定奢侈品',()=>[['',[['any','不限品种'],...luxuries]]],data.luxury,id=>{waterFor(id);changed();});
      const metric=combo('metric','资源、地形或指标',catalogForRow,data.metric,key=>{
        waterFor(rare(key)?get(row,'luxury').dataset.value:key);
        if(isTerrain(key)){surface.value='land';source.value='final';}
        if(regional(key))op.value='ge';
        if(key==='distance'||key==='gap')op.value='le';
        if(key==='city')op.value='ge';
        if(key==='exists')n.value='';
        changed();
      });
      surface.onchange=()=>delete surface.dataset.auto;
      if(sea(rare(data.metric)?data.luxury:data.metric)&&data.surface==='water')surface.dataset.auto='1';
      const unit=element('span','份');quantity.append(op,n,unit);
      const more=button('···',()=>{
        extra.hidden=!extra.hidden;more.setAttribute('aria-expanded',String(!extra.hidden));
        if(!extra.hidden)extra.scrollIntoView({block:'nearest'});
      },'check-more','本条设置与复制');
      more.setAttribute('aria-expanded','false');extra.hidden=true;
      const remove=button('×',()=>{row.remove();if(!rows().length)insert();changed();},'check-remove','删除条件');
      const actions=element('div',null,'check-actions');
      function move(step) {
        const current=rows(),target=current[current.indexOf(row)+step];
        if(step<0)target.before(row);else target.after(row);
        changed();row.scrollIntoView({block:'nearest'});
      }
      actions.append(button('↑',()=>move(-1),'move-up','上移条件'),button('↓',()=>move(1),'move-down','下移条件'),
        button('复制',()=>{const copy=insert(values(row),row);changed();copy.scrollIntoView({block:'nearest'});},'copy-check','复制条件'));
      const scope=element('label','地块范围'),layer=element('label','资源来源');scope.append(surface);layer.append(source);
      const kind=element('label','限定奢侈品'),limit=element('label','每种改良上限（处）');kind.append(luxury);limit.append(budget);
      extra.append(scope,layer,kind,limit,actions);line.append(location,range,metric,other,quantity,more,remove);row.append(line,summary,extra);
      if(after)after.after(row);else root.append(row);
      return row;
    }
    addButton.onclick=()=>{
      const row=insert();changed();row.scrollIntoView({block:'nearest'});get(row,'center').focus();
    };
    // 已经被某一行引用的奇观不再重复添加“存在”行，否则删除条件时就会留下隐含门槛。
    function load(params={},inherited=false) {
      root.replaceChildren();report=params;
      order=[params.wonder,params.second].filter(Boolean).map(String);
      const data=[];
      if(!reverse) {
        for(const [key,metric,index] of [['max-distance','distance',0],['second-distance','distance',1],['min-city-gap','city',0],['max-gap','gap',0]]) {
          if(params[key]!=null && params[key]!=='')data.push({center:'wonder',wonder:order[index],metric,
            other:metric==='gap'?order[1]:'',op:metric==='city'?'ge':'le',value:params[key]});
        }
      }
      for(const line of params.checks?.split(';')||[]) {
        const [key,a,b,metric,op,value,surface,source,luxury='any',budget='2']=line.split(':');
        const wonder=key==='wonder'?order[0]:key==='second'?order[1]:'';
        data.push({center:wonder?'wonder':key==='window'?params.around:key,wonder,from:key==='world'?1:a,to:key==='world'?1:b,metric,op,value,surface,source,
          luxury,budget:budget==='any'?'':budget});
      }
      if(!reverse && params['cluster-singletons'])data.push({center:'world',metric:'cluster',
        value:params['cluster-singletons'],radius:params['cluster-radius']||'10'});
      if(!reverse && params['continent-singletons'])data.push({center:'world',metric:'continents',
        value:params['continent-singletons'],continents:params['min-continents']||'1'});
      if(!reverse)for(const id of order)if(!data.some(d=>d.wonder===id||d.other===id))data.push({center:'wonder',wonder:id,metric:'exists'});
      for(const d of data) {
        const row=insert(d);
        if(inherited)row.dataset.inherited='1';
      }
      if(!data.length)insert();
    }
    function includeInherited(include) {
      const inherited=root.querySelectorAll('[data-inherited]');
      for(const row of inherited)row.hidden=row.disabled=!include;
      if(!rows().length)insert();
      return inherited.length;
    }
    // 奇观编号只在提交和旧任务恢复时使用。移动行不交换两个奇观的名称，删除最后一次引用才撤销目标。
    function syncTargets() {
      const checks=active().map(values).filter(c=>c.center==='wonder');
      const used=new Set(checks.flatMap(c=>[c.wonder,c.metric==='gap'?c.other:'']).filter(Boolean));
      const city=checks.find(c=>c.metric==='city')?.wonder;
      order=[...new Set([city,...order,...used])].filter(id=>used.has(id));
      $('wonder').value=order[0]||'';$('second').value=order[1]||'';
    }
    function clusterRadius() {
      const row=active().find(r=>get(r,'metric').dataset.value==='cluster');
      return row?get(row,'radius').value:null;
    }
    function append(body) {
      const lines=[],current=active().map(values);
      if(!reverse) {
        // 汇总只负责明细与逐格代表格的排序，每条门槛都显式携带自己的范围。
        const window=current.find(c=>local(c.center)),wonder=ids()[0];
        if(window)body.set('around',window.center);
        else if(opening())body.set('around',wonder && report.around==='wonder'?'wonder':'start');
        if(window || opening() || wonder) {
          const reset=window && +report.radius>4;
          body.set('from',reset?'1':report.from||'1');body.set('radius',reset?'3':report.radius||'3');
        }
        if(flag(report.water))body.set('water','on');
        if(opening() && flag(report.natural))body.set('natural','on');
        body.set('max-improvements',report['max-improvements']??'2');
      }
      for(const {center,wonder,from,to,metric,op,value,surface,source,luxury,budget,radius,continents} of current) {
        const key=local(center)?'window':center==='wonder'&&wonder===ids()[1]?'second':center;
        if(isTarget(metric)) {
          if(metric==='exists')continue;
          const field=metric==='gap'?'max-gap':metric==='city'?'min-city-gap':key==='second'?'second-distance':'max-distance';
          const combine=metric==='city'?Math.max:Math.min;
          body.set(field,body.has(field)?combine(+body.get(field),+value):value);
        } else if(metric==='cluster') {
          body.set('cluster-singletons',value);body.set('cluster-radius',radius);
        } else if(metric==='continents') {
          body.set('continent-singletons',value);body.set('min-continents',continents);
        } else {
          const fields=[key,center==='world'?0:from,center==='world'?0:to,metric,op,value,surface,source];
          if(rare(metric))fields.push(luxury);
          if(metric==='monopolies')fields.push(budget||'any');
          lines.push(fields.join(':'));
        }
      }
      if(lines.length)body.set('checks',lines.join(';'));
    }
    function warning() {
      const current=rows(),windows=new Set(),areas=new Set();let issue='';
      addButton.disabled=root.childElementCount>=32;
      for(const [i,row] of current.entries()) {
        row.setAttribute('aria-label',`筛选条件 ${i+1}`);
        const c=values(row),limit=local(c.center)?4:128,world=c.center==='world',empty=blank(row);
        const target=isTarget(c.metric),land=isTerrain(c.metric),area=regional(c.metric),noRange=world||target||area;
        const special=rare(c.metric),monopoly=c.metric==='monopolies',limited=special && c.luxury!=='any';
        if(local(c.center))windows.add(c.center);
        const select=get(row,'center');
        select.classList.toggle('unset',!c.center);
        for(const option of select.options)option.disabled=option.value==='start'&&!opening() || option.value==='wonder'&&reverse&&$('targetMode').value==='plot';
        row.querySelector('.wonder-combo').hidden=c.center!=='wonder';
        row.querySelector('.other-combo').hidden=c.metric!=='gap';
        row.querySelector('.check-range').hidden=noRange && !area;
        for(const [key,metric] of [['radius','cluster'],['continents','continents']]) {
          const field=get(row,key);field.parentElement.hidden=field.disabled=c.metric!==metric;field.required=!field.disabled;
        }
        const preset=row.querySelector('.check-range select');
        preset.disabled=noRange;preset.hidden=area;
        for(const option of preset.options)option.disabled=+option.value.split(':')[1]>limit;
        row.querySelector('.check-bounds').hidden=area || preset.value!=='custom';
        for(const key of ['from','to']) {const f=get(row,key);f.disabled=noRange;f.max=limit;f.required=!empty;}
        const quantity=row.querySelector('.check-quantity'),n=get(row,'value');
        quantity.hidden=n.disabled=c.metric==='exists';get(row,'op').disabled=target||area;
        n.required=!empty && !n.disabled;n.max=target?128:limited?1:special||area?28:6996;n.min=c.metric==='gap'||area?1:0;
        quantity.lastElementChild.textContent=!c.metric?'　':land||target?'格':special||area?'种':'份';
        get(row,'surface').parentElement.hidden=target||land||area;
        get(row,'source').parentElement.hidden=target||land||area||!opening();
        get(row,'luxury').closest('label').hidden=!special;
        const budget=get(row,'budget');budget.parentElement.hidden=budget.disabled=!monopoly;
        const badge=row.querySelector('.check-summary');
        badge.textContent=area?(c.metric==='cluster'?'同一陆块内的天然陆地孤品':'按大陆分别统计天然陆地孤品'):land||target?'':
          [limited && resourceNames.get(+c.luxury),monopoly && improvementText(c.budget),c.surface!=='land' && surfaces[c.surface],
           opening() && c.source==='natural' && '仅天然'].filter(Boolean).join(' · ');
        badge.hidden=!badge.textContent;
        row.querySelector('.move-up').disabled=!i;row.querySelector('.move-down').disabled=i===current.length-1;
        row.querySelector('.copy-check').disabled=addButton.disabled||empty;
        const max=3*(+c.to*(+c.to+1)-c.from*(c.from-1));
        let error='';
        if(empty){row.classList.remove('has-error');continue;}
        if(!c.center)error='请选择统计中心。';
        else if(c.center==='start'&&!opening())error='请启用出生点筛选，或更换统计中心。';
        else if(c.center==='wonder'&&!c.wonder)error='请选择自然奇观。';
        else if(c.center==='wonder'&&reverse&&($('targetMode').value==='plot'||!ids().includes(c.wonder)))error='请在查询目标中选择该奇观，或更换统计中心。';
        else if(!c.metric)error='请选择筛选指标。';
        else if(area && !world)error='大陆与集中区需要选择全图中心。';
        else if(area && opening())error='大陆与集中区需要在地图设置中选择「只筛地图」。';
        else if(area && areas.has(c.metric))error=`每组只可添加一条${regions[c.metric]}条件。`;
        else if(c.metric==='cluster' && !get(row,'radius').validity.valid)error='集中区半径请填 1 至 128 的整数。';
        else if(c.metric==='continents' && !get(row,'continents').validity.valid)error='达标大陆数请填 1 至 6 的整数。';
        else if(special && !c.luxury)error='请在「···」中选择奢侈品或不限品种。';
        else if(monopoly && !budget.validity.valid)error='改良上限请填 0 至 6996 的整数，留空不限。';
        else if(target && c.center!=='wonder')error='请改选自然奇观中心或更换指标。';
        else if((c.metric==='city'||c.metric==='distance')&&!opening())error='距离条件需要启用出生点筛选。';
        else if(c.metric==='city'&&$('scanMinors').value==='0')error='请在地图设置中启用城邦。';
        else if(c.metric==='gap'&&(!c.other||c.other===c.wonder))error='请再选择一座不同的奇观。';
        else if(!noRange && (+c.from>+c.to || +c.to>limit || +c.from<1))error=`请检查起止环数，最多 ${limit} 环。`;
        else if(c.metric!=='exists' && !n.validity.valid)error=`请填写${n.min} 至 ${n.max} 之间的整数。`;
        else if(c.op!=='le' && +c.value>0) {
          if(sea(special?c.luxury:c.metric) && c.surface==='land')error='此资源只出现在水域，请在「···」中调整地块范围。';
          else if(monopoly && c.budget==='0' && (c.surface==='water'||sea(c.luxury)))error='水上奢侈品不能靠坐城取得，请在「···」中放宽改良上限。';
          else if((local(c.center)||c.center==='start') && +c.value>max)error=`此范围最多 ${max} 格，请扩大环数或降低数量。`;
        }
        if(area)areas.add(c.metric);
        if(!issue && error)issue=`条件 ${i+1}：${error}`;
        row.classList.toggle('has-error',!!error && document.activeElement?.closest('.check-row')!==row);
      }
      if(!reverse && order.length>2)return '同一组最多选择两座不同的自然奇观。';
      if(!reverse && active().some(row=>values(row).metric==='city' && values(row).wonder!==order[0]))return '只能限制一座奇观与城邦的间距。';
      if(areas.size && windows.size)return '大陆与集中区不能和逐格条件混用，请分成两套筛选条件。';
      return issue || (windows.size>1?'所有逐格条件需要同一个中心，请统一选择任意地块或任意可坐城格。':'');
    }
    return {load,append,warning,includeInherited,syncTargets,clusterRadius,hasChecks:()=>!!active().length};
  }
  return {setup,normalize,editor,describe,showValues,flag,sea};
})();
