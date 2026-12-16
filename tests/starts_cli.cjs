'use strict';
const assert = require('node:assert/strict');
const {spawnSync} = require('node:child_process');
const path = require('node:path');
const root = path.resolve(__dirname, '..');
const core = path.resolve(process.env.SEEDLAB_CORE || path.join(root, '../Civ6SeedLab-Portable/core'));
const exe = process.env.SEEDLAB_EXE || path.join(root, 'build', process.platform==='win32'?'seedlab.exe':'seedlab');
// 直接调用便携版的批量查询入口，检查最终选中的 AI 数和玩家资源。只读取其模块。
const {worker} = require(path.resolve(core, '../build.cjs'));
const {createSearch,E} = new Function('self',worker+'\nreturn {createSearch,E};')({});
const base={script:'Lakes',game:93300000,key:'LEADER_QIN',size:5,ai:13,minors:18,temperature:3,
  worldAge:1,rainfall:3,start:3,resources:1,sea:2,wMode:'all',pairMax:0,nearRadius:10,nearCount:0,
  hills:0,forest:0,both:0,rMode:'all',water:false,natural:false,flex:false};
const cases=[
  [392215087,8,{},[{id:15,max:2},{id:12,max:15}],2],
  [392215087,12,{ai:11,flex:true},[{id:15,max:10}],0],
  [-16,32,{key:'LEADER_PETER_GREAT',game:-1,resources:3,ai:9,natural:true},[],1],
  [-589877881,12,{key:'LEADER_VICTORIA_ALT',ai:9,resources:3,flex:true},[{id:45,max:40}],1],
  [0,16,{key:'LEADER_JAYAVARMAN',size:3,ai:7,minors:12,start:1,water:true,temperature:2},[],0],
  [2147483640,16,{key:'LEADER_QIN_ALT',size:4,ai:9,minors:0,start:2,game:-2147483648,resources:2},[],0]
];
let total=0,hits=0;
for (const [first,count,config,wRules,horses] of cases) {
  const rRules=horses?[{type:'42',min:horses,at:0,from:1,to:3,max:null}]:[];
  const c={...base,...config,wRules,rRules};
  const args=['scan','--first',first,'--count',count,'--threads',4,'--leader',c.key,'--game',c.game,'--ai',c.ai,
    '--minors',c.minors,'--size',c.size,'--start',c.start,'--temperature',c.temperature,'--resources',c.resources,'--horses',horses];
  if (wRules.length) args.push('--wonder',wRules[0].id,'--max-distance',wRules[0].max);
  if (wRules[1]) args.push('--second',wRules[1].id,'--second-distance',wRules[1].max);
  for (const flag of ['water','natural','flex']) if (c[flag]) args.push('--'+flag);
  const result=spawnSync(exe,args.map(String),{encoding:'utf8'});
  if (result.error) throw result.error;
  assert.equal(result.status,0,result.stderr);
  const [fields,...rows]=result.stdout.trim().split(/\r?\n/).map(line=>line.replace(/"[^"]*"/g,'').split(','));
  const search=createSearch(c);
  let matched=0;
  for (let k=0;k<count;++k) {
    const seed=(first+k)|0, ref=search(seed);
    ++total;
    if (!ref) continue;
    const row=rows[matched++];
    assert.equal(row?.length,fields.length,`种子 ${seed} 缺少结果或列错位`);
    const expected={地图种子:seed,游戏种子:ref.game,领袖键:ref.key,随机AI:ref.ai,城邦数:ref.minorCount,
      出生X:ref.origin%E.sizes[c.size][0],出生Y:Math.floor(ref.origin/E.sizes[c.size][0]),
      资源总数:ref.count,奢侈数:ref.lux,马数:ref.horse,玩家回退:+ref.fallback,海洋席位:+ref.ocean};
    if (wRules.length) Object.assign(expected,{距主奇观:ref.dist,主奇观距最近城邦:ref.minor??'',带树丘陵:ref.both});
    if (wRules[1]) expected.距第二奇观=ref.other;
    for (const [key,value] of Object.entries(expected)) assert.equal(row[fields.indexOf(key)],String(value),`种子 ${seed} 的 ${key}`);
  }
  assert.equal(matched,rows.length,'多余的批量结果');
  assert.ok(matched>0,'用例没有覆盖任何命中项');
  hits+=matched;
}
console.log(`与便携版批量入口对照通过，共 ${cases.length} 组 ${total} 次查询，命中 ${hits} 次。`);
