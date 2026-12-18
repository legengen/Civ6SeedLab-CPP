'use strict';
const assert=require('node:assert/strict');
const LuxuryLayout=require('../web/atlas-model.js');

module.exports=async function verifyAtlas(request) {
  assert.match(await request('atlas.js'),/class LuxuryLayout/);
  assert.match(await request('atlas.css'),/#atlasDialog/);
  for (const map of ['lakes','pangaea','highlands','wetlands']) {
    const data=JSON.parse(await request('api/atlas',{first:12345,count:1,map,size:0}));
    verifyExpansion(new LuxuryLayout(data));
  }
  // 两个区域都是 6 环 7 孤，但最密集区的 5 城零改良不是全图最优。
  const split=JSON.parse(await request('api/atlas',{first:840887222,count:1,map:'pangaea',temperature:2,sea:3,start:1}));
  verifyExpansion(new LuxuryLayout(split));
  const {bands,regions}=split.atlas.expansion;
  const six=bands.find(b=>b.limit===6);
  const packed=regions[six.ids[0]], best=regions[six.winners[9]];
  assert.deepEqual([packed.center,packed.plots.length,packed.layouts[9].cities.length],[39*split.width+59,7,4]);
  assert.deepEqual([best.center,best.plots.length,best.layouts[9].cities.length],[39*split.width+54,7,5]);
  assert.ok(!six.uncertain.includes(9) && !packed.layouts[9].capped);
  const samples=[
    [732907704,3,4,3,10,14,[41,46],[[13,17,18,19],[14,20,21,31],[12,22]]],
    [732907704,2,3,1,12,16,[35,56],[[13,14,15,30],[16,17,18,26],[10,20,31,53]]],
    [840887222,3,3,2,12,15,[51,41],[[12,10,30,33],[15,22,27,29],[19,31,49,50]]]
  ];
  for (const [first,temperature,rainfall,start,unique,total,[x,y],expected] of samples) {
    const params={first,count:1,'cluster-radius':8,map:'pangaea',temperature,rainfall,sea:3,start};
    const data=JSON.parse(await request('api/atlas',params));
    const a=data.atlas,m=new LuxuryLayout(data),w=data.width;
    verifyExpansion(m);
    assert.equal(a.rain,rainfall===4?1:3);
    assert.deepEqual([a.singletons,a.potential],[unique,total]);
    assert.equal(a.zones.length,data.tiles.length);
    assert.equal(a.expansion.radius,8);
    if (first===732907704 && temperature===2) {
      const a8=a.expansion.regions[a.expansion.bands.find(b=>b.limit===8).ids[0]];
      assert.deepEqual([a8.center,a8.plots.length],[51*w+36,11]);
      const build=a8.layouts[11];
      assert.deepEqual([build.cap,build.budget,build.cities.filter(i=>a8.plots.includes(i)).length,build.work.length,build.capped],
        [5,2,5,2,false]);
    }
    assert.equal(m.distance(0,w-1),1);
    assert.equal(m.distance(0,w*(data.height-1)),data.height-1);
    const ids=group=>group.map(row=>[...row].sort((a,b)=>a-b).join(',')).sort();
    assert.deepEqual(ids(m.regions.filter(r=>r.singletons).map(r=>r.types.filter(t=>t.world===1).map(t=>t.id))),ids(expected));
    for(const [i,plots] of m.sites) {
      assert.ok(data.tiles[i][8]&16);
      assert.equal(new Set(plots).size,plots.length);
      for(const p of plots) assert.ok(m.distance(i,p)<=3 && m.plots.has(p));
    }
    const firstSite=m.best()[0];
    assert.equal(firstSite.i,y*w+x);
    assert.deepEqual([firstSite.s.count,firstSite.s.singles,firstSite.s.work,firstSite.s.pressed],[4,4,3,1]);
    assert.ok(new Set([...firstSite.s.plots].map(p=>a.zones[p])).size>1);
    const region=m.regions.find(r=>r.name===(first===840887222?'穆大陆':'喀拉哈里'));
    assert.equal(region.potential,total-unique);
    const n=region.potential;
    assert.equal(m.oneEach(region,0).capped,true);
    const trial=m.oneEach(region);
    assert.equal(trial.centers.length,2*n);
    const take=m.evaluate(trial.centers);
    for (const t of m.localTargets(region)) {
      const p=take.byType.get(t.id);
      assert.deepEqual([p.hit,p.direct,p.cost],[true,2,1]);
    }
    function compatible(centers) {
      centers.forEach((i,k)=>assert.ok(centers.slice(k+1).every(j=>m.distance(i,j)>=4)));
    }
    compatible(trial.centers);
    for(const save of [false,true]) {
      m.centers=[];m.extend(save);compatible(m.centers);
      const layout=m.evaluate(m.centers);
      assert.equal(layout.count,total);
      assert.equal(layout.singles,unique);
      assert.deepEqual(m.evaluate([...m.centers,...m.centers]),layout);
    }
    if(rainfall===4) {
      assert.equal(m.types.get(49).water,24);
      assert.equal(m.types.get(49).world,25);
      assert.equal(m.types.get(49).plots.length,1);
      const g=JSON.parse(await request('api/atlas',{...params,leader:'PETER',game:1,ai:9,minors:18,natural:1}));
      const orig=new LuxuryLayout(g);
      for(const [i,t] of orig.plots) assert.equal(data.tiles[i][6],t.id);
      assert.equal(g.cities.length,18);
      verifyExpansion(orig);
    }
  }
};
// 独立使用偏移行六邻、全图枚举和 JS 距离，复核 C++ 的陆块、最佳半径与组合证据。
function verifyExpansion(m) {
  const {tiles,width:w,atlas:{expansion:e}}=m.map;
  const label=Array(tiles.length).fill(-1);
  for(let i=0;i<tiles.length;i++) {
    if(label[i]!==-1||tiles[i][0]<2||tiles[i][3]) continue;
    const pending=[i];label[i]=i;
    for(const p of pending) {
      const y=Math.floor(p/w),x=p%w,shift=y%2;
      for(const [dx,dy] of [[-1,0],[1,0],[shift-1,-1],[shift,-1],[shift-1,1],[shift,1]]) {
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
  assert.equal(e.largest,Math.max(0,...pts.map(i=>pts.filter(j=>label[i]===label[j]).length)));
  // 逐个窗口穷举直坐子集，不依赖 C++ 的超集剪枝或备选展示顺序。
  const memo=new Map([['',0]]);
  function maxDirect(sites) {
    const key=sites.join();
    if(!memo.has(key)) {
      const [i,...tail]=sites;
      memo.set(key,Math.max(maxDirect(tail),1+maxDirect(tail.filter(j=>m.distance(i,j)>=4))));
    }
    return memo.get(key);
  }
  for(const {limit,ids,winners,uncertain} of e.bands) {
    let winner=null, direct=0;
    for(const {i,ds,plots} of centers) {
      const near=ds.filter(d=>d<=limit);
      if(!near.length) continue;
      const sum=near.reduce((a,b)=>a+b,0),r=near.at(-1),count=near.length;
      const sites=plots.slice(0,count).filter(i=>tiles[i][8]&16).sort((a,b)=>a-b);
      direct=Math.max(direct,maxDirect(sites));
      if(!winner || count>winner.count || count===winner.count && (r<winner.r || r===winner.r && sum<winner.sum))
        winner={i,r,sum,count};
    }
    if(!winner) {assert.deepEqual([ids,winners,uncertain],[[],[],[]]);continue;}
    const a=e.regions[ids[0]];
    assert.deepEqual([a.center,a.plots.length,a.radius],[winner.i,winner.count,winner.r]);
    assert.ok(ids.length<=3 && new Set(ids).size===ids.length);
    assert.equal(winners.length,15);
    assert.ok(uncertain.every(k=>Number.isInteger(k) && k>=0 && k<winners.length));
    for(const [k,id] of winners.entries()) {
      const best=e.regions[id], t=best.layouts[k];
      assert.deepEqual([t.cap,t.budget],[[1,2,3,5,8][Math.floor(k/3)],k%3]);
      assert.deepEqual(new Set(best.plots),new Set(pts.filter(p=>label[p]===label[best.center]&&m.distance(p,best.center)<=limit)));
      const score=area=>{
        const layout=area.layouts[k], n=layout.cities.filter(i=>area.plots.includes(i)).length;
        return [n+layout.work.length,n];
      };
      const [hits,pressed]=score(best);
      for(const other of ids) {
        const [h,p]=score(e.regions[other]);
        assert.ok(hits>h || hits===h && pressed>=p);
      }
      assert.ok(pressed<=direct);
      if(!t.budget && !uncertain.includes(k)) assert.equal(hits,Math.min(t.cap,direct));
    }
  }
  for(let k=1;k<=e.largest;k++) {
    const r=Math.min(...centers.map(c=>c.ds[k-1]??Infinity));
    const disk=e.curve.map(i=>e.regions[i]).find(c=>c.plots.length>=k);
    assert.equal(disk?.radius??Infinity,r);
  }
  for(const a of e.regions) {
    const isLocal=p=>label[p]===label[a.center];
    assert.equal(a.landTotal,pts.filter(isLocal).length);
    assert.ok(tiles[a.center][8]&16);
    assert.deepEqual(new Set(a.plots),new Set(pts.filter(p=>isLocal(p)&&m.distance(p,a.center)<=a.radius)));
    assert.equal(a.layouts.length,15);
    const previous=[0,0,0];
    for(const t of a.layouts) {
      assert.ok(t.cities.length<=t.cap && t.work.length<=t.budget);
      t.cities.forEach((i,j)=>{
        assert.ok(m.sites.has(i) && isLocal(i));
        assert.ok(t.cities.slice(j+1).every(p=>m.distance(i,p)>=4));
      });
      assert.equal(new Set(t.work).size,t.work.length);
      assert.ok(t.work.every(p=>a.plots.includes(p)&&!t.cities.includes(p)&&t.cities.some(i=>m.distance(p,i)<=3)));
      const actual=t.work.length+t.cities.filter(i=>a.plots.includes(i)).length;
      assert.ok(actual>=previous[t.budget] && (!t.budget || actual>=previous[t.budget-1]));
      previous[t.budget]=actual;
      if(t.cap<=2 && !t.capped) {
        // 独立穷举 0～2 城。候选只需覆盖至少一个目标。
        const sites=[...m.sites].filter(([i,ps])=>isLocal(i)&&ps.some(p=>a.plots.includes(p)))
          .map(([i,ps])=>[i,ps.filter(p=>a.plots.includes(p)),+a.plots.includes(i)]);
        let best=0;
        for(const [i,s,d] of sites) {
          best=Math.max(best,Math.min(s.length,d+t.budget));
          if(t.cap===2) for(const [j,u,f] of sites) if(j>i && m.distance(i,j)>=4)
            best=Math.max(best,Math.min(new Set([...s,...u]).size,d+f+t.budget));
        }
        assert.equal(actual,best);
      }
    }
  }
}
