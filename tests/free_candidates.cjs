'use strict';
// 候选试算走纯浏览器路径。用穷举校验跨榜去重、额外门槛、缺值和相同坐标的代表。
const fs=require('node:fs');
const path=require('node:path');
const vm=require('node:vm');
const assert=require('node:assert/strict');
const script=fs.readFileSync(path.join(__dirname,'../web/statistics.js'),'utf8');
const front=vm.runInNewContext(script+'\nstatistics.candidateFront;', {URLSearchParams,location:{search:''}});
const names=[...'甲乙丙丁戊己庚辛'];
const objects=Array.from({length:120},(_,id)=>({
  seq:Math.floor(id/3), tile:id%3, wonder:1, ties:42,
  values:Object.fromEntries([...names.map((k,i)=>[k,(id%47*(2*i+3))%11]),['门槛',id%3]])
}));
objects[2].values.甲=null;
const views=[{kind:'排行榜',rows:objects.slice(40).reverse()}, {kind:'分组榜',rows:objects.slice(0,41)},
  {kind:'前沿',rows:objects.slice(0,9)}, {kind:'命中',rows:[{...objects[4],seq:99999}]}];
for(let n=2;n<=8;n++) {
  const axes=names.slice(0,n).map((k,i)=>[k,i%2===0?1:-1]);
  const result=front(views,axes,[['门槛',1,null]]);
  assert.equal(result.total,120);assert.equal(result.missing,1);assert.equal(result.selected,79);
  const valid=objects.filter(r=>r.values.门槛>=1 && r.values.甲!=null);
  const better=(a,b)=>axes.every(([k,d])=>d*a.values[k]>=d*b.values[k]);
  const correct=new Map();
  for(const r of valid) {
    if(valid.some(q=>better(q,r) && !better(r,q))) continue;
    const point=axes.map(([k])=>r.values[k]).join(',');
    const key=correct.get(point)||{seq:r.seq,tile:r.tile,ties:0};
    key.ties++;correct.set(point,key);
  }
  assert.equal(result.rows.length,correct.size);
  for(const {seq,tile,ties,values} of result.rows) {
    assert.deepEqual({seq,tile,ties},correct.get(axes.map(([k])=>values[k]).join(',')));
  }
}
console.log('浏览器仅候选重排与穷举一致，未将命中分页或原榜同值次数混入样本');
