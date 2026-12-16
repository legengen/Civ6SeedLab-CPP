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
const sample = 392215087;
assert.match(call(['inspect',sample,'--goods','--wonder',15]), /丘陵 8 树林 5 雨林 2 带树丘陵 7\n  资源 13 奢侈 1 马 1/);
const fine = ['scan','--first',sample,'--count',1,'--wonder',15,'--hills',8,'--both',7];
assert.match(call(fine), /392215087,15,百内国家公园/);
assert.equal(call([...fine,'--radius',1,'--min-res',1]).trim().split('\n').length,1);
const sequence = ['scan','--first',-20,'--count',97,'--wonder',45,'--lux',1,'--horses',1,'--resource',42,'--min',1];
const single=call([...sequence,'--threads',1]);
assert.match(single,/\n12,45,.*?,17,7,2,.*?水银×7/);
assert.equal(call([...sequence,'--threads',8]),single);
const dual = [...fine,'--second',12];
assert.match(call(dual),/392215087,15,.*?,12,"\(13,29\)",14,/);
assert.equal(call([...dual,'--max-gap',13]).trim().split('\n').length,1);
for(const args of [['inspect',2147483648],['inspect','0.5'],['inspect',1,'--size',2],['scan','--count',0,'--wonder',15],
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
for(const flags of [[],['--goods']]) {
  const args=['bench','--count',48,'--warmup',1,...flags];
  const a=JSON.parse(call([...args,'--threads',1])),b=JSON.parse(call([...args,'--threads',4]));
  assert.equal(a.count,48);assert.equal(a.checksum,b.checksum);assert.equal(a.wonders,b.wonders);
}
console.log('命令行、中文路径、跨界种子、资源与并发顺序测试通过。');
