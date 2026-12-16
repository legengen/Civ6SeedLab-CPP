'use strict';
const fs = require('node:fs');
const path = require('node:path');
const os = require('node:os');
const {spawnSync} = require('node:child_process');
const {performance} = require('node:perf_hooks');
const root = path.resolve(__dirname, '..');
const core = path.resolve(process.env.SEEDLAB_CORE || path.join(root, '../Civ6SeedLab-Portable/core'));
const executable = process.env.SEEDLAB_EXE || path.join(root, 'build', process.platform === 'win32' ? 'seedlab.exe' : 'seedlab');
const count = Number(process.argv[2] || 320), rounds = Number(process.argv[3] || 3);
const warmup = 32, first = 392215087;
const threads = [...new Set([1, Math.min(8, os.availableParallelism()), Math.min(16, os.availableParallelism())])];
if (![count,rounds].every(x=>Number.isSafeInteger(x)&&x>0)) throw Error('参数应为正整数张数和轮数');
const js = fs.readFileSync(path.join(core,'fast-engine.js'),'utf8');
// 两端都止于资源放置完成，跳过与此次计时无关的出生候选枚举。
const marker = 'resources(g,land,r,opts);';
if (js.split(marker).length!==2) throw Error('资源阶段位置有变化，请检查基准终点');
const local = {exports:{}};
new Function('module',js.replace(marker,marker+'return land;'))(local);
const config = {script:'Lakes',detail:true,size:5,temperature:3,worldAge:1,rainfall:3,sea:2,resources:3,start:3,ley:true};
const result = {cpu:os.cpus()[0].model, node:process.version, config, count, first, warmup, rounds, results:[]};
for (const goods of [false,true]) {
  const generator=local.exports.generator({...config,stopAtWonders:!goods,withResources:goods,withStarts:false});
  const entries = [];
  for (let trial=0;trial<rounds;trial++) {
    for (let k=0;k<warmup;k++) generator.generate(-1-k);
    let checksum=0, wonders=0;
    const t=performance.now();
    for(let i=0;i<count;i++) {
      const map=generator.generate((first+i)|0);
      checksum=(checksum+map.trace.state)>>>0;
      wonders+=map.wonders.length;
    }
    const rate=count*1000/(performance.now()-t);
    const rates={'JS':rate};
    for(const thread of threads) {
      const args=['bench','--first',first,'--count',count,'--threads',thread,'--warmup',warmup];
      if(goods)args.push('--goods');
      const p=spawnSync(executable,args.map(String),{encoding:'utf8'});
      if(p.error || p.status!==0)throw p.error || Error(p.stderr);
      const run=JSON.parse(p.stdout);
      if(run.count!==count || run.checksum!==checksum || run.wonders!==wonders)throw Error('本轮地图摘要不同，停止速度比较');
      rates[`CPP${thread}`]=run.rate;
    }
    entries.push({checksum,wonders,rates});
    console.error(`${goods?'含天然资源':'至自然奇观'} 第 ${trial+1} 轮`,rates);
  }
  const median={};
  for(const key of Object.keys(entries[0].rates)){
    const values=entries.map(x=>x.rates[key]).sort((x,y)=>x-y);
    median[key]=(values[(rounds-1)>>1]+values[rounds>>1])/2;
  }
  result.results.push({goods,entries,median});
}
console.log(JSON.stringify(result,null,2));
