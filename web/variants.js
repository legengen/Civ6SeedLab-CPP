'use strict';
// 只读结果快照。对照不使用正在编辑的表单，也不往原任务追加未经筛选的方案。
(()=>{
  const modal=$('cityDialog'), focus=$('cityFocus'), list=$('cityRows'), summary=$('citySummary');
  let pending;
  $('closeCities').onclick=()=>modal.close();
  modal.onclose=()=>{
    if (modal.open) return;
    pending?.abort();focus.onchange=null;list.replaceChildren();
    for (const b of $('variantMode').children) b.onclick=null;
  };
  function card(item,title,detail,recommended=false) {
    const box=element('div',null,'city-variant'+(recommended?' recommended':''));
    const body=element('div');body.append(element('strong',title),element('small',detail));box.append(body);
    const view=element('button','查看地图','btn');
    view.onclick=()=>{modal.close();openPreview(item);};
    box.append(view);
    if (item.领袖键) {
      const copy=element('button','复制设置','btn');
      copy.onclick=async()=>{await copyText(startPanel.settings(item,false),'对照设置');copy.textContent='已复制';};
      box.append(copy);
    }
    return box;
  }
  // 旧命中地块、聚类中心和资源明细只属于原图。新预览根据实际生成的奇观重新确定目标。
  function variant(item,data,minors,player) {
    const result={...item,fixed:false,命中地块:'',扩张中心:'',垄断明细:'',仅天然:'0'};
    if (item.领袖键) {
      result.城邦数=String(minors);
      result.出生X=String(player%data.width);result.出生Y=String(Math.floor(player/data.width));
    }
    if (item.主奇观编号 && !data.tiles.some(t=>t[5]===+item.主奇观编号)) {
      result.主奇观=result.主奇观编号=result.第二奇观编号=result.资源中心='';
      if(!item.领袖键) result.起始环=result.结束环='';
    } else if (item.第二奇观编号 && !data.tiles.some(t=>t[5]===+item.第二奇观编号)) result.第二奇观编号='';
    return result;
  }
  function references(item,data,xy) {
    const choices=[];
    function add(label,plots) {
      focus.add(new Option(label,choices.length));choices.push(plots);
    }
    if (item.目标坐标) add(`主目标 · ${item.目标坐标}`,[...data.marked].slice(0,1));
    if (data.footprints.has(+item.主奇观编号)) add(item.主奇观,data.footprints.get(+item.主奇观编号));
    add('各方案的玩家出生点',null);
    if (selected>=0) add(`当前选中格 · ${xy(selected)}`,[selected]);
    for (const [id,plots] of data.footprints) if (+item.主奇观编号!==id) add(names.get(String(id)),plots);
    for (const t of data.atlas.types) if (t.world===1 && t.plots.length) add(`孤品 · ${resourceNames.get(t.id)} ${xy(t.plots[0])}`,t.plots);
    return choices;
  }
  async function counts(item,data,xy,signal) {
    $('focusLabel').textContent='距离参照';
    $('variantHint').textContent='只调整城邦数量，比较全图开局资源。优先推荐玩家不移位、城邦更远的方案，平局少改数量。未重新检查筛选条件。';
    const choices=references(item,data,xy);
    focus.disabled=true;
    const rows=await request('/api/city-variants',{method:'POST',body:previewBody(item),signal});
    if (signal.aborted) return;
    focus.disabled=false;
    function render() {
      const results=rows.map(r=>r.player<0?r:{...r,...nearestCity(data,choices[+focus.value]||[r.player],r.cityStates)});
      const best=results.filter(r=>r.player===data.player).sort((a,b)=>b.gap-a.gap)[0];
      summary.textContent=`地图 ${item.地图种子} · 游戏 ${item.游戏种子} · 基准 ${item.城邦数} 城邦`+
        (item.排除城邦?' · 自选名单预测，待实机复核':' · 离线预测');
      list.replaceChildren(...results.map(r=>{
        if (r.player<0) return element('div',`${r.minors} 城邦 · 无法完整分配`,'city-variant');
        const label=r.city?`${r.city.name}（${r.city.category}）${r.gap} 格`:'无城邦';
        return card(variant(item,data,r.minors,r.player),`${r===best?'推荐 · ':''}${r.minors} 城邦　${label}`,
          `玩家 ${xy(r.player)}${r.player===data.player?'':' · 已移位'}　AI 移位 ${r.movedAI}　资源变化 ${r.resourceChanges} 格`,r===best);
      }));
    }
    focus.onchange=render;render();
  }
  function toggleList(item,data,city) {
    const field=city?'排除城邦':'排除奇观';
    const excluded=new Set((item[field]||'').split('|').filter(Boolean));
    const entries=pools.entries(city);
    const active=new Set(city?data.cityStates.map(c=>c.name):[...data.footprints.keys()].map(id=>names.get(String(id))));
    const choices=new Map();
    for (const {name} of [...entries].sort((a,b)=>Number(active.has(b.name))-Number(active.has(a.name)))) {
      const change=new Set(excluded), enable=change.delete(name);
      if (!enable) change.add(name);
      const label=`${enable?'恢复':'排除'}${name}`;
      const op=new Option(label+(active.has(name)?' · 本局已出现':''),name);
      op.disabled=entries.length-change.size<(city?+item.城邦数:1);
      focus.add(op);choices.set(name,{field,label,off:[...change].join('|')});
    }
    const first=[...focus.options].find(op=>!op.disabled);
    if (first) focus.value=first.value;
    return choices;
  }
  // 天然层与开局层分开对照。「仅天然」隐藏了补放，不能拿它当作生成出生点前的原图。
  async function impact(item,data,xy,change,signal) {
    const opening=!!item.领袖键, city=change.field==='排除城邦';
    const next={...item,[change.field]:change.off};
    function read(source,natural) {
      const body=previewBody(source);
      for (const k of ['wonder','around','from','radius','natural','monopoly-resource','max-improvements','cluster-radius']) body.delete(k);
      if (natural) for (const k of ['leader','game','ai','minors','exclude-city-states']) body.delete(k);
      return request('/api/preview',{method:'POST',body,signal});
    }
    const after=await read(next,false);
    if(opening && after.cityStates.length!==+item.城邦数) throw Error('该方案未能完整分配城邦。');
    const diff=(a,b,k)=>a.tiles.reduce((sum,t,i)=>sum+Number(t[k]!==b.tiles[i][k]),0);
    const natural=!opening?diff(data,after,6):city?0:diff(await read(item,true),await read(next,true),6);
    const lines=[`奇观占格变化 ${diff(data,after,5)} 格`,`天然资源变化 ${natural} 格`];
    if (opening) {
      const before=item.仅天然==='1'?await read(item,false):data;
      const moved=after.opponents.filter((o,i)=>o.tile!==data.opponents[i].tile).length;
      const same=after.cityStates.filter(c=>data.cities.has(c.tile));
      const renamed=same.filter(c=>data.byCity.get(c.tile)?.key!==c.key);
      lines.push(`开局资源变化 ${diff(before,after,6)} 格`,`AI 移位 ${moved}`,`城邦原位保留 ${same.length}/${item.城邦数}，其中换名 ${renamed.length}`);
      const original=data.cityStates.find(c=>c.name===focus.value);
      if(city && original) {
        const replacement=after.cityStates.find(c=>c.tile===original.tile);
        lines.push(`${xy(original.tile)} ${original.name} → ${replacement?.name||'空出'}`);
      }
    }
    if (!city) {
      const old=new Set(data.footprints.keys()), now=new Set(after.tiles.map(t=>t[5]).filter(Boolean));
      const delta=(a,b)=>[...a].filter(id=>!b.has(id)).map(id=>names.get(String(id))).join('、')||'无';
      lines.push('消失：'+delta(old,now),'新增：'+delta(now,old));
    }
    if (signal.aborted) return;
    summary.textContent=`地图 ${item.地图种子} · ${opening?'游戏 '+item.游戏种子+' · ':''}相对当前预览`;
    const title=change.label+(opening?`　玩家 ${xy(data.player)} → ${xy(after.player)}`:'');
    list.replaceChildren(card(variant(next,after,item.城邦数,after.player),title,lines.join(' · ')));
  }
  $('compareCities').onclick=()=>{
    if (!world) return;
    const item=previewItem, data=world, opening=!!item.领袖键;
    const xy=i=>`(${i%data.width}, ${Math.floor(i/data.width)})`;
    const modes=$('variantMode');modes.hidden=!opening;
    $('cityTitle').textContent=opening?'城邦与奇观对照':'自然奇观池对照';
    function run(work) {
      pending?.abort();pending=new AbortController();
      const {signal}=pending;
      list.replaceChildren();summary.textContent='正在核对地图…';
      work(signal).catch(err=>{if(!signal.aborted) summary.textContent='无法对照：'+err.message;});
    }
    function select(mode) {
      for (const b of modes.children) b.setAttribute('aria-pressed',String(b.dataset.mode===mode));
      focus.replaceChildren();focus.onchange=null;focus.disabled=false;
      if (mode==='count') return run(signal=>counts(item,data,xy,signal));
      const city=mode==='city';
      $('focusLabel').textContent=city?'在当前城邦池内改动一项':'在当前奇观池内改动一项';
      $('variantHint').textContent=city?'城邦数不变，只更换名单。自选名单为预测，仍待实机核对。':'每次从当前预览独立重算，恢复候选不保证出现。查看新图不会改写原结果。';
      const choices=toggleList(item,data,city);
      focus.onchange=()=>run(signal=>impact(item,data,xy,choices.get(focus.value),signal));focus.onchange();
    }
    for (const b of modes.children) b.onclick=()=>select(b.dataset.mode);
    select(opening?'count':'wonder');modal.showModal();
  };
})();
