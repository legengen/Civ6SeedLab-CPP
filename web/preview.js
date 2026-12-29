'use strict';
// 预览按命中行重建，不能读取可能已经改变的筛选表单。
const dialog = $('mapDialog'), canvas = $('mapCanvas'), ctx = canvas.getContext('2d');
const biomes = ['海洋','海岸','草原','平原','沙漠','冻土','雪地','湖泊'];
const terrainColors = ['#4487aa','#83c4cf','#aacf86','#dbca86','#f1d39b','#b9c7b1','#edf3ee','#74b7cc'];
const features = ['','火山','泛滥平原','冰','沼泽','雨林','森林','礁石','绿洲','地热裂缝'];
const point = Math.sqrt(3), stepY = 1.5;
const vertices = Array.from({length:6},(_,i) => [Math.cos((i-.5)*Math.PI/3),Math.sin((i-.5)*Math.PI/3)]);
let world, selected, drag, revision = 0, frame = 0;
let previewItem, previewRequest, moveWindow;
let cx,cy,scale,fitMode,width,height;
const position = index => {
  const y = Math.floor(index / world.width);
  return [(index % world.width + (y&1)*.5)*point, -stepY*y];
};
const limit = (n,a,b) => Math.min(b,Math.max(a,n));
function limitView() {
  const span = world.width*point;
  if (world.wrapX===false) {
    const maxX=span-point/2, pad=Math.min(maxX/2,Math.max(0,width/(2*scale)-point/2));
    cx=limit(cx,pad,maxX-pad);
  } else cx = ((cx % span)+span)%span;
  const margin = Math.min((world.height-1)*stepY/2, Math.max(0,height/(2*scale)-1));
  cy = limit(cy, -(world.height-1)*stepY + margin, -margin);
}
function resizeMap() {
  if (!world || (!dialog.open && !atlasUI.active()) || $('mapBody').hidden) return;
  width = canvas.clientWidth;
  height = canvas.clientHeight;
  const dpi = Math.min(2,window.devicePixelRatio || 1);
  canvas.width = Math.round(width*dpi);
  canvas.height = Math.round(height*dpi);
  ctx.setTransform(dpi,0,0,dpi,0,0);
  if (fitMode) fitMap();
  else {limitView(); scheduleDraw();}
}
function fitScale() {
  return Math.min(width/((world.width+.6)*point),height/(world.height*stepY+.7));
}
function fitMap() {
  fitMode = true;
  cx = (world.width/2-.25)*point;
  cy = -(world.height-1)*stepY/2;
  scale = fitScale();
  scheduleDraw();
}
// 切换同图候选时也切换三环、孤品和垄断高亮，仍由引擎按该坐标计算，不在浏览器另写一套资源规则。
function switchSite(i) {
  const rank=world?.siteRanks?.get(i);
  if (!rank || rank===+previewItem.图内排名 || atlasUI.active()) return false;
  const point=`${i%world.width}:${Math.floor(i/world.width)}`;
  const item={...previewItem,资源中心坐标:point,命中地块:point,图内排名:String(rank)};
  const key=previewKey(item), row=[...$('planRows').rows].find(r=>r.dataset.previewKey===key);
  openPreview(item,row);
  return true;
}
function locate() {
  if (switchSite(+$('mapTarget').value)) return;
  fitMode = false;
  selected = +$('mapTarget').value;
  $('mapPoint').disabled=false;
  [cx,cy] = position(selected);
  scale = limit(Math.min(width/19,height/12),17,46);
  limitView();
  describe(selected);
  scheduleDraw();
}
function zoom(factor,x=width/2,y=height/2) {
  const next = limit(scale*factor,fitScale(),86);
  if (next <= fitScale()) return fitMap();
  fitMode = false;
  cx += (x-width/2)*(1/scale-1/next);
  cy += (y-height/2)*(1/scale-1/next);
  scale = next;
  limitView();
  scheduleDraw();
}
// 多格奇观逐格取最小值，坐标目标只看该格。无城邦与距离为零（正好占格）不同。
function nearestCity(data,plots,cities=data.cityStates) {
  let gap=Infinity,city;
  for (const c of cities) for (const tile of plots) {
    const d=LuxuryAtlas.hexDistance(data.width,tile,c.tile,data.wrapX);
    if (d<gap) {gap=d;city=c;}
  }
  return {gap,city};
}
function describe(i) {
  world.hover=i;
  const [b,e,f,l,,w,r,added,flags,adjacent,yields,visible] = world.tiles[i];
  const info = [`(${i%world.width}, ${Math.floor(i/world.width)})`,l ? '湖泊' : biomes[b]];
  const zone=world.atlas?.regions[world.atlas.zones[i]];
  if (zone) info.push(zone.name);
  if (e) info.push(e===1?'丘陵':'山脉');
  if (f) info.push(features[f]);
  if (w) info.push(names.get(String(w)));
  if (r>=0) info.push(resourceNames.get(r)+(added?'（开局补偿）':''));
  const luxury=world.luxuries.get(r);
  if (luxury) info.push(luxury.world===1 ? '孤品 · 全图仅此一份' : `全图 ${luxury.world} 份 · 垄断需控制 ${luxury.required} 份`);
  if (world.marked.has(i)) info.push(world.siteRanks?.has(i)?`规则中心 #${world.siteRanks.get(i)}`:previewItem.资源中心坐标?'资源统计中心':previewItem.扩张中心?'孤品集中区中心':previewItem.目标坐标?'反查目标':'规则命中');
  if (world.counted.has(i)) info.push('已计入本次资源数');
  if (flags&1) info.push('淡水');
  if (flags&2) info.push('沿河');
  if (flags&4) info.push('沿海');
  if (flags&8) info.push('临湖');
  if (flags&16) info.push('地形可坐城');
  if (adjacent && !w) info.push(`邻接奇观 ${adjacent} 格`);
  if (i===world.player) info.push('玩家出生点');
  const openings=atlasUI.active() && atlasUI.matches(i);
  if (openings) info.push(`可选出生点 · ${number(openings)} 组方案`);
  const opponent=world.rivals.get(i);
  if (opponent) info.push(opponent.civilization,opponent.leader);
  const city=world.byCity.get(i);
  if (city) info.push(`城邦 · ${city.name}（${city.category}）`);
  else if (world.cities.has(i)) info.push('城邦');
  else if (world.cityStates.length && (w || luxury || i===world.player || world.marked.has(i))) {
    const near=nearestCity(world,w?world.footprints.get(w):[i]);
    info.push(`最近城邦 ${near.city.name} · ${near.gap} 格`);
  }
  const total=v=>v.reduce((a,b)=>a+b,0);
  const names6=['粮食','生产力','金币','科技','文化','信仰'];
  const output=v=>v.map((n,j)=>n ? `${n}${names6[j]}` : '').filter(Boolean).join(' ') || '无基础产出';
  const line = visible ? `可见 ${total(visible)}（${output(visible)}） · 揭示后 ${total(yields)}（${output(yields)}）` : `未改良 ${total(yields)} · ${output(yields)}`;
  $('tileInfo').replaceChildren(element('strong',line),element('span',info.join(' · ')));
  $('tileInfo').scrollTop=0;
}
function scheduleDraw() {
  if (!frame) frame = requestAnimationFrame(() => { frame=0; if (world && (dialog.open || atlasUI.active())) drawMap(); });
}
function polygon(points,x,y,r,color,stroke,line=1) {
  ctx.beginPath();
  for (const [a,b] of points) ctx.lineTo(x+a*r,y+b*r);
  ctx.closePath();
  if (color) {ctx.fillStyle=color;ctx.fill();}
  if (stroke) {ctx.lineWidth=line;ctx.strokeStyle=stroke;ctx.stroke();}
}
function text(value,x,y,color,size) {
  ctx.fillStyle=color;
  ctx.font=`600 ${size}px "Microsoft YaHei UI", sans-serif`;
  ctx.fillText(value,x,y);
}
function drawTile(i,x,y) {
  const [biome,e,f,l,,w] = world.tiles[i];
  const fill = w ? (world.targets.has(w)?'#f3c455':'#f1da91') : terrainColors[l?7:biome];
  const tint=atlasUI.active()?atlasUI.base(i,fill):null;
  polygon(vertices,x,y,scale+.4,tint??fill,scale>10?'#24483835':null);
  if (tint && (scale<13 || w)) return;
  if (w) {
    if (scale>12) text('✦',x,y,'#825314',Math.min(scale,26));
    return;
  }
  if (scale<8) {
    if (e===2 || f===5 || f===6) polygon(vertices,x,y,scale*.75,e===2?'#817d68':'#568560');
    return;
  }
  if (e===2 || f===1) {
    polygon([[-.74,.46],[0,-.68],[.74,.46]],x,y,scale,'#716d61');
    polygon([[0,-.68],[.06,.46],[.74,.46]],x,y,scale,'#999581');
    polygon([[-.33,-.17],[0,-.68],[.33,-.17],[0,-.28]],x,y,scale,f===1?'#e26d3f':'#f9f7eb');
  } else {
    if (e===1) {
      polygon([[-.76,.27],[-.42,-.22],[-.1,.08],[.28,-.34],[.76,.27]],x,y+scale*.1,scale,'#80682da6');
      polygon([[-.42,-.22],[-.1,.08],[-.27,.27]],x,y+scale*.1,scale,'#f8e5a5');
    }
    if (f===5 || f===6) {
      const green = f===6 ? '#266344' : '#157d6c';
      for (const a of [-.25,.18]) {
        const px=x+scale*a, py=y+scale*(a-.25);
        ctx.fillStyle='#655c32';ctx.fillRect(px-scale*.04,py,.08*scale,.33*scale);
        if (f===6) polygon([[-.25,.12],[0,-.36],[.25,.12]],px,py,scale,green);
        else {ctx.fillStyle=green;ctx.beginPath();ctx.arc(px,py-.08*scale,.23*scale,0,2*Math.PI);ctx.fill();}
      }
    } else if (f && scale>=16) text(features[f].slice(0,1),x,y-.3*scale,'#47695e',Math.min(scale*.5,13));
  }
}
function drawMap() {
  ctx.clearRect(0,0,width,height);
  ctx.textAlign='center';ctx.textBaseline='middle';ctx.lineJoin='round';ctx.lineCap='round';
  const visible = [];
  // 与引擎采用相同的奇数行偏移、东西边界和北向上坐标。
  for (let row=0;row<world.height;row++) {
    const y=height/2+(-row*stepY-cy)*scale;
    if (y < -scale || y > height+scale) continue;
    const shift=(row&1)*.5;
    const lo=fitMode?0:Math.floor((cx-width/2/scale)/point-shift);
    const hi=fitMode?world.width-1:Math.ceil((cx+width/2/scale)/point-shift);
    for (let col=lo;col<=hi;col++) {
      if (world.wrapX===false && (col<0 || col>=world.width)) continue;
      const index=row*world.width+((col%world.width)+world.width)%world.width;
      const x=width/2+((col+shift)*point-cx)*scale;
      visible.push([index,x,y]);
      drawTile(index,x,y);
    }
  }
  // 三个河边位依次是东、东南和西南。
  ctx.strokeStyle='#268cbf';ctx.lineWidth=limit(scale*.085,.65,4);ctx.beginPath();
  for (const [i,x,y] of visible) {
    const bits=world.tiles[i][4];
    for (let edge=0;edge<3;edge++) if (bits & (1<<edge)) {
      ctx.moveTo(x+vertices[edge][0]*scale,y+vertices[edge][1]*scale);
      ctx.lineTo(x+vertices[edge+1][0]*scale,y+vertices[edge+1][1]*scale);
    }
  }
  ctx.stroke();
  if (atlasUI.active()) {
    atlasUI.overlay(visible);
    world.visible=visible;
    return;
  }
  const labels = [];
  for (const [i,x,y] of visible) {
    const [b,,,,,w,r,added]=world.tiles[i];
    if (world.counted.has(i) && $('showCounted').checked && (b>=2 || $('showWater').checked))
      polygon(vertices,x,y,scale*.96,null,'#006664',limit(scale*.09,1.2,3));
    if (world.hits.has(i) && $('showGoods').checked && (b>=2 || $('showWater').checked)) {
      polygon(vertices,x,y,scale*.88,null,'#852d68',limit(scale*.1,1.6,4));
    }
    if (world.marked.has(i)) polygon(vertices,x,y,scale*.78,null,'#ffcf36',limit(scale*.12,2,5));
    if (i===selected && !fitMode) polygon(vertices,x,y,scale*.94,null,'#fff',3);
    if (r>=0 && $('showGoods').checked && (b>=2 || $('showWater').checked) && scale>=13) {
      const name=resourceNames.get(r);
      const label=scale<23?name[0]:name;
      const size=limit(scale*.39,9,14), half=(label.length*size+6)/2;
      const top=y+scale*.39;
      ctx.fillStyle=added?'#ffe2b3':'#fffdf1ed';
      ctx.beginPath();ctx.roundRect(x-half,top-size*.69,2*half,size*1.4,4);ctx.fill();
      text(label,x,top+1,'#303c30',size);
    }
    const player=i===world.player, city=world.cities.has(i)&&$('showCity').checked;
    const rival=$('showAI').checked && world.rivals.get(i);
    if (rival) {
      ctx.beginPath();ctx.arc(x,y,limit(scale*.24,4,9),0,Math.PI*2);
      ctx.fillStyle='#275489';ctx.fill();ctx.strokeStyle='#fff';ctx.lineWidth=1.5;ctx.stroke();
      if (scale>=16 || fitMode) labels.push({x,y,color:'#275489',priority:-1,label:rival.civilization,player:true});
    }
    const main=world.targets.has(w);
    if (player || city || (w && world.anchors.get(w)===i)) {
      const color=player?'#a33733':city?'#563d77':main?'#81500b':'#806635';
      if (scale<13 || city) {
        ctx.beginPath();ctx.arc(x,y,player?6:city?limit(scale*.3,2.5,10):4,0,Math.PI*2);
        ctx.fillStyle=color;ctx.fill();ctx.lineWidth=1.5;ctx.strokeStyle='#fff';ctx.stroke();
        if (city && scale>=24) text('城',x,y,'white',11);
        if (city && scale>=19 && world.byCity.has(i))
          labels.push({x,y,color,priority:-2,label:world.byCity.get(i).name,player:true});
      }
      if (!city && (player || main || scale>=16 || fitMode)) {
        labels.push({x,y,color,priority:player?2:main?1:0,label:player?'出生点':names.get(String(w)),player});
      }
    }
  }
  // 优先安放玩家与目标奇观，邻近标记上下错开，避免挡住地块或彼此覆盖。
  const placed=[];
  labels.sort((a,b)=>b.priority-a.priority);
  for (const {x,y,color,label,player} of labels) {
    const size=scale<18?11:13, half=(label.length*size+16)/2;
    const px=limit(x,half+3,width-half-3);
    if (x<0 || x>width || y<0 || y>height) continue;
    const dy=scale<13 ? -18 : player ? -scale*.45 : 0;
    const py=[dy,18,-18,42,-42].map(d=>limit(y+d,13,height-13)).find(v=>
      !placed.some(p=>Math.abs(p.x-px)<p.half+half+4 && Math.abs(p.y-v)<25));
    if (py===undefined) continue;
    placed.push({x:px,y:py,half});
    if (Math.abs(py-y)>12) {
      ctx.beginPath();ctx.moveTo(x,y);ctx.lineTo(px,py);ctx.strokeStyle=color;ctx.lineWidth=1.5;ctx.stroke();
    }
    ctx.fillStyle=color;ctx.beginPath();ctx.roundRect(px-half,py-11,half*2,22,6);ctx.fill();
    ctx.strokeStyle='#ffffffbb';ctx.lineWidth=1;ctx.stroke();text(label,px,py+1,'white',size);
  }
  world.visible=visible;
}
canvas.onwheel = event => {
  event.preventDefault();
  zoom(event.deltaY<0?1.18:1/1.18,event.offsetX,event.offsetY);
};
canvas.onpointerdown = e => {
  canvas.setPointerCapture(e.pointerId);
  drag={x:e.offsetX,y:e.offsetY,cx,cy,moved:false};
};
function tileAt(e) {
  let best=scale+1,hit=-1;
  for (const [i,x,y] of world.visible || []) {
    const d=Math.hypot(x-e.offsetX,y-e.offsetY);
    if (d<best) {best=d;hit=i;}
  }
  return hit;
}
canvas.onpointerleave=()=>{if(world && !drag && selected>=0) describe(selected);};
canvas.onpointermove = e => {
  if (!world) return;
  if (!drag) {
    if (e.pointerType==='mouse') {
      const hit=tileAt(e);
      if (hit>=0 && hit!==world.hover) describe(hit);
    }
    return;
  }
  const dx=e.offsetX-drag.x,dy=e.offsetY-drag.y;
  if (!drag.moved && Math.hypot(dx,dy)<4) return;
  drag.moved=true;
  if (fitMode) return;
  cx=drag.cx-dx/scale;cy=drag.cy-dy/scale;
  limitView();scheduleDraw();
};
canvas.onpointerup = e => {
  if (drag && !drag.moved) {
    const hit=tileAt(e);
    if (hit>=0) {
      if (switchSite(hit)) return;
      selected=hit;
      $('mapPoint').disabled=false;
      describe(hit);
      if (atlasUI.active()) atlasUI.pick(hit,true);
      if (fitMode) {fitMode=false;[cx,cy]=position(hit);scale=32;limitView();}
      scheduleDraw();
    }
  }
  drag=null;
};
canvas.onpointercancel = () => drag=null;
$('larger').onclick=()=>zoom(1.35);
$('smaller').onclick=()=>zoom(1/1.35);
$('fit').onclick=fitMap;
$('locate').onclick=$('mapTarget').onchange=locate;
for (const id of ['showGoods','showCounted','showWater','showCity','showAI']) $(id).onchange=scheduleDraw;
// 表格会随扫描、排序重新生成，按种子和开局组合标识当前方案。
function previewKey(item) {
  return [item.地图种子,item.方案编号,item.条件组,item.领袖键,item.游戏种子,item.随机AI,item.城邦数,item.资源量,item.开局,item.地脉,item.排除奇观,item.排除城邦,item.资源中心坐标].join('/');
}
function markPreview(row,active,button=row.querySelector('.preview')) {
  row.classList.toggle('previewing',active);
  button.setAttribute('aria-pressed',String(active));
}
function bindPreviewRow(row,button,item) {
  if (item.本图保留) row.dataset.previewKey=previewKey(item);
  button.setAttribute('aria-label',`预览地图 ${item.地图种子}`+(item.本图保留?` 中心 ${item.资源中心坐标}`:''));
  button.onclick=()=>openPreview(item,row);
  row.onclick=e=>{
    if (!dialog.open || e.target.closest('button,input,a,label,select') || !window.getSelection().isCollapsed) return;
    openPreview(item,row);
  };
  markPreview(row,!!previewItem && previewKey(item)===previewKey(previewItem),button);
}
function clearPreview() {
  previewTrials.clear();
  atlasUI.close();
  $('viewAtlas').disabled=true;
  revision++;
  previewRequest?.abort();
  previewRequest=previewItem=moveWindow=world=drag=null;
  selected=-1;
  $('mapPoint').disabled=true;
  $('tileInfo').replaceChildren();
  document.querySelectorAll('tr.previewing').forEach(row=>markPreview(row,false));
}
function closePreview() {
  if (!dialog.open && !atlasUI.active() && !previewItem && !previewRequest) return;
  clearPreview();
  dialog.close();
}
$('closeMap').onclick=closePreview;
dialog.onclose=()=>{if (!dialog.open && !atlasUI.active() && previewItem) clearPreview();};
document.addEventListener('keydown',e=>{
  if (e.key==='Escape' && !document.querySelector('dialog:modal') && dialog.open && !e.defaultPrevented) closePreview();
});
function pickMapPoint(second) {
  if (!world||selected<0||!previewItem) return;
  const point=`${selected%world.width}:${Math.floor(selected/world.width)}`;
  if(previewItem.fixed) startPanel.choosePoint(point,second);
  else startPanel.open(previewItem,null,point);
}
$('mapPoint').onclick=()=>pickMapPoint(false);
$('mapSecondPoint').onclick=()=>pickMapPoint(true);
$('mapStarts').onclick=()=>{
  if (world?.siteRanks?.has(selected)) return pickMapPoint(false);
  if (previewItem) startPanel.open(previewItem);
};

// 只有拖动标题栏才移动浮窗，画布内的拖动仍然平移地图。
function movePreview(x,y) {
  if (dialog.classList.contains('docked')) {
    dialog.style.width=dialog.offsetWidth+'px';
    dialog.classList.remove('docked');
  }
  const root=document.documentElement;
  dialog.style.left=limit(x,0,Math.max(0,root.clientWidth-dialog.offsetWidth))+'px';
  dialog.style.top=limit(y,0,Math.max(0,root.clientHeight-dialog.offsetHeight))+'px';
  dialog.style.margin='0';
  dialog.style.right=dialog.style.bottom='auto';
}
const handle=$('mapHandle');
handle.onpointerdown=e=>{
  if (!e.isPrimary || e.button!==0 || e.target.closest('button')) return;
  const box=dialog.getBoundingClientRect();
  moveWindow={id:e.pointerId,dx:e.clientX-box.left,dy:e.clientY-box.top};
  handle.setPointerCapture(e.pointerId);
};
handle.onpointermove=e=>{
  if (moveWindow?.id===e.pointerId) movePreview(e.clientX-moveWindow.dx,e.clientY-moveWindow.dy);
};
handle.onlostpointercapture=()=>moveWindow=null;
function keepPreviewVisible() {
  if (dialog.open && dialog.style.left) movePreview(dialog.offsetLeft,dialog.offsetTop);
}
new ResizeObserver(keepPreviewVisible).observe(dialog);
new ResizeObserver(resizeMap).observe(canvas);
window.addEventListener('resize',keepPreviewVisible);
for (const [key,color] of [...biomes.slice(2,7).map((b,i)=>[b,terrainColors[i+2]]),['水域',terrainColors[7]],['河流','#268cbf'],['自然奇观','#f3c455'],['出生点','#a33733'],['其他文明','#275489'],['城邦','#563d77'],['开局补偿','#ffe2b3'],['孤品 / 垄断候选','#852d68'],['规则命中','#ffcf36']]) {
  const item=element('span',key),swatch=element('i');
  swatch.style.background=color;item.prepend(swatch);$('legend').append(item);
}
// 普通预览、分布底图和单局核对共用一套参数转换，不能从当前可编辑表单反推开局。
function previewBody(item) {
  const body=new URLSearchParams({map:mapKey(item),first:item.地图种子,count:'1',size:item.尺寸,temperature:item.气温,
    age:item.世界年龄,rainfall:item.降雨,sea:item.海平面,resources:item.资源量,start:item.开局,ley:item.地脉});
  if (item.排除奇观) body.set('exclude-wonders',item.排除奇观.replaceAll('|',','));
  if (item.聚类半径) body.set('cluster-radius',item.聚类半径);
  if (item.主奇观编号) body.set('wonder',item.主奇观编号);
  if (item.资源中心坐标) body.set('center-plot',item.资源中心坐标);
  if (+item.起始环) {body.set('from',item.起始环);body.set('radius',item.结束环);}
  if (item.每种改良上限) body.set('max-improvements',item.每种改良上限);
  if (item.限定奢侈编号) body.set('monopoly-resource',item.限定奢侈编号);
  if (item.计水上==='1') body.set('water','1');
  if (item.资源中心==='主奇观') body.set('around','wonder');
  if (item.领袖键) {
    if (item.排除城邦) body.set('exclude-city-states',item.排除城邦.replaceAll('|',','));
    body.set('leader',item.领袖键);body.set('game',item.游戏种子);
    body.set('ai',item.随机AI);body.set('minors',item.城邦数);
    if (item.仅天然==='1') body.set('natural','1');
  }
  // 仅覆盖统计窗口，不动用于定位、反查和复制设置的原始奇观与命中格。
  if(item.displayScope) {
    const center=item.displayScope;
    if(center!=='window')body.delete('center-plot');
    if(center==='world')body.delete('wonder');
    if(center==='second')body.set('wonder',item.第二奇观编号);
    if(item.领袖键)body.set('around',['wonder','second'].includes(center)?'wonder':'start');
    else body.delete('around');
  }
  return body;
}
async function loadPreviewWorld(item,signal) {
  const body=previewBody(item);
  const data=await request('/api/atlas',{method:'POST',body,signal});
  const targets=new Set([+item.主奇观编号,+item.第二奇观编号].filter(Boolean));
  const anchors=new Map(),footprints=new Map();
  data.tiles.forEach((tile,i)=>{
    const id=tile[5];if (!id) return;
    if (!anchors.has(id)) {anchors.set(id,i);footprints.set(id,[]);}
    footprints.get(id).push(i);
  });
  const luxuries=new Map(data.luxuries.map(l=>[l.id,l]));
  const hits=new Map(data.luxuries.filter(l=>l.tile>=0 && (l.possible || l.world===1)).map(l=>[l.tile,l]));
  const coords=[item.资源中心坐标,item.扩张中心,item.目标坐标,item.第二目标坐标].filter(Boolean);
  const marked=new Set([...coords,...(item.命中地块 || '').split('|')].filter(Boolean).map(pair=>{
    const [x,y]=pair.split(':').map(Number);return y*data.width+x;
  }));
  if (item.本图保留 && item.资源中心坐标) {
    const centers=item.centerGroup ? (await request('/api/plan/centers?'+new URLSearchParams(item.centerGroup),{signal})).centers : [item.资源中心坐标];
    data.siteRanks=new Map();
    for (const [index,pair] of centers.entries()) {
      const [x,y]=pair.split(':').map(Number),i=y*data.width+x;
      data.siteRanks.set(i,item.centerGroup ? index+1 : +item.图内排名);
      marked.add(i);
    }
  }
  const counted=new Set(+item.起始环 && (item.资源总数 || item.displayScope) ? data.counted : []);
  return {...data,targets,anchors,footprints,luxuries,hits,marked,counted,byCity:new Map(data.cityStates.map(c=>[c.tile,c])),cities:new Set(data.cities),rivals:new Map(data.opponents.map(o=>[o.tile,o]))};
}
async function openPreview(item,row,expand=false,base=null) {
  clearPreview();
  const version=revision;
  previewItem=item;
  $('mapStarts').hidden=!!item.fixed;
  const editTargets=item.fixed && item.目标坐标;
  $('mapPoint').textContent=editTargets?'设为主目标':'查此格附近';
  $('mapSecondPoint').hidden=!editTargets;
  previewRequest=new AbortController();
  if (row) markPreview(row,true);
  $('mapBody').hidden=true;
  $('mapTitle').textContent=`${item.地图类型} · ${item.地图种子}`;
  $('mapMeta').textContent='正在重建地图…';
  // 初次打开时占用右栏上部。切换结果沿用位置，拖动标题栏后恢复浮窗。
  if (!dialog.open && !expand) {
    const workspace=!$('planPage').hidden ? $('planWorkspace') : $('mapsPage').hidden ? $('startsWorkspace') : $('workspace');
    workspace.prepend(dialog);
    dialog.removeAttribute('style');
    dialog.classList.add('docked');
    dialog.show();
  }
  dialog.scrollTop=0;
  try {
    const data=await loadPreviewWorld(item,previewRequest.signal);
    if (version!==revision) return;
    if (base && item.领袖键 && data.cityStates.length!==+item.城邦数)
      throw Error('城邦未能完整分配，请调整名单或数量。');
    if (base && data.player>=0) {
      item.出生X=String(data.player%data.width);
      item.出生Y=String(Math.floor(data.player/data.width));
    }
    world=data;
    previewTrials.setup(item,data,base);
    const {marked,hits,targets,anchors}=world;
    const coords=item.资源中心坐标||item.扩张中心||item.目标坐标||item.第二目标坐标;
    const player=data.player>=0;
    const target=$('mapTarget');target.replaceChildren();
    const options=document.createDocumentFragment();
    for (const i of data.siteRanks?.keys() || marked) {
      const label=data.siteRanks?.has(i)?`规则中心 #${data.siteRanks.get(i)}`:item.资源中心坐标?'资源中心':item.扩张中心?'集中区中心':coords?'查询目标':'规则命中';
      options.append(new Option(`${label} · (${i%data.width}, ${Math.floor(i/data.width)})`,i));
    }
    target.append(options);
    if (player) target.add(new Option('玩家出生点',data.player));
    const addLuxuries = () => {
      for (const [tile,l] of hits) {
        const label=l.world===1?'孤品':'可垄断';
        target.add(new Option(`${label} · ${resourceNames.get(l.id)} ${l.local}/${l.world}`,tile));
      }
    };
    if (!player && !targets.size) addLuxuries();
    for (const id of new Set([...targets,...anchors.keys()])) {
      if (anchors.has(id)) target.add(new Option(names.get(String(id)),anchors.get(id)));
    }
    if (player || targets.size) addLuxuries();
    for (const ai of data.opponents) target.add(new Option(`${ai.civilization} · ${ai.leader}`,ai.tile));
    for (const city of data.cityStates) target.add(new Option(`城邦 · ${city.name}（${city.category}）`,city.tile));
    $('showAI').parentElement.hidden=$('showCity').parentElement.hidden=!player;
    $('showAI').checked=true;
    $('showWater').checked=item.计水上==='1';
    $('showCounted').parentElement.hidden=!+item.起始环 || !(item.资源总数 || item.displayScope);
    $('showCounted').checked=true;
    $('countedText').textContent=`${data.siteRanks?'中心 #'+item.图内排名+' ':''}计入 ${world.counted.size} 格`;
    if(data.siteRanks)target.value=marked.values().next().value;
    else if(item.displayScope==='start')target.value=data.player;
    else if(item.displayScope==='second')target.value=anchors.get(+item.第二奇观编号);
    else if(item.displayScope==='wonder' || (!item.displayScope && item.资源中心==='主奇观'))target.value=anchors.get(+item.主奇观编号);
    const caption=player ? `${item.领袖键==='RANDOM'?'玩家随机 · ':''}${item.文明} · ${item.领袖} · 游戏种子 ${item.游戏种子} · ${item.随机AI} 个 AI · ${item.城邦数} 城邦` : '未计算出生点';
    const focus=item.资源中心坐标||item.目标坐标?[...marked].slice(0,1):data.footprints.get(+item.主奇观编号);
    const near=focus?.length?nearestCity(data,focus):null;
    $('mapMeta').textContent=`${caption} · ${data.width} × ${data.height}` +
      (near?.city?` · 目标距${near.city.name} ${near.gap} 格`:'') + (item.排除奇观?' · 自选奇观池':'') + (item.排除城邦?' · 自选城邦池':'');
    $('mapBody').hidden=false;
    $('viewAtlas').disabled=false;
    if (expand) return atlasUI.open();
    fitMode=true;resizeMap();
    if (target.options.length) locate();
  } catch (err) {
    if (version===revision) {
      $('mapMeta').textContent='地图预览失败，'+err.message;
      $('mapStarts').hidden=true;
      if (base) previewTrials.setup(item,null,base);
      if (expand) {
        window.alert($('mapMeta').textContent);
        if (!dialog.open) clearPreview();
      }
    }
  }
}
