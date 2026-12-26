'use strict';
// 名单和人数在当前预览上叠加。原始结果只读，比较基准不随调整改变。
const previewTrials=(()=>{
  const modal=$('cityDialog'), focus=$('cityFocus'), list=$('cityRows'), summary=$('citySummary');
  const bar=$('previewTrials'), changes=$('trialChanges');
  let pending;
  $('closeCities').onclick=()=>modal.close();
  function cancelCounts() {
    pending?.abort();pending=null;
    focus.onchange=null;focus.replaceChildren();list.replaceChildren();
  }
  modal.onclose=()=>{if (!modal.open) cancelCounts();};
  function clear() {
    cancelCounts();modal.close();bar.hidden=true;
    for (const b of bar.querySelectorAll('button')) b.onclick=null;
    changes.replaceChildren();
  }
  const coords=(data,tile)=>`(${tile%data.width}, ${Math.floor(tile/data.width)})`;
  const wonderNames=data=>new Set([...data.footprints.keys()].map(id=>names.get(String(id))));
  function card(item,apply,title,detail,recommended) {
    const box=element('div',null,'city-variant'+(recommended?' recommended':''));
    const body=element('div');body.append(element('strong',title),element('small',detail));box.append(body);
    const view=element('button','查看地图','btn');
    view.onclick=()=>{modal.close();apply(item);};
    const copy=element('button','复制设置','btn');
    copy.onclick=()=>copyText(startPanel.settings(item,false),'开局设置');
    box.append(view,copy);
    return box;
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
  async function counts(item,data,signal,apply) {
    const xy=tile=>coords(data,tile);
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
        return card({...item,城邦数:String(r.minors)},apply,`${r===best?'推荐 · ':''}${r.minors} 城邦　${label}`,
          `玩家 ${xy(r.player)}${r.player===data.player?'':' · 已移位'}　AI 移位 ${r.movedAI}　资源变化 ${r.resourceChanges} 格`,r===best);
      }));
    }
    focus.onchange=render;render();
  }

  // tile[6] 是显示层，不能用它直接比较仅天然视图和最终开局。补放、替换和清格均需还原。
  function resources(data) {
    const natural=data.tiles.map(t=>t[6]), final=natural.slice();
    for (const [tile,before,after] of data.resourceEdits||[]) {
      natural[tile]=before;final[tile]=after;
    }
    return {natural,final};
  }
  function compare(before,after) {
    const left=resources(before),right=resources(after);
    const diff=(a,b)=>a.reduce((n,value,i)=>n+(value!==b[i]),0);
    const plots=after.tiles.reduce((n,t,i)=>n+(t[5]!==before.tiles[i][5]),0);
    const stats=[`奇观占格变化 ${plots} 格`,`天然资源变化 ${diff(left.natural,right.natural)} 格`];
    if (after.player>=0) {
      const moved=after.opponents.filter((o,i)=>o.tile!==before.opponents[i].tile).length;
      const kept=after.cityStates.filter(c=>before.byCity.has(c.tile));
      const renamed=kept.filter(c=>before.byCity.get(c.tile).key!==c.key);
      stats.push(`开局资源变化 ${diff(left.final,right.final)} 格`,before.player===after.player?'玩家未移位':
        `玩家 ${coords(before,before.player)} → ${coords(after,after.player)}`,`AI 移位 ${moved} 个`,
        `城邦原位保留 ${kept.length}/${before.cityStates.length}，其中换名 ${renamed.length} 个`);
      if (after.cityStates.length!==before.cityStates.length) stats.push(`当前 ${after.cityStates.length} 个城邦`);
    }
    changes.append(element('strong','相比原图　'),document.createTextNode(stats.join(' · ')));
    const old=wonderNames(before), now=wonderNames(after);
    const delta=(a,b)=>[...a].filter(id=>!b.has(id)).join('、');
    const added=delta(now,old), gone=delta(old,now);
    if (added || gone) changes.append(element('div',[added && '新增：'+added,gone && '消失：'+gone].filter(Boolean).join('；')));
    changes.scrollTop=0;
  }
  function samePool(a,b) {
    const left=new Set((a||'').split('|').filter(Boolean));
    const right=(b||'').split('|').filter(Boolean);
    return left.size===right.length && right.every(n=>left.has(n));
  }
  function sameSettings(a,b) {
    return a.城邦数===b.城邦数 && samePool(a.排除城邦,b.排除城邦) && samePool(a.排除奇观,b.排除奇观);
  }
  function setup(item,data,base) {
    const original=base || {item,data}, version=revision, opening=!!item.领袖键;
    function apply(next) {
      if (version!==revision || (data && sameSettings(next,item))) return;
      if (sameSettings(next,original.item)) return openPreview(original.item);
      // 不把旧图的命中条件作为新图的预览门槛，尤其是主奇观可能消失。
      const trial={...original.item,fixed:false,排除奇观:next.排除奇观,排除城邦:next.排除城邦,城邦数:next.城邦数,
        命中地块:'',扩张中心:'',垄断明细:'',资源中心坐标:'',资源总数:undefined,scanSnapshot:undefined};
      if (!samePool(next.排除奇观,original.item.排除奇观)) {
        Object.assign(trial,{主奇观:'',主奇观编号:'',第二奇观编号:'',资源中心:'',起始环:'',结束环:''});
      } else if (original.item.资源中心坐标) {
        Object.assign(trial,{资源中心:'',起始环:'',结束环:''});
      }
      return openPreview(trial,null,false,original);
    }
    function choose(city) {
      const present=!data?new Set():city?new Set(data.cityStates.map(c=>c.name)):wonderNames(data);
      const field=city?'排除城邦':'排除奇观';
      pools.tryPool(item,city,present,off=>apply({...item,[field]:off.join('|')}));
    }
    bar.hidden=false;
    $('tryWonders').onclick=()=>choose(false);
    $('tryCities').hidden=!opening;
    $('tryCities').onclick=()=>choose(true);
    $('cityCounts').hidden=!opening || !data;
    $('cityCounts').onclick=()=>{
      cancelCounts();pending=new AbortController();
      const {signal}=pending;
      summary.textContent='正在比较城邦数量…';modal.showModal();
      counts(item,data,signal,apply).catch(err=>{if(!signal.aborted) summary.textContent='无法比较：'+err.message;});
    };
    $('restoreWonders').hidden=!base;
    $('restoreWonders').onclick=()=>openPreview(original.item);
    $('copyTrial').hidden=!data;
    $('copyTrial').onclick=()=>copyText(startPanel.settings(item,false),opening?'开局设置':'地图设置');
    changes.hidden=!base;
    if (!data) changes.textContent='当前设置无法有效预览，请修改名单或返回原图。';
    else if (base) compare(base.data,data);
  }
  return {setup,clear};
})();
