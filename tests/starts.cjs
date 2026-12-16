'use strict';
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const {spawnSync} = require('node:child_process');
const root = path.resolve(__dirname, '..');
const core = path.resolve(process.env.SEEDLAB_CORE || path.join(root, '../Civ6SeedLab-Portable/core'));
const exe = process.env.SEEDLAB_STARTS_PROBE || path.join(root, 'build', process.platform==='win32'?'starts_probe.exe':'starts_probe');
const count = Number(process.argv[2] || 16);
if (!Number.isSafeInteger(count) || count<1) throw Error('参数应为每组查询次数');
// 只在测试进程中暴露补偿结束时的随机流以及城邦清格前的图层，不改动参考工程。
let source=fs.readFileSync(path.join(core,'engine.js'),'utf8');
function expose(marker, extra) {
  if (source.split(marker).length!==2) throw Error(`参考版本入口已变化 ${marker}`);
  source=source.replace(marker,extra+'\n'+marker);
}
expose('return {seats,out};','a.trace.lastState=r.s;a.trace.lastCalls=r.calls;');
expose('land.minorStarts=minor.picks;',`land.trace.minorBase=minor.base;
  if (opts.minors) land.trace.minorFlags=startSites(g,land,opts,major.picks,[],post.out).flags;`);
const local={exports:{}};
new Function('module',source)(local);
const E=local.exports;
const {orderedLeaders:ci,duplicates}=require(path.join(core,'leader-pool.json'));
const all=Object.keys(ci);
const resolve=new Function('E','ci','duplicates','all',fs.readFileSync(path.join(core,'resolve.js'),'utf8')+'\nreturn resolve;')(E,ci,duplicates,all);
const cases=[
  [5,3,1,3,2,1,3,1],[5,3,1,3,2,3,3,1],[3,2,2,2,2,2,2,0],
  [4,1,3,1,3,1,1,1],[5,2,1,3,1,3,1,0],[3,1,2,3,1,2,3,0],
  [4,3,3,2,2,1,2,1],[5,1,3,2,3,3,2,0],[3,3,1,1,3,2,1,1]
];
const special=[
  [392215087,93300000,'QIN',13,18],[392215087,0,'PETER_GREAT',9,18],[392215087,93300000,'QIN',13,18],
  [12,93300000,'KUPE',11,18],[12,93300001,'QIN',11,18],
  [-208943786,93300000,'PETER_GREAT',9,18],[-589877881,93300000,'VICTORIA_ALT',9,18],
  [1513322861,93300000,'PETER_GREAT',11,18],[689394851,93300000,'PETER_GREAT',11,18],
  [-1513187169,93300277,'PETER_GREAT',11,18],[0,0,'KUPE',1,0],[-1,-1,'JAYAVARMAN',19,24],
  [2147483647,-2147483648,'KUBLAI_KHAN_CHINA',2,1],[-2147483648,2147483647,'ELEANOR_ENGLAND',17,23]
].map(([map,game,key,ai,minors])=>[map,game,'LEADER_'+key,ai,minors]);
let random=0x8b103f67;
function next() {random^=random<<13;random^=random>>>17;random^=random<<5;return random|0;}
let total=0,oceanCount=0,majorFallback=0,minorFallback=0,unassigned=0,tied=0,observed=new Set();
for (const [caseIndex,cfg] of cases.entries()) {
  const [size,temperature,worldAge,rainfall,sea,resources,start,ley]=cfg;
  const base={script:'Lakes',detail:true,withStarts:false,size,temperature,worldAge,rainfall,sea,resources,start,ley:!!ley,monopolies:true};
  const q=E.generator(base),g=q.geo;
  const entries=special.slice(0,count);
  for (let k=entries.length;k<count;++k) {
    const id=caseIndex*(count-special.length)+k-special.length;
    entries.push([next(),next(),all[id%all.length],1+Math.abs(next())%19,Math.abs(next())%25]);
  }
  for (let offset=0;offset<count;offset+=32) {
    const batch=entries.slice(offset,offset+32);
    const res=spawnSync(exe,[],{input:[cfg,...batch].map(row=>row.join(' ')).join('\n')+'\n',maxBuffer:8<<20});
    if (res.error) throw res.error;
    assert.equal(res.status,0,`探针退出 ${res.status} ${res.stderr}`);
    const data=res.stdout;
    let pos=0;
    const read=()=>{const x=data.readUInt32LE(pos);pos+=4;return x;};
    for (const [seed,game,key,ai,minors] of batch) {
      observed.add(key);
      const label=`配置 ${cfg} 地图 ${seed} 游戏 ${game} ${key} AI ${ai} 城邦 ${minors}`;
      const word=(name,value)=>assert.equal(read(),value>>>0,`${label} ${name}`);
      function layer(name,expected=[],width=4) {
        word(name+' 长度',expected.length);
        for (let i=0;i<expected.length;i++,pos+=width) {
          const value=data.readIntLE(pos,width);
          if (value!==expected[i]) throw Error(`${label} ${name}[${i}] C++=${value} JS=${expected[i]}`);
        }
      }
      const a=q.generate(seed),t=a.trace;
      const {leaders,roster}=resolve(game,key,ai+1);
      const ocean=roster.includes('MAORI') && E.oceanSites(g,a,base).viable;
      const list=ocean?roster.filter(x=>x!=='MAORI'):roster;
      const opts={...base,majors:list.length,roster:list,ocean,minors};
      const valid=E.startSites(g,a,opts);a.sites=valid.sites;
      const major=E.predictStarts(g,a,opts,valid.flags);
      const r=new E.Stream(t.resourceState),pre=E.prepareStarts(g,a,major.picks,r,major.fallback),preparedState=r.s;
      E.assignSeats(g,a,major.picks,list,r,pre.goods);
      E.applyStarts(g,a,opts,major);
      const seats=a.seats.slice();
      if (ocean && seats.length) seats.splice(roster.indexOf('MAORI'),0,a.oceanStarts[0]);
      const player=seats[0],idx=major.picks.indexOf(player);
      let ties=0;
      if (idx>=0 && !major.fallback.includes(player)) {
        const choices=major.regions.find(b=>b.cells.includes(player)).choices;
        const score=choices.find(c=>c.i===player).score;
        ties=choices.filter(c=>c.score===score && a.sites[c.i] && major.picks.slice(0,idx).every(i=>E.hexDistance(c.i,i,g.w)>10)).length;
      }
      layer('领袖名单',leaders.map(l=>all.indexOf(l)));
      layer('天然资源',a.resource,1);
      layer('主文明资格',valid.flags,2);layer('主文明肥力',major.base,2);
      layer('陆地起点',major.picks);layer('主文明回退',major.fallback);
      word('海洋起点',ocean?a.oceanStarts[0]:-1);
      layer('准备后资源',pre.goods,1);word('准备后状态',preparedState);word('分席后状态',r.s);
      layer('完整席位',seats);word('玩家同分数',ties);
      word('补偿后状态',t.lastState);word('补偿累计抽数',t.lastCalls);
      layer('城邦资格',t.minorFlags,2);layer('城邦肥力',t.minorBase,2);
      layer('城邦起点',a.minorStarts);layer('城邦回退',t.minorFallback);layer('最终资源',a.estimatedResource,1);
      if (!total) console.log(`首例 ${label} 坐标 (${player%g.w},${Math.floor(player/g.w)}) 同分 ${ties} 最近百内 ${Math.min(...a.wonders.find(w=>w.id===15).tiles.map(i=>E.hexDistance(i,player,g.w)))} 格`);
      ++total; oceanCount+=Number(ocean);majorFallback+=Number(!!major.fallback.length);minorFallback+=Number(!!t.minorFallback.length);
      unassigned+=Number(!seats.length);tied+=Number(ties>1);
    }
    assert.equal(pos,data.length,'探针返回多余数据');
  }
  console.log(`通过 ${cfg}，已核对 ${total} 次`);
}
console.log(`共 ${total} 次查询，玩家领袖 ${observed.size} 位，海洋 ${oceanCount}，主文明回退 ${majorFallback}，城邦回退 ${minorFallback}，玩家同分 ${tied}，缺席 ${unassigned}。`);
