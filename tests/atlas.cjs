'use strict';
const assert=require('node:assert/strict');
const LuxuryAtlas=require('../web/atlas-model.js');

module.exports=async function verifyAtlas(request) {
  assert.match(await request('atlas.js'),/class LuxuryAtlas/);
  assert.match(await request('atlas.css'),/#atlasDialog/);
  for (const map of ['lakes','pangaea','highlands','wetlands','inlandsea','tiltedaxis','archipelago']) {
    const data=JSON.parse(await request('api/atlas',{first:12345,count:1,map,size:0}));
    assert.equal(new LuxuryAtlas(data).distance(0,data.width-1),['inlandsea','tiltedaxis'].includes(map)?data.width-1:1);
    verifyExpansion(new LuxuryAtlas(data));
  }
  const samples=[
    [732907704,3,4,3,10,[[13,17,18,19],[14,20,21,31],[12,22]]],
    [732907704,2,3,1,12,[[13,14,15,30],[16,17,18,26],[10,20,31,53]]],
    [840887222,3,3,2,12,[[12,10,30,33],[15,22,27,29],[19,31,49,50]]]
  ];
  for (const [first,temperature,rainfall,start,unique,expected] of samples) {
    const params={first,count:1,'cluster-radius':8,map:'pangaea',temperature,rainfall,sea:3,start};
    const data=JSON.parse(await request('api/atlas',params));
    const a=data.atlas,m=new LuxuryAtlas(data),w=data.width;
    verifyExpansion(m);
    assert.equal(a.rain,rainfall===4?1:3);
    assert.equal(a.singletons,unique);
    assert.ok(!('sites' in a) && !('potential' in a) && !('layouts' in a.expansion));
    assert.equal(a.zones.length,data.tiles.length);
    const sea=a.zones.indexOf(-1), plots=m.regions.flatMap(r=>r.types[0]?.plots.slice(0,1)||[]);
    const grouped=new LuxuryAtlas(data,[sea,...plots]);
    assert.deepEqual(grouped.regions.flatMap(r=>r.positions),plots);
    assert.equal(a.expansion.radius,8);
    if (first===732907704 && temperature===2) {
      assert.deepEqual([a.expansion.center,a.expansion.plots.length],[51*w+36,11]);
    }
    assert.equal(m.distance(0,w-1),1);
    assert.equal(m.distance(0,w*(data.height-1)),data.height-1);
    const ids=group=>group.map(row=>[...row].sort((a,b)=>a-b).join(',')).sort();
    assert.deepEqual(ids(m.regions.filter(r=>r.singletons).map(r=>r.types.filter(t=>t.world===1).map(t=>t.id))),ids(expected));
    for (const region of m.regions) {
      for (const type of region.types) for (const i of type.plots) {
        assert.equal(data.tiles[i][6],type.id);assert.equal(a.zones[i],region.id);
      }
    }
    if(rainfall===4) {
      assert.equal(m.types.get(49).water,24);
      assert.equal(m.types.get(49).world,25);
      assert.equal(m.types.get(49).plots.length,1);
      const g=JSON.parse(await request('api/atlas',{...params,leader:'PETER',game:1,ai:9,minors:18,natural:1}));
      const orig=new LuxuryAtlas(g);
      for(const [i,t] of orig.plots) assert.equal(data.tiles[i][6],t.id);
      assert.equal(g.cities.length,18);
      verifyExpansion(orig);
    }
  }
};
// 独立使用偏移行六邻、全图枚举和 JS 距离，复核 C++ 的陆块、聚类中心与实际半径。
function verifyExpansion(m) {
  const {tiles,width:w,atlas:{expansion:e}}=m.map;
  const label=Array(tiles.length).fill(-1);
  for(let i=0;i<tiles.length;i++) {
    if(label[i]!==-1||tiles[i][0]<2||tiles[i][3]) continue;
    const pending=[i];label[i]=i;
    for(const p of pending) {
      const y=Math.floor(p/w),x=p%w,shift=y%2;
      for(const [dx,dy] of [[-1,0],[1,0],[shift-1,-1],[shift,-1],[shift-1,1],[shift,1]]) {
        if (m.map.wrapX===false && (x+dx<0 || x+dx>=w)) continue;
        const j=(y+dy)*w+(x+dx+w)%w;
        if(label[j]===-1 && tiles[j][0]>=2 && !tiles[j][3]) {label[j]=i;pending.push(j);}
      }
    }
  }
  const pts=[...m.plots.keys()].filter(p=>m.plots.get(p).world===1);
  const centers=[];
  for(let i=0;i<tiles.length;i++) if (tiles[i][8]&16) {
    const near=pts.filter(p=>label[p]===label[i]).map(p=>[m.distance(i,p),p]).sort(([a],[b])=>a-b);
    if(near.length) centers.push({i,ds:near.map(([d])=>d),plots:near.map(([,p])=>p)});
  }
  const valid=centers.map(({i,ds,plots})=>{
    const near=ds.filter(d=>d<=e.radius);
    return {i,r:near.at(-1),sum:near.reduce((a,b)=>a+b,0),plots:plots.slice(0,near.length),total:ds.length};
  }).filter(c=>c.plots.length).sort((a,b)=>b.plots.length-a.plots.length||a.r-b.r||a.sum-b.sum||a.i-b.i);
  if (!valid.length) return assert.deepEqual([e.center,e.plots],[-1,[]]);
  const best=valid[0];
  assert.deepEqual([e.center,e.actual,e.landTotal],[best.i,best.r,best.total]);
  assert.deepEqual(new Set(e.plots),new Set(best.plots));
  assert.equal(e.continents,new Set(best.plots.map(i=>m.zones[i]).filter(x=>x>=0)).size);
}
