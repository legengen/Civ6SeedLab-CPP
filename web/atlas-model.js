'use strict';
// 引擎给出按世界份数计算的门槛、陆地产地和城址覆盖表。布局只是地图上的静态假设。
class LuxuryLayout {
  constructor(data) {
    this.map=data;
    const {zones,types,regions,sites}=data.atlas;
    this.zones=zones;
    this.types=new Map(types.map(t=>[t.id,t]));
    this.sites=new Map(sites.map(([i,...plots])=>[i,plots]));
    this.plots=new Map();
    this.regions=regions.map((r,id)=>({...r,id,types:[],wonders:new Map()}));
    this.regions.forEach(r=>{
      for (const type of types) {
        const plots=type.plots.filter(i=>zones[i]===r.id);
        if (plots.length) r.types.push({...type,plots});
      }
      r.types.sort((a,b)=>a.world-b.world || a.id-b.id);
    });
    data.tiles.forEach((tile,i)=>{
      const r=this.regions[zones[i]];
      if (r && tile[5]) r.wonders.set(tile[5],i);
    });
    for (const t of types) for (const i of t.plots) this.plots.set(i,t);
    this.centers=[];
    // 只给出预警，不把开局单位当作已经建城，也不拿它们硬筛地图。
    this.rivals=[...data.opponents.map(a=>[a.tile,a.civilization]),...[...data.cities].map(i=>[i,'城邦'])].filter(([i])=>i>=0);
  }
  distance(i,j) {
    const w=this.map.width, a=Math.floor(i/w), b=Math.floor(j/w);
    const u=i%w-(a>>1)-j%w+(b>>1), v=a-b;
    const norm=x=>Math.max(Math.abs(x),Math.abs(v),Math.abs(x+v));
    return Math.min(norm(u),norm(u-w),norm(u+w));
  }
  conflict(i) {return this.centers.find(j=>this.distance(i,j)<4);}
  warning(i) {return this.rivals.find(([j])=>this.distance(i,j)<4)?.[1];}
  // 不把相交的三环或一座城市覆盖的多个品种分别当成可直接坐城。
  evaluate(centers) {
    const plots=new Set(), byType=new Map();
    for (const i of centers) for (const p of this.sites.get(i)||[]) plots.add(p);
    for (const p of plots) {
      const type=this.plots.get(p);
      if (!byType.has(type.id)) byType.set(type.id,{type,plots:[],direct:0});
      const part=byType.get(type.id);
      part.plots.push(p);
      if (centers.includes(p)) part.direct++;
    }
    let count=0, singles=0, work=0, pressed=0, excess=0;
    for (const part of byType.values()) {
      const {need,world}=part.type;
      part.cost=Math.max(0,need-part.direct);
      part.lack=Math.max(0,need-part.plots.length);
      part.hit=!part.lack && part.cost<=2;
      if (part.hit) {
        count++;work+=part.cost;pressed+=Math.min(need,part.direct);
        if (world===1) singles++;
      } else if (!part.lack) excess++;
    }
    return {count,singles,work,pressed,excess,plots,byType};
  }
  static compare(a,b) {
    for (let i=0;i<a.rank.length;i++) if (a.rank[i]!==b.rank[i]) return b.rank[i]-a.rank[i];
    return a.i-b.i;
  }
  // 城址按中心所属大陆过滤，但三环允许跨洲。效果相同的近邻只保留一个代表。
  best(zone=-1) {
    const unique=new Map();
    for (const [i,plots] of this.sites) {
      if (zone>=0 && this.zones[i]!==zone) continue;
      const s=this.evaluate([i]), direct=Number(this.plots.has(i)), fresh=this.map.tiles[i][8]&1;
      const rank=[s.count,s.singles,-s.work,direct,plots.length,s.byType.size,fresh,-plots.reduce((n,p)=>n+this.distance(i,p),0)];
      const site={i,s,rank}, key=plots.join(',')+':'+(direct?i:'');
      if (!unique.has(key) || LuxuryLayout.compare(site,unique.get(key))<0) unique.set(key,site);
    }
    return [...unique.values()].sort(LuxuryLayout.compare);
  }
  // 单洲专项：每种非孤品直坐 K−1 份，余下一份须在这些城的三环里。只接受有具体地块作证的方案。
  localTargets(region) {
    return region.types.filter(t=>t.need>=2 && t.need<=3 && t.plots.length>=t.need);
  }
  oneEach(region,limit=40000) {
    const targets=this.localTargets(region), centers=[];
    // 每种至多五份，按可选组合最少的品种优先。不枚举无关城址，也不以出生位置剪枝。
    const groups=targets.map(t=>{
      const plots=t.plots.filter(i=>this.sites.has(i));
      return t.need===2 ? plots.map(i=>[i]) : plots.flatMap((i,k)=>plots.slice(k+1)
        .filter(j=>this.distance(i,j)>=4).map(j=>[i,j]));
    }).sort((a,b)=>a.length-b.length);
    let steps=0;
    const visit=k=>{
      if (k===groups.length) {
        const covered=new Set(centers.flatMap(i=>this.sites.get(i)));
        return targets.every(t=>t.plots.some(p=>!centers.includes(p) && covered.has(p)));
      }
      for (const choice of groups[k]) {
        if (++steps>limit) return false;
        if (choice.some(i=>centers.some(j=>this.distance(i,j)<4))) continue;
        centers.push(...choice);
        if (visit(k+1)) return true;
        centers.length-=choice.length;
      }
      return false;
    };
    const found=groups.length && visit(0);
    return {centers:found?centers:[],capped:steps>limit};
  }
  // 只补充当前布局。每轮重算新覆盖和直坐收益；城市空间受限时可能不是最优解。
  extend(saveWork=false) {
    const targets=new Set();
    for (const t of this.types.values()) {
      if (t.need<=3 && t.plots.length>=t.need && (t.need<3 || t.plots.some(i=>this.sites.has(i))))
        for (const i of t.plots) targets.add(i);
    }
    const pool=[...this.sites].filter(([,plots])=>plots.some(i=>targets.has(i)));
    for (;;) {
      const old=this.evaluate(this.centers);
      let best;
      for (const [i,plots] of pool) {
        if (this.conflict(i)!==undefined) continue;
        let gained=0, direct=0, hits=0, singles=0;
        const delta=new Map();
        for (const p of plots) {
          if (!targets.has(p) || (old.plots.has(p) && p!==i)) continue;
          const t=this.plots.get(p), prev=old.byType.get(t.id);
          if (prev?.hit && (!saveWork || !prev.cost)) continue;
          if (!delta.has(t)) delta.set(t,{extra:0,city:0});
          const d=delta.get(t);
          d.extra+=Number(!old.plots.has(p));d.city+=Number(p===i);
        }
        for (const [t,d] of delta) {
          const prev=old.byType.get(t.id), lack=prev?.lack??t.need, cost=prev?.cost??t.need;
          const hit=!prev?.hit && d.extra>=lack && cost-d.city<=2;
          hits+=Number(hit);singles+=Number(hit && t.world===1);
          gained+=Math.min(d.extra,lack);direct+=Math.min(d.city,cost);
        }
        if (!gained && !direct) continue;
        const rank=saveWork ? [direct,hits,singles,gained] : [hits,singles,gained,direct];
        rank.push(this.map.tiles[i][8]&1);
        const site={i,rank};
        if (!best || LuxuryLayout.compare(site,best)<0) best=site;
      }
      if (!best) break;
      this.centers.push(best.i);
    }
  }
}
if (typeof module!=='undefined') module.exports=LuxuryLayout;
