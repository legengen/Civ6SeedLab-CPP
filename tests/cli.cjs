'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const {spawnSync} = require('node:child_process');
const path = require('node:path');
const exe = process.argv[2] || path.join(__dirname,'../build',process.platform==='win32'?'seedlab.exe':'seedlab');
function call(args, code=0) {
  const p = spawnSync(exe,args.map(String),{encoding:'utf8',timeout:30000});
  if(p.error) throw p.error;
  assert.equal(p.status,code,`${args.join(' ')}\n${p.stderr}`);
  return p.stdout.replaceAll('\r\n','\n');
}
assert.match(call(['--version']),/^v\d+\.\d+\.\d+\s*$/);
call(['serve','--port','auto','--discovery-port','1'],2);
const entries=call(['list']).split('地图尺寸')[0].trim().split('\n').slice(1);
assert.equal(entries.length,17);
assert.ok(entries.includes('sevenseas 七大汪洋') && entries.includes('terra 特拉'));
assert.equal(call(['inspect',12345,'--map','群岛']),call(['inspect',12345,'--map','archipelago']));
const overlap=['--map','tiltedaxis','--size',4,'--age',3,'--rainfall',4,'--start',2,'--leader','PETER','--game',93300555];
assert.equal(call(['scan','--first',-1037254099,'--count',1,...overlap]).trim().split('\n').length,1);
const sample = 392215087;
const regionScan=['scan','--map','pangaea','--first',732907704,'--count',1,'--sea',3];
const threeRegions=['--continent-singletons',4,'--min-continents',3];
const cluster=['--temperature',2,'--start',1,'--cluster-singletons',7,'--cluster-radius',6];
const clustered=call([...regionScan,...cluster,...threeRegions]);
assert.match(clustered,/,聚类半径,扩张中心,区域孤品数,实际半径,覆盖大陆数,同陆块孤品数,区域孤品明细/);
assert.match(clustered,/,6,40:46,7,6,2,12,棉花\(40，43\)/);
assert.equal(call([...regionScan,...cluster.slice(0,4),'--cluster-singletons',8,'--cluster-radius',6]).trim().split('\n').length,1);
assert.match(call([...regionScan,...cluster.slice(0,4),'--cluster-singletons',12]),/,10,38:50,12,10,3,12,/);
for(const args of [['--cluster-radius',10],['--cluster-singletons',0],['--cluster-singletons',29],
  ['--cluster-singletons',1,'--cluster-radius',129],['--cluster-singletons',1,'--leader','PETER']])
  call([...regionScan,...args],2);
const wet=call([...regionScan,'--temperature',2,'--start',1,...threeRegions]);
assert.match(wet,/,达标大陆数,大陆孤品分布/);
assert.match(wet,/,3,阿瓦隆尼亚 4孤 · 西伯利亚 4孤 · 哈萨克大陆 4孤/);
assert.equal(call([...regionScan,'--rainfall',4,...threeRegions]).trim().split('\n').length,1);
assert.match(call([...regionScan,'--rainfall',4,'--continent-singletons',4]),/,2,阿瓦隆尼亚 4孤 · 西伯利亚 4孤 · 哈萨克大陆 2孤/);
for(const invalid of [['--min-continents',2],['--rainfall',5],['--leader','PETER'],['--continent-singletons',0]])
  call([...regionScan,...(invalid[0]==='--min-continents'||invalid[0]==='--continent-singletons'?[]:threeRegions),...invalid],2);
for(const [size,grid,ai,minors] of [[0,'44×26',1,3],[1,'60×38',3,6],[2,'74×46',5,9]]) {
  for(const map of ['lakes','pangaea','highlands','wetlands']) {
    const info=call(['inspect',12345,'--map',map,'--size',size,'--leader','RANDOM']);
    assert.ok(info.includes(grid));
    assert.ok(info.includes(`随机 AI ${ai}  城邦 ${minors}/${minors}`));
  }
}
const randomPlayer = ['scan','--first',61402896,'--count',1,'--size',3,'--temperature',2,'--age',2,
  '--rainfall',2,'--ley',0,'--game',71256203,'--leader'];
assert.match(call([...randomPlayer,'RANDOM']), /,71256203,RANDOM,高棉,阇耶跋摩七世,7,12,28,21,/);
assert.match(call(['inspect',sample,'--goods','--wonder',15]), /丘陵 8 树林 5 雨林 2 带树丘陵 7\n  资源 13 奢侈 1 马 1/);
const pangaea = ['scan','--first',-1143593355,'--count',1,'--map','pangaea','--size',3,'--wonder',36,
  '--leader','LAURIER','--ai',6,'--minors',12,'--game',-1143593356];
const hit = call(pangaea);
assert.match(hit,/海平面,地图类型/);
assert.match(hit,/-1143593355,36,巧克力山,.*?,盘古大陆,.*?,6,12,62,13,/);
assert.match(call(['inspect',11,'--map','盘古大陆','--size',4,'--age',2,'--sea',3]),/盘古大陆 96×60.*\n海陆生成 3 次/);
call(['inspect',1,'--map','unknown'],2);
const batchPangaea=['scan','--map','Pangaea','--count',24,'--wonder',15];
assert.equal(call([...batchPangaea,'--threads',3]),call([...batchPangaea,'--threads',1]));
// 固定样本覆盖出生点、全图和主奇观三个查询入口。
const honey=['scan','--size',3,'--resources',1,'--first',53,'--count',1,'--leader','QIN',
  '--singletons',1,'--max-improvements',0];
assert.match(call(honey),/蜂蜜 1\/1 孤品 坐城 \(73，40\)/);
const misses=args=>assert.equal(call(args).trimEnd().split('\n').length,1,args.join(' '));
// 天然层达不到 10 马，不能在开局补放之前提前淘汰。地形一环和资源环数互不影响。
const paititi=['scan','--first',750,'--count',1,'--wonder',45];
const tomyris=['--leader','TOMYRIS','--game',93300000];
const tenHorses=['--radius',10,'--horses',10];
misses([...paititi,...tenHorses]);
const goldenStart=[...paititi,...tomyris,'--around','wonder'];
assert.match(call([...goldenStart,...tenHorses,'--max-distance',1]),/,1,10,103,22,11,.*马×9 马\*×2 .*93300000,LEADER_TOMYRIS,.*70,43,1,,7,/);
misses([...goldenStart,...tenHorses,'--natural']);
assert.match(call([...goldenStart,'--radius',1]),/,1,1,6,1,1,.*主奇观,0/);
assert.match(call([...paititi,...tomyris,'--radius',1]),/,1,1,3,0,1,.*出生点,0/);
const local=['scan','--first',750,'--count',1,'--around','settle','--report','auto'];
assert.match(call([...local,'--same-resource',7]),/,1,3,16,3,2,牛×7 .*可坐城格,88:47,牛,7,/);
misses([...local,'--same-resource',8]);
const plotScan=['scan','--first',750,'--count',1,'--around','plot'];
assert.match(call([...plotScan,'--same-resource',4,'--radius',1]),/,1,1,4,0,0,铝×4,任意地块,20:31,铝,4/);
assert.match(call([...plotScan,...tomyris,'--same-resource',8]),/,任意地块,0,48:38,可可豆,8/);
const nearPlayer=['scan','--first',750,'--count',1,...tomyris,'--games',1];
assert.match(call([...nearPlayer,'--same-resource',3]),/,出生点,0,鹿,3,/);
misses([...nearPlayer,'--same-resource',4]);
const whole=['scan','--first',750,'--count',1,'--report','auto'];
assert.match(call([...whole,'--same-resource',104]),/,石头,104,2/);
misses([...whole,'--same-resource',105]);
const windowBatch=['scan','--first',750,'--count',10,'--around','settle','--same-resource',6];
assert.equal(call([...windowBatch,'--threads',1]),call([...windowBatch,'--threads',4]));
for (const extra of [['--radius',5],['--same-resource',0],['--cluster-singletons',1],['--continent-singletons',1],
  ['--games',2,'--leaders','QIN'],['--center-plot','1:2']]) call([...plotScan,...extra],2);
misses([...honey,'--monopoly-resource',13]);
misses([...honey,'--radius',2]);
const globalScan=['scan','--size',3,'--resources',1,'--count',32,'--singletons',1];
// 同一张图只填任一普通资源条件即可，编号 0 是香蕉。全图不设环数。
const worldGoods=['scan','--size',3,'--resources',1,'--first',1,'--count',1,'--report','auto'];
const totals=call([...worldGoods,'--min-res',666]);
assert.match(totals,/,0,0,666,179,33,香蕉×23 /);
assert.doesNotMatch(totals,/孤品种数|垄断明细/);
misses([...worldGoods,'--min-res',667]);
for (const filter of [['--resource',0,'--min',23],['--lux',179],['--horses',33]])
  assert.equal(call([...worldGoods,...filter]),totals);
for (const invalid of [['--min-res',0],['--water'],['--max-improvements',2],['--min-res',1,'--radius',3]])
  call([...worldGoods,...invalid],2);
const globalRows=call([...globalScan,'--threads',1]);
assert.match(globalRows,/熏香 1\/1 孤品 坐城 \(68，41\)/);
assert.equal(globalRows,call([...globalScan,'--threads',4]));
const two=['scan','--size',3,'--resources',1,'--first',1,'--count',1,'--singletons',1,'--monopolies',2];
assert.match(call([...two,'--max-improvements',1]),/,1,2,熏香 1\/1 孤品 坐城 .*银 2\/2 坐城\+改良1/);
misses([...two,'--max-improvements',0]);
assert.match(call([...two,'--max-improvements','any']),/,any,,1,2/);
assert.match(call(['inspect',1,'--size',3,'--resources',1,'--goods']),/全图孤品 1 种，可垄断 2 种/);
const coffee=['scan','--first',129,'--count',1,'--map','pangaea','--size',3,'--resources',1,'--wonder',15];
assert.match(call([...coffee,'--monopoly-resource',12,'--max-improvements',1]),/咖啡 2\/3 坐城\+改良1/);
misses([...coffee,'--monopolies',1,'--max-improvements',0]);
misses([...coffee,'--singletons',1]);
const silver=['scan','--first',149,'--count',1,'--map','pangaea','--size',3,'--resources',1,'--wonder',15,'--monopolies',1];
assert.match(call(silver),/银 3\/5 坐城\+改良2/);
misses([...silver,'--max-improvements',1]);
for (const invalid of [['--monopoly-resource',42],['--monopolies',29],['--max-improvements',-1],
  ['--monopoly-resource',53,'--singletons',2],['--max-improvements','bad']]) call([...coffee,...invalid],2);
call([...globalScan,'--from',2],2);
const fine = ['scan','--first',sample,'--count',1,'--wonder',15,'--hills',8,'--both',7];
assert.equal(call([...fine,'--map','lakes']),call(fine));
assert.match(call(fine), /392215087,15,百内国家公园/);
// 旧命令维持原表头；自动模式保留预览设置，但不把未计算的明细写成 0。
for (const limit of ['any',0,2]) {
  const settings=[...fine,'--from',2,'--radius',4,'--water','--max-improvements',limit];
  const legacy=call(settings);
  assert.equal(call([...settings,'--report','full']),legacy);
  const terrain=call([...settings,'--report','auto','--singletons',0,'--monopolies',0]);
  assert.doesNotMatch(terrain,/资源总数|孤品种数/);
  assert.match(terrain,new RegExp(`千湖,3,3,1,1,2,4,${limit}\\n$`));
  const onlyGoods=call([...settings,'--report','auto','--goods']);
  assert.match(onlyGoods,/资源总数/);assert.doesNotMatch(onlyGoods,/孤品种数/);
}
assert.equal(call([...coffee,'--report','auto','--monopoly-resource',12]),call([...coffee,'--monopoly-resource',12]));
assert.equal(call([...regionScan,...cluster,...threeRegions,'--report','auto']),clustered);
assert.equal(call([...globalScan,'--threads',4,'--report','auto']),globalRows);
const mixedGoods=[...fine,'--report','auto','--resource',18,'--min-res',13,'--lux',1,'--horses',1];
assert.match(call(mixedGoods),/13,1,1,香蕉×1/);
misses([...fine,'--report','auto','--min-res',14,'--lux',1]);
misses([...fine,'--report','auto','--resource',18,'--min',2]);
call([...fine,'--report','bad'],2);
call([...honey,'--report','auto'],2);
assert.equal(call([...fine,'--radius',1,'--min-res',1]).trim().split('\n').length,1);
const sequence = ['scan','--first',-20,'--count',97,'--wonder',45,'--lux',1,'--horses',1,'--resource',42,'--min',1];
const single=call([...sequence,'--threads',1]);
assert.match(single,/\n12,45,.*?,17,7,2,.*?水银×7/);
assert.equal(call([...sequence,'--threads',8]),single);
const dual = [...fine,'--second',12];
assert.match(call(dual),/392215087,15,.*?,12,"\(13,29\)",14,/);
assert.equal(call([...dual,'--max-gap',13]).trim().split('\n').length,1);
for(const args of [['inspect',2147483648],['inspect','0.5'],['inspect',1,'--size',-1],['inspect',1,'--size',6],['scan','--count',0,'--wonder',15],
  [...fine,'--threads',0],[...fine,'--second',15],[...fine,'--max-gap',9],[...fine,'--min',1],[...fine,'--resource',36],
  [...fine,'--from',4,'--radius',3],['scan','--wonder',34,'--count',1],['scan','--count',1]])call(args,2);
const dir=fs.mkdtempSync(path.join(path.dirname(path.resolve(exe)),'清单测试-'));
const seeds=path.join(dir,'输入种子.txt'), output=path.join(dir,'结果.csv');
try {
  fs.writeFileSync(seeds,'\ufeff12\r\n-1 392215087\n12\n');
  const list=['scan','--wonder',45,'--seeds',seeds];
  const result=call(list);
  assert.equal(result.split('\n').filter(x=>x.startsWith('12,45,')).length,2);
  call([...list,'--csv',output]);
  assert.equal(fs.readFileSync(output,'utf8'),'\ufeff'+result);
  call([...list,'--csv',output],2);
  call([...list,'--first',3],2);
  fs.writeFileSync(seeds,Array.from({length:16},(_,i)=>(2147483642+i)|0).join('\n'));
  assert.equal(call(list),call(['scan','--first',2147483642,'--count',16,'--wonder',45]));
  fs.writeFileSync(seeds,'1\n-2147483649');call(list,2);
} finally {
  for(const name of [seeds,output])if(fs.existsSync(name))fs.unlinkSync(name);
  fs.rmdirSync(dir);
}
for(const flags of [[],['--goods'],['--leader','彼得','--game',-1]]) {
  const args=['bench','--count',48,'--warmup',1,...flags];
  const a=JSON.parse(call([...args,'--threads',1])),b=JSON.parse(call([...args,'--threads',4]));
  assert.equal(a.count,48);assert.equal(a.checksum,b.checksum);assert.equal(a.wonders,b.wonders);
}

const opening=['--leader','老秦','--game',93300000,'--ai',13,'--minors',18,'--resources',1];
const profile=call(['inspect',sample,...opening]);
assert.match(profile,/玩家预测出生 \(21,43\)  同分候选 2/);
assert.match(profile,/出生点资源 8 奢侈 2 马 2.*马\*×1 铁\*×1/);
assert.match(profile,/百内国家公园 .*距玩家 2 格  距最近城邦 7 格/);
assert.match(call(['inspect',sample,...opening,'--natural']),/出生点资源 6 奢侈 2 马 1/);
const pair=[...dual,...opening,'--max-distance',2,'--second-distance',15,'--min-city-gap',7,'--horses',2];
assert.match(call(pair),/,93300000,LEADER_QIN,中国,秦始皇（天命者）,13,18,21,43,2,15,7,0,2,0,出生点,0/);
for (const extra of [['--max-distance',1],['--second-distance',14],['--min-city-gap',8],['--natural','--horses',2],['--around','wonder','--radius',1,'--min-res',1]])
  assert.equal(call([...dual,...opening,...extra]).trim().split('\n').length,1);
assert.match(call([...fine,'--leader','QIN','--resources',1,'--ai',11,'--max-distance',2,'--flex']),/,13,18,21,43,2,,7,/);
const startsOnly=['scan','--first',sample,'--count',32,...opening];
const rows=call([...startsOnly,'--threads',1]);
assert.equal(rows,call([...startsOnly,'--threads',8]));
const [fields,firstRow]=rows.trim().split('\n').map(row=>row.split(','));
assert.equal(firstRow.length,fields.length);
assert.equal(firstRow[fields.indexOf('出生X')],'21');
assert.equal(firstRow[fields.indexOf('距主奇观')],'');
assert.match(call(['inspect',0,'--leader','彼得','--size',3,'--minors',0,'--game',-2147483648]),/游戏种子 -2147483648 .*随机 AI 7  城邦 0\/0/);
for (const args of [['--leader','无效'],['--game',1],['--flex'],['--around','start'],['--max-distance',2],['--leader','QIN','--game',2147483648],['--leader','QIN','--minors',25],['--leader','QIN','--ai',0],['--leader','QIN','--second-distance',2],['--leader','QIN','--around','bad']]) call([...fine,...args],2);
for (const args of [['--around','wonder'],['--max-distance',2],['--hills',1],['--second',15]]) call([...startsOnly,...args],2);
console.log('命令行、中文路径、跨界种子、出生点筛选、资源与并发顺序测试通过。');
