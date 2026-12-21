'use strict';
// 独立于看板轮询。打开后即使榜单换位，仍查看同一条任务记录。
const minimap = (() => {
  const el = name => document.getElementById('mini' + name);
  const dialog = el(''), canvas = el('Canvas'), ctx = canvas.getContext('2d');
  const biomes = ['海洋','海岸','草原','平原','沙漠','冻土','雪地','湖泊'];
  const colors = ['#397ca3','#75bdcc','#b5d18a','#e6cc88','#f4d8a2','#bdcbbd','#edf4f5','#83ccdb'];
  const features = ['','火山','泛滥平原','冰','沼泽','雨林','森林','礁石','绿洲','地热裂缝'];
  const groups = {B:'加成资源', L:'奢侈品', S:'战略资源', Y:'地脉'};
  const metrics = [
    ['粮食','#40803e','M12 22V6m0 13Q4 19 4 12q7 0 8 7m0-7Q5 12 5 5q7 1 7 7m0 7q8 0 8-7-7 0-8 7m0-7q7 0 7-7-7 1-7 7M12 2v3'],
    ['生产力','#a36733','m3 21 9-12 3 3-9 10Zm5-14 5-5 9 8-4 5-6-6-2 1Z'],
    ['金币','#bb810c','M22 12a10 10 0 1 1-20 0 10 10 0 0 1 20 0ZM9 9h6v6H9Z'],
    ['科技','#297abc','M9 3h6m-5 0v7L4 20q-1 1 2 1h12q3 0 2-1L14 10V3M8 14h8'],
    ['文化','#8c51a3','M3 20h18M5 17h14M7 10v5m5-5v5m5-5v5M2 7l10-5 10 5Z'],
    ['信仰','#428891','m12 2 3 7 7 3-7 3-3 7-3-7-7-3 7-3Z']
  ];
  el('Yields').innerHTML = metrics.map(([name,color,path]) =>
    `<div><svg viewBox="0 0 24 24" style="color:${color}" aria-hidden="true"><path d="${path}"/></svg>${name}<strong></strong></div>`).join('');
  const outputs = el('Yields').querySelectorAll('strong');
  const dx = Math.sqrt(3), dy = 1.5;
  const hex = Array.from({length:6}, (_,k) => [Math.cos((k-.5)*Math.PI/3),Math.sin((k-.5)*Math.PI/3)]);
  const clamp = (v,min,max) => Math.max(min,Math.min(v,max));
  const sum = values => values.reduce((a,b) => a+b,0);
  let map, request, drag, frame, width, height, zoom, cx, cy, chosen, marked, home, bonus, singles;
  let locked = false, revealed = false, fit = false;
  const col = i => i % map.width, row = i => Math.floor(i/map.width);
  const worldX = i => dx*(col(i)+(row(i)&1)/2);
  const worldY = i => -dy*row(i);
  const index = (x,y,grid=map) => y*grid.width+(grid.wrapX===false ? clamp(x,0,grid.width-1) : ((x%grid.width)+grid.width)%grid.width);
  const visible = t => !revealed && t[11] ? t[11] : t[10];
  const resource = t => !revealed && t[11] ? null : map.resources[t[6]];

  // 路线来自同一 C++ 求解器。点击某格时同时列出我方和最近对手的距离，不估算回合。
  let seats = new Map(), candidates = new Set();
  const routeNames = [[0,'陆路'],[1,'陆海'],[4,'城邦闭境 · 陆路'],[5,'城邦闭境 · 陆海'],
                      [8,'首都闭境 · 陆路'],[9,'首都闭境 · 陆海'],[12,'联合闭境 · 陆路'],[13,'联合闭境 · 陆海']];
  function routes(mode) {
    if (!map.opening) return null;
    const key = mode.startsWith('route:') ? Number(mode.slice(6)) : 1;
    const layers = map.opening.routes;
    return [layers[key & 7],layers[key | 2]];
  }
  const distance = n => n < 0 ? '—' : n;
  function inspect(i) {
    chosen = i;
    const t = map.tiles[i], [b,e,f,l,,w,,,flags,adj] = t, res = resource(t);
    const terrain = [biomes[l ? 7 : b], ['', '丘陵','山脉'][e],features[f]].filter(Boolean).join(' · ');
    el('Coord').textContent = `(${col(i)}, ${row(i)})${marked.has(i) ? ' · 榜单' : ''}`;
    el('Name').textContent = map.wonders[w] || res?.[0] || terrain;
    const info = [];
    if (seats.has(i)) info.push(seats.get(i).name);
    else if (candidates.has(i)) info.push('备选分城');
    if (t[7]) info.push('开局新增资源');
    if (w || res) info.push(terrain);
    if (res) info.push(groups[res[1]]);
    if (singles.has(i)) info.push('孤品 · 全球唯一产地');
    if (flags & 1) info.push('淡水');
    if (flags & 2) info.push('沿河');
    if (flags & 4) info.push('沿海');
    if (flags & 8) info.push('临湖');
    info.push(flags & 16 ? '可坐城' : '不可坐城');
    el('Terrain').textContent = info.join(' · ');
    const values = visible(t);
    outputs.forEach((node,k) => {
      node.textContent = values[k];
      node.parentNode.classList.toggle('zero', !values[k]);
    });
    el('Sum').textContent = sum(values);
    const extra = [];
    if (map.opening) {
      const overlay = el('Overlay'), [ours,theirs] = routes(overlay.value);
      const name = overlay.value.startsWith('route:') ? overlay.selectedOptions[0].text : '陆海';
      extra.push(`${name}步数：我方 ${distance(ours[i])} / 最近对手 ${distance(theirs[i])}`);
    }
    if (adj && !w) extra.push(`邻接 ${adj} 格奇观`);
    const gain = bonus.get(i);
    if (gain) extra.push('其中奇观 ' + gain.map((v,k) => v ? `${metrics[k][0]} +${v}` : '').filter(Boolean).join('、'));
    if (t[11]) extra.push(revealed ? '包含战略资源收益' : '战略资源未揭示');
    el('Bonus').textContent = extra.join(' · ');
    el('Pin').textContent = locked ? '解除锁定' : '锁定地块';
    el('Tip').textContent = locked ? '点击其他格子切换' : '滚轮缩放 · 拖动平移 · 点击锁定';
    schedule();
  }

  function schedule() {
    if (frame) return;
    frame = requestAnimationFrame(() => {
      frame = 0;
      if (map && dialog.open) draw();
    });
  }
  function center(i) {
    fit = locked = false;
    cx = worldX(i); cy = worldY(i);
    zoom = clamp(Math.min(width/14, height/11), 28, 48);
    inspect(i);
  }
  function locate() {
    center(home);
    // 双奇观可能横跨东西接缝，沿短边定中心，保证两个坐标同时可见。
    if (marked.size < 2) return;
    const span=dx*map.width;
    const xs=[...marked].map(i=>map.wrapX===false ? worldX(i) : worldX(i)-Math.round((worldX(i)-cx)/span)*span);
    const ys=[...marked].map(worldY);
    const x1=Math.min(...xs), x2=Math.max(...xs), y1=Math.min(...ys), y2=Math.max(...ys);
    cx=(x1+x2)/2; cy=(y1+y2)/2;
    zoom=Math.min(zoom, width/(x2-x1+4), height/(y2-y1+4));
  }
  function overview() {
    fit = true;
    cx = dx*(map.width-.5)/2; cy = -dy*(map.height-1)/2;
    zoom = Math.min(width/(dx*(map.width+.5)), height/(dy*map.height+.5));
    schedule();
  }
  function resize() {
    if (!map || !dialog.open) return;
    width = canvas.clientWidth; height = canvas.clientHeight;
    const ratio = Math.min(devicePixelRatio || 1, 2);
    canvas.width = Math.round(width*ratio); canvas.height = Math.round(height*ratio);
    ctx.setTransform(ratio,0,0,ratio,0,0);
    if (fit) overview(); else schedule();
  }
  new ResizeObserver(resize).observe(canvas);
  function limit() {
    const span=dx*map.width;
    cx = map.wrapX===false ? clamp(cx,0,span-dx/2) : ((cx%span)+span)%span;
    cy = clamp(cy,-dy*(map.height-1),0);
    schedule();
  }
  function scale(factor, x=width/2, y=height/2) {
    const next = clamp(zoom*factor,Math.max(4,width/(dx*map.width)),75);
    if (factor < 1 && next >= zoom) return overview();
    cx += (x-width/2)*(1/zoom-1/next);
    cy += (y-height/2)*(1/zoom-1/next);
    zoom = next; fit = false; limit();
  }
  function polygon(ctx,x,y,r,points,fill,stroke,weight=1) {
    ctx.beginPath();
    for (const [u,v] of points) ctx.lineTo(x+u*r,y+v*r);
    ctx.closePath();
    if (fill) { ctx.fillStyle=fill; ctx.fill(); }
    if (stroke) { ctx.strokeStyle=stroke; ctx.lineWidth=weight; ctx.stroke(); }
  }
  function label(ctx,x,y,text,size,color,background) {
    ctx.font = `650 ${size}px system-ui, "Microsoft YaHei", sans-serif`;
    if (background) {
      const w = ctx.measureText(text).width + 8;
      ctx.beginPath(); ctx.roundRect(x-w/2,y-size*.67,w,size*1.34,4);
      ctx.fillStyle = background; ctx.fill();
    }
    ctx.fillStyle = color; ctx.fillText(text,x,y);
  }
  function terrain(ctx,zoom,tile,x,y) {
    const [b,e,f,l,,w] = tile;
    const mountain = e === 2 || f === 1, tree = f === 5 || f === 6;
    let fill = colors[l ? 7 : b];
    if (w) fill = '#f5c45f';
    else if (mountain) fill = '#a6a998';
    else if (tree) fill = f === 6 ? '#88b581' : '#6caf8d';
    else if (f === 3) fill = '#c7e2ea';
    polygon(ctx,x,y,zoom+.35,hex,fill,zoom>=10 ? '#183b3038' : null);
    if (zoom<9) return;
    if (w) {
      label(ctx,x,y-zoom*.14,'✦',Math.min(27,zoom*.78),'#835210');
    } else if (mountain) {
      polygon(ctx,x,y,zoom,[[-.72,.4],[0,-.66],[.72,.4]],'#6d746d');
      polygon(ctx,x,y,zoom,[[0,-.66],[.1,.4],[.72,.4]],'#83897e');
      polygon(ctx,x,y,zoom,[[-.34,-.16],[0,-.66],[.35,-.14],[0,-.26]],f===1 ? '#e46535' : '#fffdf3');
    } else {
      if (e === 1) {
        polygon(ctx,x,y,zoom,[[-.69,.05],[-.37,-.34],[-.1,-.06],[.25,-.46],[.68,.05]],'#87773cb8');
        polygon(ctx,x,y,zoom,[[.25,-.46],[.13,.05],[.68,.05]],'#f9df9d99');
      }
      if (tree) {
        for (const u of [-.25,.1]) {
          const px=x+zoom*u, py=y+zoom*(u*.46-.27);
          ctx.fillStyle='#77532d'; ctx.fillRect(px-zoom*.035,py,zoom*.07,zoom*.25);
          if (f===6) polygon(ctx,px,py,zoom,[[-.22,.1],[0,-.32],[.22,.1]],'#23583e');
          else {ctx.fillStyle='#11695b';ctx.beginPath();ctx.arc(px,py-.06*zoom,.2*zoom,0,2*Math.PI);ctx.fill();}
        }
      } else if (f && zoom>=23) label(ctx,x,y-.36*zoom,features[f]?.[0] || '',11,'#325049');
    }
  }
  // 两种预览共用地形与河流绘制；缩略图不读写弹窗的地图、缩放或选中格。
  function baseLayer(ctx,map,width,height,zoom,cx,cy,fit) {
    ctx.clearRect(0,0,width,height);
    ctx.lineJoin = ctx.lineCap = 'round'; ctx.textAlign = 'center'; ctx.textBaseline = 'middle';
    const cells = [];
    // 奇数行右移半格，按地图决定东西环绕，北向上。只绘制视口内的地块。
    for (let r=0;r<map.height;r++) {
      const y = height/2 + (-r*dy-cy)*zoom;
      if (y < -zoom || y > height+zoom) continue;
      const shift = (r&1)/2;
      const first = fit ? 0 : Math.floor((cx-width/2/zoom)/dx-shift);
      const last = fit ? map.width-1 : Math.ceil((cx+width/2/zoom)/dx-shift);
      for (let c=first;c<=last;c++) {
        if (map.wrapX===false && (c<0 || c>=map.width)) continue;
        const x = width/2 + ((c+shift)*dx-cx)*zoom, i = index(c,r,map);
        terrain(ctx,zoom,map.tiles[i],x,y); cells.push([i,x,y]);
      }
    }
    // 河边按东、东南、西南存储。第二遍覆盖相邻格底色。
    ctx.beginPath(); ctx.lineWidth = clamp(zoom*.09,.5,5); ctx.strokeStyle='#257db0';
    for (const [i,x,y] of cells) {
      for (let k=0;k<3;k++) if (map.tiles[i][4] & (1<<k)) {
        ctx.moveTo(x+hex[k][0]*zoom,y+hex[k][1]*zoom);
        ctx.lineTo(x+hex[k+1][0]*zoom,y+hex[k+1][1]*zoom);
      }
    }
    ctx.stroke();
    return cells;
  }
  function draw() {
    const cells = baseLayer(ctx,map,width,height,zoom,cx,cy,fit);
    const mode = el('Overlay').value;
    const path = mode.startsWith('route:') && routes(mode);
    for (const [i,x,y] of cells) {
      const t = map.tiles[i], res = resource(t), v = visible(t);
      const seat = seats.get(i);
      if (seat) polygon(ctx,x,y,zoom*.76,hex,seat.color+'42',seat.color,clamp(zoom*.11,2,4));
      if (marked.has(i)) polygon(ctx,x,y,zoom*.84,hex,null,'#ffbf21',clamp(zoom*.10,2,4));
      if (singles.has(i)) polygon(ctx,x,y,zoom*.68,hex,null,'#822695',clamp(zoom*.07,1.8,3));
      if (i===chosen) {
        polygon(ctx,x,y,zoom*.96,hex,null,'#174b46',5);
        polygon(ctx,x,y,zoom*.96,hex,null,'#fff',3);
      }
      if (seat && zoom>=11) label(ctx,x,y-.42*zoom,seat.label,clamp(zoom*.3,9,14),'white',seat.color);
      if (zoom<16) continue;
      if (res && zoom>=20 && !t[5]) {
        const name = zoom<29 ? res[0][0] : res[0];
        label(ctx,x,y+.07*zoom,name,clamp(zoom*.32,10,14),res[1]==='L' ? '#683267' : '#25413d','#ffffffec');
      }
      if (path) {
        const ours=path[0][i], theirs=path[1][i];
        if (ours>=0 || theirs>=0) label(ctx,x,y+.48*zoom,`${distance(ours)}/${distance(theirs)}`,
          clamp(zoom*.30,9,14),'white',ours<0 || (theirs>=0 && theirs<ours) ? '#963c38' : ours===theirs ? '#615746' : '#155951');
      } else if (mode!=='none' && (mode==='pair' ? v[0]+v[1] : sum(v))) {
        const text = mode==='pair' ? `${v[0]}/${v[1]}` : String(sum(v));
        label(ctx,x,y+.48*zoom,text,clamp(zoom*.31,9,15),'#fff','#15372dde');
      }
    }
  }

  // 用最近六边形中心拾取，接缝和最上、最下行外的空白不能误选。
  function hit(x,y) {
    const u = cx+(x-width/2)/zoom, v = cy+(y-height/2)/zoom;
    let best = -1, distance = Infinity;
    for (let r=Math.floor(-v/dy);r<=Math.ceil(-v/dy);r++) {
      if (r<0 || r>=map.height) continue;
      const shift = (r&1)/2, c = Math.round(u/dx-shift);
      if ((fit || map.wrapX===false) && (c<0 || c>=map.width)) continue;
      const a = Math.abs(u-(c+shift)*dx), b = Math.abs(v+r*dy), d = a*a+b*b;
      if (a<=dx/2 && b+a/dx<=1 && d<distance) {best=index(c,r);distance=d;}
    }
    return best;
  }
  canvas.onpointerdown = e => {
    if (!map || !e.isPrimary || e.button!==0) return;
    canvas.setPointerCapture(e.pointerId);
    drag = {x:e.clientX,y:e.clientY,cx,cy,moved:false};
  };
  canvas.onpointermove = e => {
    if (!map || !e.isPrimary) return;
    if (!drag) {
      if (locked || e.pointerType==='touch') return;
      const i = hit(e.offsetX,e.offsetY);
      if (i>=0 && chosen!==i) inspect(i);
      return;
    }
    const x=e.clientX-drag.x, y=e.clientY-drag.y;
    if (fit || (!drag.moved && Math.hypot(x,y)<4)) return;
    drag.moved = true;
    cx=drag.cx-x/zoom; cy=drag.cy-y/zoom; limit();
  };
  canvas.onpointerup = e => {
    if (!drag || !e.isPrimary) return;
    const i = hit(e.offsetX,e.offsetY);
    if (!drag.moved && i>=0) {
      if (fit || zoom<16) center(i);
      locked = !locked || chosen!==i;
      inspect(i);
    }
    drag=null;
  };
  canvas.onlostpointercapture = () => {drag=null;};
  canvas.onwheel = e => { e.preventDefault(); scale(e.deltaY<0 ? 1.2 : 1/1.2,e.offsetX,e.offsetY); };
  canvas.onkeydown = e => {
    if (!map) return;
    const delta = {ArrowLeft:[-1,0],ArrowRight:[1,0],ArrowUp:[0,1],ArrowDown:[0,-1]}[e.key];
    if (!delta) return;
    e.preventDefault();
    const i=index(col(chosen)+delta[0],clamp(row(chosen)+delta[1],0,map.height-1));
    locked=true; fit=false; cx=worldX(i); cy=worldY(i); inspect(i);
  };
  el('In').onclick = () => scale(1.25);
  el('Out').onclick = () => scale(.8);
  el('Fit').onclick = overview;
  el('Home').onclick = locate;
  el('Pin').onclick = () => {locked=!locked;inspect(chosen);};
  el('Overlay').onchange = () => { if (map) inspect(chosen); };
  el('Jump').onchange = e => {if (e.target.value) center(Number(e.target.value)); e.target.value='';};
  function showYields(full) {
    revealed=full;
    el('Visible').setAttribute('aria-pressed',String(!full));
    el('Full').setAttribute('aria-pressed',String(full));
    inspect(chosen);
  }
  el('Visible').onclick = () => showYields(false);
  el('Full').onclick = () => showYields(true);
  el('Close').onclick = () => dialog.close();
  dialog.onclose = () => {request?.abort(); request=map=drag=null;};

  // 仅保留最近一次快览，点开大图时复用同一条已校验记录。
  let lastPreview;
  async function readMap(id,item,signal,preview=false) {
    const query = new URLSearchParams({id,seq:item.seq});
    if (item.planVersion) query.set('version',item.planVersion);
    const url = '/api/minimap?'+query;
    let data = lastPreview?.url===url ? lastPreview.data : null;
    if (!data) {
      const response = await fetch(url,{signal});
      data = await response.json();
      if (!response.ok) throw new Error(data.error || '无法重建地图');
    }
    if (data.seed!==item.seed || data.width!==item.width) throw new Error('榜单记录已改变，请刷新后重试');
    if (data.opening && data.opening.seats[0]!==item.tile) throw new Error('出生点与榜单不一致，请核对方案版本');
    if (preview && !signal.aborted) lastPreview = {url,data};
    return data;
  }
  async function thumbnail(canvas,id,item,signal) {
    const data = await readMap(id,item,signal,true);
    if (signal.aborted) return;
    const ctx = canvas.getContext('2d'), w=340, h=200;
    canvas.width=w*2; canvas.height=h*2; ctx.scale(2,2);
    const [x,y] = item.whole ? [(data.width-1)/2,(data.height-1)/2] : item.xy;
    const size = item.whole ? Math.min(w/(dx*(data.width+.5)),h/(dy*data.height+.5)) : 9;
    const cells = baseLayer(ctx,data,w,h,size,dx*(x+(item.whole ? .25 : (y&1)/2)),-dy*y,item.whole);
    const start = data.opening, marks = new Map();
    start?.minors.forEach(i=>marks.set(i,'#734397'));
    start?.seats.slice(1).forEach(i=>marks.set(i,'#ad3f2f'));
    start?.cities.slice(1).forEach(i=>marks.set(i,'#116a85'));
    for (const [i,px,py] of cells) {
      if (i===item.tile) label(ctx,px,py,start?'我':'◎',11,'white','#164841');
      else if (marks.has(i)) polygon(ctx,px,py,5,hex,marks.get(i),'white');
    }
    return start ? '青色分城 · 红色文明 · 紫色城邦' : '金色为自然奇观';
  }
  async function open(id, item, board, config, candidate) {
    const title = item.caption || `${config.boards[board]} ${item.value}`;
    const wood = board === (config.wonderBoards?.wood ?? 0);
    request?.abort();
    const pending = new AbortController();
    request = pending;
    el('Title').textContent=`地块预览 · ${item.seed}`;
    el('Context').textContent=item.whole ? title : `${title}　·　榜单坐标 (${item.xy.join(', ')})`;
    el('Body').hidden = true;
    el('Message').hidden = false;
    el('Message').textContent='正在按任务配置重建天然地图…';
    dialog.showModal(); dialog.scrollTop=0;
    try {
      const data = await readMap(id,item,pending.signal);
      if (pending!==request || !dialog.open) return;
      const start = data.opening;
      map=data;
      seats=new Map(); candidates=new Set(start?.candidates);
      el('Overlay').querySelectorAll('[data-route]').forEach(option=>option.remove());
      if (el('Seats')) el('Seats').hidden=!start;
      if (el('Note')) el('Note').textContent=start ? '开局预测含补偿。步数为我方 / 最近对手，— 表示不可达。首都闭境只限对手。分城为贪心方案，非上限。' : '天然地块，不含出生补偿、文明特性或改良。可坐城仅指地形条件。';
      if (start) {
        for (const [key,name] of routeNames) {
          const option=new Option(name,`route:${key}`);
          option.dataset.route='1'; el('Overlay').add(option);
        }
        start.minors.forEach(i=>seats.set(i,{name:'城邦起点',label:'邦',color:'#734397'}));
        start.seats.forEach((i,k)=>seats.set(i,{name:`${k?'对手':'玩家'} · ${start.leaders[k]}`,
          label:k?'敌':'我',color:k?'#ad3f2f':'#175550'}));
        start.cities.slice(1).forEach((i,k)=>seats.set(i,{name:`分城 ${k+1}`,label:k+1,color:'#116a85'}));
        el('Context').textContent+=` · ${start.leaders[0]} · 游戏种子 ${start.gameSeed} · ${start.seats.length-1} AI · ${start.minors.length} 城邦`+
          (start.cities.length ? ` · 布局 ${start.cities.length} 城` : '');
      }
      integration?.preview(candidate,()=>[col(chosen),row(chosen)]);
      home=item.whole ? Math.floor(data.height/2)*data.width+Math.floor(data.width/2) : item.position[0];
      // 奇观榜的第二项是奇观编号，不是地块下标；距离榜则是另一座奇观的位置。
      const wonder = item.detail?.wonder || item.wonder;
      const positions = item.whole ? [] : wonder ? [home,...item.position.slice(2)] : item.position;
      marked=new Set(positions.filter(i=>i>=0));
      singles=new Set((data.singles || []).map(o=>o[1]));
      el('Single').hidden = !singles.size;
      for (const [,tile] of item.goods || []) marked.add(tile);
      const benefits = item.detail?.tiles || data.benefits?.[wonder] || [];
      bonus=new Map(benefits.map(t=>[t.index,t.bonus]));
      if (wood) {
        for (const t of benefits) if (t.hill && [5,6].includes(t.feature)) marked.add(t.index);
      }
      const jump=el('Jump');
      jump.replaceChildren(new Option('定位地块 / 奇观',''));
      for (const i of marked) jump.add(new Option(`榜单 · ${col(i)}, ${row(i)}`, i));
      for (const [i,seat] of seats) jump.add(new Option(`${seat.name} (${col(i)}, ${row(i)})`,i));
      for (const i of singles) {
        const name = map.resources[map.tiles[i][6]][0];
        jump.add(new Option(`孤品 · ${name} (${col(i)}, ${row(i)})`, i));
      }
      for (const [key,name] of Object.entries(map.wonders)) {
        const i=map.tiles.findIndex(t=>t[5]===Number(key));
        if (i>=0) jump.add(new Option(name, i));
      }
      el('Message').hidden=true; el('Body').hidden=false;
      const total = board === config.wonderBoards?.total || (board>=4 && board<=8);
      el('Overlay').value = total ? 'total' : 'pair';
      resize(); locate(); showYields(false);
    } catch (error) {
      if (pending!==request || pending.signal.aborted) return;
      el('Body').hidden=true; el('Message').hidden=false;
      el('Message').textContent=error.message;
    }
  }
  function attach(cell, id, item, board, config) {
    const button = document.createElement('button');
    button.type='button';
    button.className='mini-open';
    button.setAttribute('aria-label', `查看种子 ${item.seed} 的小地图，坐标 ${cell.textContent}`);
    button.innerHTML='<svg class="icon" aria-hidden="true"><use href="#pin"/></svg>';
    button.append(cell.textContent);
    cell.replaceChildren(button);
    const candidate=integration?.attach(cell,id,item,board);
    button.onclick=() => open(id,item,board,config,candidate);
  }
  return {attach,thumbnail,open};
})();
