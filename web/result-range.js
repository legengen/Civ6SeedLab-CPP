'use strict';
// 明细是结果视图，不属于条件组。原任务、反查参数和 CSV 都不使用这里的临时口径。
function resultRange(id,repaint) {
  const box=$(id),toggle=$(id+'Toggle');
  if(id==='startView')for(const el of $('scanView').children) {
    if(!el.querySelector('#scanReport'))box.append(el.cloneNode(true));
  }
  const field=k=>box.querySelector(`[data-scope="${k}"]`);
  const center=field('center'),from=field('from'),radius=field('radius');
  const choices={start:'玩家出生点',wonder:'主奇观',second:'第二奇观',window:'命中格',world:'全图'};
  const supports=(item,key)=>({start:item.领袖键,wonder:item.主奇观编号,second:item.第二奇观编号,
    window:item.资源中心坐标,world:!item.领袖键})[key];
  let applied=null,loading=false;
  const cache=new Map(),pending=new Map(),cells=new WeakMap();
  function update() {
    const local=center.value && center.value!=='world';
    from.parentElement.hidden=radius.parentElement.hidden=!local;
    field('water').parentElement.hidden=!center.value;
    field('natural').parentElement.hidden=!local||!hasStarts;
  }
  let hasStarts=false;
  toggle.onclick=()=>{box.hidden=!box.hidden;toggle.setAttribute('aria-expanded',String(!box.hidden));};
  center.onchange=update;
  field('apply').onclick=()=>{
    const key=center.value;
    if(key && key!=='world') {
      radius.setCustomValidity(+radius.value<+from.value?'结束环不能小于起始环。':'');
      if(!from.reportValidity() || !radius.reportValidity())return;
    }
    applied=key?{key,from:key==='world'?'0':from.value,to:key==='world'?'0':radius.value,
      water:field('water').checked,natural:field('natural').checked}:null;
    toggle.textContent=applied?`明细 · ${choices[key]}`:'明细范围';
    const current=dialog.open && $(id==='scanView'?'tbody':'openingRows').querySelector('tr.previewing');
    repaint();
    if(current)$(id==='scanView'?'tbody':'openingRows').querySelector('tr.previewing .preview')?.click();
  };
  // 只回放可见行，一次一张。翻页、滚动和实时刷榜后丢弃已离屏的请求。
  const observer=new IntersectionObserver(entries=>{
    for(const {target,isIntersecting} of entries) {
      if(isIntersecting && target.isConnected)pending.set(target,cells.get(target));
      else pending.delete(target);
    }
    drain();
  });
  async function drain() {
    if(loading)return;
    loading=true;
    try {
      for(const [cell,view] of pending) {
        pending.delete(cell);observer.unobserve(cell);
        if(!cell.isConnected)continue;
        try {
          const body=previewBody(view),key=body.toString();
          if(!cache.has(key)) {
            const data=await request('/api/result-detail',{method:'POST',body});
            if(cache.size>=256)cache.delete(cache.keys().next().value);
            cache.set(key,data);
          }
          const data=cache.get(key);
          const range=!+view.起始环?'':view.起始环===view.结束环?` 第 ${view.起始环} 环`:` ${view.起始环}–${view.结束环} 环`;
          const label=view.displayScope==='wonder'?view.主奇观:view.displayScope==='second'?names.get(view.第二奇观编号):choices[view.displayScope];
          cell.replaceChildren(`${label}${range} · ${data.total} 份 · 奢侈 ${data.lux}`,element('small',data.text||'无资源'));
        } catch(e) {cell.textContent='明细读取失败：'+e.message;}
      }
    } finally {loading=false;}
  }
  function begin(items) {
    observer.disconnect();pending.clear();
    if(!items.length) {
      applied=null;center.value='';toggle.textContent='明细范围';
    }
    const old=center.value;
    hasStarts=items.some(item=>item.领袖键);
    center.replaceChildren(new Option('按任务记录',''));
    for(const [key,label] of Object.entries(choices))if(items.some(item=>supports(item,key))) {
      const ids=new Set(items.map(item=>key==='wonder'?item.主奇观编号:key==='second'?item.第二奇观编号:''));
      center.add(new Option(ids.size===1 && names.get([...ids][0])||label,key));
    }
    const available=key=>[...center.options].some(o=>o.value===key);
    if(available(old))center.value=old;
    if(applied && !available(applied.key)){applied=null;toggle.textContent='明细范围';}
    update();
  }
  function view(item) {
    if(!applied || !supports(item,applied.key))return item;
    return {...item,displayScope:applied.key,起始环:applied.from,结束环:applied.to,
      计水上:applied.water?'1':'0',仅天然:applied.natural && item.领袖键?'1':'0'};
  }
  function show(cell,item) {
    if(!item.displayScope){cell.textContent='此行无该中心';return;}
    cell.textContent='读取明细…';cells.set(cell,item);observer.observe(cell);
  }
  return {begin,view,show,active:()=>!!applied};
}
const scanRange=resultRange('scanView',renderRows);
const startRange=resultRange('startView',()=>startPanel.render());
