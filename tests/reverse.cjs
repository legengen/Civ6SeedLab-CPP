'use strict';
// 把批量反查与逐组生成的普通扫描对照，避免用反查自身的排序结果作预期。
const assert = require('node:assert/strict');
const {spawnSync} = require('node:child_process');
const exe = process.argv[2];
function scan(args, status=0) {
  const result = spawnSync(exe,['scan',...args.map(String)],{encoding:'utf8',windowsHide:true,timeout:30000});
  if(result.error) throw result.error;
  assert.equal(result.status,status,result.stderr+'\n'+args.join(' '));
  return result.stdout.replaceAll('\r','').trimEnd().split('\n');
}
const sample = ['--first',923783730,'--count',1,'--temperature',1,'--sea',3,'--wonder',15,'--both',8,'--max-improvements',1];
const spec = ['--resource-list','1,2','--start-list','1,3','--ley-list','0,1','--game',2147483647,'--games',2,
              '--leaders','QIN,PETER','--ai-list','11,9','--minor-list','0,18'];
function record(header,line) {
  const fields = line.split(/,(?=(?:[^"]*"[^"]*")*[^"]*$)/);
  assert.equal(fields.length,header.split(',').length);
  return Object.fromEntries(header.split(',').map((key,i)=>[key,fields[i]]));
}
const naive=[];
for(const res of [1,2]) for(const start of [1,3]) for(const ley of [0,1])
  for(const game of [2147483647,-2147483648]) for(const leader of ['QIN','PETER'])
    for(const ai of [11,9]) for(const minors of [0,18]) {
      const [header,line] = scan([...sample,'--resources',res,'--start',start,'--ley',ley,'--game',game,
        '--leader',leader,'--ai',ai,'--minors',minors]);
      if (line) naive.push({line,...record(header,line)});
    }
assert.ok(naive.length>100);
// 全量 CSV 不按排名丢弃组合，顺序与逐组扫描一致。同一张图跨分段仍保持确定性。
const every=scan([...sample,...spec,'--keep','all','--threads',4]);
assert.match(every[0],/图内组合序号$/);
assert.deepEqual(every.slice(1).map(line=>line.slice(0,line.lastIndexOf(','))),naive.map(r=>r.line));
const chunks=['--seed-list','53,-7,54','--size',3,'--games',259,'--leaders','QIN','--keep','all'];
const streamed=scan([...chunks,'--threads',6]);
assert.deepEqual(streamed,scan([...chunks,'--threads',1]));
assert.ok(streamed.length>3*256);
assert.equal(scan([...sample,'--leader','QIN','--games',100000,'--pre-min-res',6996]).length,1);

for(const [mode,key] of Object.entries({distance:'',monopolies:'可垄断种数',singletons:'孤品种数',goods:'资源总数',luxury:'奢侈数'})) {
  const expected = naive.slice().sort((a,b)=>(key ? b[key]-a[key] : 0) || a.距主奇观-b.距主奇观 ||
    b.可垄断种数-a.可垄断种数 || b.孤品种数-a.孤品种数 || b.资源总数-a.资源总数 || b.奢侈数-a.奢侈数 || b.马数-a.马数);
  const args=[...sample,...spec,'--prefer',mode];
  const [header,...hits]=scan([...args,'--keep',5,'--threads',4]);
  assert.match(header,/图内排名,本图尝试,本图达标,反查完整$/);
  assert.deepEqual(hits,expected.slice(0,5).map((r,i)=>`${r.line},${i+1},128,${naive.length},1`));
  assert.deepEqual(scan([...args,'--keep',5,'--threads',1]),[header,...hits]);
  const byLeader=expected.filter((v,i,arr)=>arr.findIndex(r=>r.领袖键===v.领袖键)===i);
  assert.equal(byLeader.length,2);
  assert.deepEqual(scan([...args,'--keep','leader']).slice(1),byLeader.map((r,i)=>`${r.line},${i+1},128,${naive.length},1`));
}
const honey=['--first',53,'--count',1,'--size',3,'--leader','QIN','--games',1,'--resource-list','1,2,3',
             '--monopoly-resource',53,'--singletons',1,'--max-improvements',0];
assert.match(scan(honey)[1],/蜂蜜 1\/1 孤品 坐城/);
assert.equal(scan([...honey,'--pre-min-res',6996]).length,1);
assert.equal(scan([...sample,...spec,'--pre-lux',6996]).length,1);
assert.equal(scan([...sample,...spec,'--max-distance',0]).length,1);
const pan=['--map','pangaea','--first',-1143593355,'--count',1,'--size',3,'--leader','LAURIER',
           '--ai',6,'--minors',12,'--game',-1143593356,'--wonder',36,'--games',1];
assert.match(scan(pan)[1],/,盘古大陆,.*?,6,12,62,13,.*?,1,1,1,1$/);
// 决斗尺寸编号为零。浮动人数夹在 1 到 3 之间，城邦显式传零时不能套默认数。
const duel=scan(['--first',12345,'--count',1,'--size',0,'--leader','QIN','--games',1,'--ai',3,
                 '--flex','--minors',0,'--keep','all']);
assert.deepEqual(duel.slice(1).map(line=>{
  const row=record(duel[0],line);
  return [row.尺寸,row.随机AI,row.城邦数];
}),[['0','3','0'],['0','2','0'],['0','1','0']]);
const batch=['--first',-7,'--count',8,'--games',3,'--leaders','QIN,RANDOM','--size',3,'--flex','--keep',3];
assert.deepEqual(scan([...batch,'--threads',1]),scan([...batch,'--threads',4]));
// 命中前后的连续淘汰区间不能阻塞后续计算，也不能打乱重复种子的输出。
const sparse=['--seed-list',[923783730,...Array.from({length:36},(_,i)=>i),923783730,-7,923783730].join(','),
  '--games',20,'--leader','QIN','--wonder',15,'--both',8,'--temperature',1,'--sea',3];
const sparseResult=scan([...sparse,'--threads',4]);
assert.deepEqual(sparseResult,scan([...sparse,'--threads',1]));
assert.equal(sparseResult.length,4);
const all=scan(['--first',53,'--count',1,'--size',3,'--games',1,'--leaders','all','--keep','leader']);
assert.equal(all.length,78);
assert.equal(new Set(all.slice(1).map(line=>record(all[0],line).领袖键)).size,77);
for(const extra of [['--games',0],['--games',100001],['--games',1,'--prefer','bad'],['--keep',1],['--games',1,'--keep',11],
  ['--games',1,'--ai-list','0,2'],['--games',1,'--ai-list','2,2'],['--games',1,'--start-list','1,'],
  ['--games',1,'--ley-list','2'],['--games',1,'--minor-list','25'],['--games',1,'--ai-list','2','--flex'],
  ['--games',1,'--leaders','PETER'],['--games',1,'--resource-list','3,4']]) {
  scan(['--count',1,'--leader','QIN',...extra],2);
}
scan(['--count',1,'--games',1,'--wonder',15],2);
scan(['--count',1,'--games',1,'--leaders','QIN,LEADER_QIN'],2);
console.log('128 组独立反查、五种排序、同分次序、回绕、全领袖、预筛和参数校验通过。');
