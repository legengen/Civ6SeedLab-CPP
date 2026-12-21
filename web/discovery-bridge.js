// 只在统一入口中按需加载。独立看板不需要主程序，也不会向不相关的父页面发送数据。
export function connect(config) {
  const picked=new Map();
  const send=message=>window.parent.postMessage(message,config.uiOrigin);
  // 不刷新 iframe，保留当前榜单、地图和勾选状态。
  window.addEventListener('message',e=>{
    if (e.origin!==config.uiOrigin || e.source!==window.parent || e.data?.type!=='seedlab:theme') return;
    if (['light','dark'].includes(e.data.theme)) document.documentElement.dataset.theme=e.data.theme;
  });
  send({type:'seedlab:theme-ready'});
  const action=(text,click)=>{
    const button=document.createElement('button');
    button.type='button';button.className='transfer';button.textContent=text;button.onclick=click;
    return button;
  };
  document.body.classList.add('integrated');
  const tools=document.querySelector('header .brand');
  const batch=action('批量查出生点',()=>deliver([...picked.values()]));
  const clear=action('清空',()=>{picked.clear();sync();});
  const hint=document.createElement('small');
  hint.textContent='点坐标预览，或勾选多张地图';
  tools.replaceChildren(batch,clear,hint);
  let task='', map;
  function update(state) {
    if (state.id!==task) picked.clear();
    task=state.id;
    // 必须取已入库记录的设置，绝不能从左栏正在编辑的下一批草稿推断。
    const {script,size,temperature,world_age:age,rainfall,sea,resources,start,ley}=state.spec;
    map={script:config.scriptKeys[script],size,temperature,age,rainfall,sea,resources,start,ley};
    sync();
    send({type:'seedlab:progress',running:!!state.active});
  }
  function sync() {
    batch.disabled=!picked.size;clear.hidden=!picked.size;hint.hidden=!!picked.size;
    batch.textContent=`批量查出生点${picked.size?' · '+picked.size+' 张 →':''}`;
    for(const box of document.querySelectorAll('input[data-pick]')) box.checked=picked.has(box.dataset.pick);
  }
  async function deliver(items,replay=false) {
    try {
      // 稀有度旧样本只保存了两座奇观的最近占格，按原记录重建一次，不把占格当作编号。
      const candidates=[];
      for (const c of items) {
        if(!c.pair) {candidates.push(c);continue;}
        const data=await api('minimap?'+new URLSearchParams({id:c.task,seq:c.seq}));
        const ids=c.pair.map(i=>data.tiles[i]?.[5]);
        if(data.seed!==c.seed || ids.length!==2 || !ids.every(Boolean)) throw Error('双奇观位置与记录不符，请核对地图。');
        candidates.push({...c,wonders:ids});
      }
      if(candidates.some(c=>c.wonders.join()!==candidates[0].wonders.join()||c.plots.length!==candidates[0].plots.length))
        throw Error('不同奇观、不同目标类型请分批查询。');
      if(new Set(candidates.map(c=>c.seed)).size!==items.length) throw Error('同图多个目标请分别查询。');
      send({type:'seedlab:candidates',items:candidates,replay});
    } catch(err) {toast(err.message);}
  }
  function candidate(id,item,board) {
    if(id!==task) return;
    const wonder=item.detail?.wonder||item.wonder;
    const label=(typeof item.board==='string'?'陆地孤品 · ':'')+(item.caption||`${wonder?config.wonders[wonder]+' · ':''}${config.boards[board]} ${item.value}`);
    const c={map,seed:item.seed,task:id,seq:item.seq,source:'stats',label:'统计 · '+label,plots:[],wonders:[]};
    if (item.opening) c.opening=item.opening;
    if(board===1) {
      if(Array.isArray(item.detail)) c.wonders=item.detail.slice(0,2);
      else c.pair=item.position.slice(0,2);
    } else if(wonder) c.wonders=[wonder];
    else if(item.board!=='world' && !item.whole) c.plots=[item.xy]; // 全图孤品的代表产地并不等于最佳城址。
    return c;
  }
  function attach(cell,id,item,board) {
    const c=candidate(id,item,board);
    if(!c) return;
    const key=JSON.stringify([c.seed,c.wonders,c.plots,c.pair]);
    const box=document.createElement('input');
    box.type='checkbox';box.dataset.pick=key;box.checked=picked.has(key);
    box.setAttribute('aria-label','选择地图 '+c.seed);
    box.onchange=()=>{if(box.checked) picked.set(key,c);else picked.delete(key);sync();};
    const row=document.createElement('div');row.className='transferRow';
    const query=action(c.opening?'复现开局':'查出生点',()=>deliver([c],!!c.opening));
    query.title=c.opening?'按统计时的领袖、种子和人数直接查看出生方案':c.plots.length?`查找 (${item.xy.join(', ')}) 附近的出生点`:c.wonders.length||c.pair?'按目标奇观反查':'只带入地图，不限制位置';
    row.append(box,query);
    const atlas=action('大陆分析',()=>send({type:'seedlab:atlas',item:{...c,wonders:[],plots:[]}}));
    if (config.atlasUI) row.append(atlas);
    cell.append(row);
    return c;
  }
  const near=action('查此格附近的出生点 →',()=>{});
  document.querySelector('.mini-inspect').append(near);
  function preview(candidate,readPoint) {
    near.hidden=!candidate;
    near.textContent=candidate?.opening?'反查并复现开局 →':'查此格附近的出生点 →';
    near.title=candidate?.opening?'核对统计的出生点，另将当前选格作为距离目标':'';
    near.onclick=()=>{
      const point=readPoint();
      deliver([{...candidate,plots:[point],wonders:[],pair:null,label:'统计 · 地图选点'}],!!candidate.opening);
      document.getElementById('mini').close();
    };
  }
  return {attach,update,preview,candidate};
}
