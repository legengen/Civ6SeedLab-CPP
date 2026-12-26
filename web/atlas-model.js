'use strict';
// 按洲整理产地，不改变全球分母。跨洲奇观允许在两个洲的列表中同时出现。
class LuxuryAtlas {
  constructor(data,positions=[]) {
    this.map=data;
    const {zones,types,regions}=data.atlas;
    this.zones=zones;
    this.types=new Map(types.map(t=>[t.id,t]));
    this.plots=new Map();
    this.regions=regions.map((r,id)=>({...r,id,types:[],wonders:new Map(),positions:[]}));
    // 只分组已去重的玩家出生格；海洋出生没有所属大陆，仍保留在全图列表。
    for (const i of positions) this.regions[zones[i]]?.positions.push(i);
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
  }
  distance(i,j) {
    return LuxuryAtlas.hexDistance(this.map.width,i,j,this.map.wrapX);
  }
  static hexDistance(w,i,j,wrap=true) {
    const a=Math.floor(i/w), b=Math.floor(j/w);
    const u=i%w-(a>>1)-j%w+(b>>1), v=a-b;
    const norm=x=>Math.max(Math.abs(x),Math.abs(v),Math.abs(x+v));
    return wrap ? Math.min(norm(u),norm(u-w),norm(u+w)) : norm(u);
  }
}
if (typeof module!=='undefined') module.exports=LuxuryAtlas;
