'use strict';
// 独立 CLI 单跑为基线。测试服务在临时目录内，既不借用玩家任务也不操作其他进程。
const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path');
const {spawn,execFileSync}=require('node:child_process');
const {once}=require('node:events');
const {setTimeout:wait}=require('node:timers/promises');
const exe=path.resolve(process.argv[2]);
const cwd=fs.mkdtempSync(path.join(path.dirname(exe),'多方案-'));
const encode=params=>new URLSearchParams(params).toString();
const scheme=(name,...groups)=>encode({name,...Object.fromEntries(groups.map((g,i)=>['group'+(i+1),encode(g)]))});
let server,url,exit;
async function start(){
  server=spawn(exe,['serve','--port','auto'],{cwd,windowsHide:true,env:{...process.env,SEEDLAB_DATA_DIR:cwd}});
  exit=once(server,'exit');let log='';
  for await(const chunk of server.stdout){
    log+=chunk;url=log.match(/http:\/\/127\.0\.0\.1:\d+\//)?.[0];if(url)return;
  }
  throw Error('测试服务启动失败 '+log);
}
async function stop(){if(server){server.kill();await exit;server=null;}}
async function call(route,body,code=200){
  const r=await fetch(url+'api/'+route,body?{method:'POST',body:encode(body)}:{});
  const text=await r.text();assert.equal(r.status,code,route+' '+text.slice(0,160));
  return route.startsWith('download')?text:JSON.parse(text);
}
async function until(check=s=>s.finished){
  for(let n=0;n<1200;n++){
    const s=await call('status');assert(!s.error,s.error);if(check(s))return s;
    if(s.finished)throw Error('提前结束：'+JSON.stringify(s));await wait(15);
  }
  throw Error('等待任务超时');
}
const fields=line=>line.split(/,(?=(?:[^"]*"[^"]*")*[^"]*$)/);
function parse(text){
  const [first,...lines]=text.trimEnd().replaceAll('\r','').split('\n');
  const cols=fields(first);assert.equal(new Set(cols).size,cols.length);
  return lines.map(line=>{
    const values=fields(line);assert.equal(values.length,cols.length,line);
    return Object.fromEntries(cols.map((key,i)=>[key,values[i]]));
  });
}
function single(params){
  const args=['scan'];
  for(const [key,v] of Object.entries(params)){args.push('--'+key);if(v!==true)args.push(String(v));}
  return parse(execFileSync(exe,args,{cwd,encoding:'utf8',windowsHide:true,stdio:['ignore','pipe','pipe']}));
}
async function test(){
  await start();
  const map={first:392215087,count:1,threads:1};
  const sample=JSON.parse(fs.readFileSync(path.join(__dirname,'../examples/共享地图三方案.json'),'utf8'));
  const presets=Object.fromEntries(sample.schemes.map((s,i)=>['scheme'+(i+1),scheme(s.name,...s.groups)]));
  await call('schemes/check',{...map,...presets});
  const at={leader:'PETER',wonder:15,hemisphere:'north',checks:'start:1:3:42:ge:3;wonder:1:3:total:ge:13;start:1:10:42:le:6'};
  const local={around:'settle',radius:2,checks:'window:1:1:42:ge:1;window:2:2:lux:ge:2'};
  const named=scheme('森林丘陵',{wonder:15,both:8},{wonder:15,both:7},{wonder:15,both:6});
  const body={...map,scheme1:scheme('开局资源',at),scheme2:named,scheme3:scheme('仅天然',{...at,natural:true}),
    scheme4:scheme('双环',local),scheme5:scheme('南半球',{...at,hemisphere:'south'})};
  await call('schemes/save',{scheme1:named});assert.equal((await call('schemes'))[0].form,named);
  const duel={size:0,scheme1:scheme('决斗开局',{leader:'PETER',ai:3,minors:6})};
  await call('schemes/save',duel);
  assert.equal((await call('schemes')).find(s=>s.name==='决斗开局').form,duel.scheme1);
  await call('schemes/delete',{name:'决斗开局'});
  await call('schemes/save',{...duel,scheme1:scheme('决斗开局',{leader:'PETER',ai:4})},400);
  await call('schemes/check',{...map,...duel,scheme2:scheme('城邦超限',{leader:'PETER',minors:7})},400);
  await call('schemes/check',body);assert.equal((await call('history')).tasks.length,0);
  const job=await call('scan',body,202),s=await until();
  assert.deepEqual(s.schemes.map(x=>x.hits),[1,1,0,1,0]);assert.equal(s.hits,1);assert.equal(s.rowTotal,3);
  const all=parse(await call('download'));
  assert.equal(all[0].命中方案编号,'1|2|4');assert.equal(all[0].马数,'3');assert.match(all[0].附加资源实测,/出生点1–10环马×6/);
  assert.equal(all[1].条件组,'2');assert.equal(all[1].资源总数,'');assert.equal(all[1].游戏种子,'');
  assert.equal(all[2].资源中心坐标,'25:25');assert.match(all[2].附加资源实测,/1–1环马×1 · 同一格2–2环奢侈×3/);
  // 反查仍有自己的工作区，继承条件只读本组开局，不使用总览代表行。
  const replay={'seed-list':String(map.first),...at,games:1,keep:'all'};
  for(const natural of [false,true]){
    await call('reverse/scan',{...replay,natural},202);
    for(let n=0;n<100;n++){
      const status=await call('reverse/status');assert(!status.error,status.error);
      if(!status.running){assert.equal(status.rowTotal,natural?0:1);break;}
      assert(n<99);await wait(20);
    }
  }
  assert.deepEqual(parse(await call('download?scheme=0')),[all[0]]);
  assert.deepEqual(parse(await call('download?scheme=2')),[all[1]]);
  assert.deepEqual((await call('results?scheme=3')).rows,[]);
  await call('download?scheme=6',null,400);
  await call('scan',{'seed-list':'1,2,1',scheme1:named},400);
  for(const bad of [
    {scheme1:scheme('错',{map:'pangaea',wonder:15})},{scheme1:scheme('错',{resources:1,wonder:15})},
    {scheme1:named,scheme2:named},{scheme1:named,scheme3:body.scheme1},{scheme1:scheme('=公式',{wonder:15})},
    {scheme1:scheme('错',{leader:'PETER',games:2})},{scheme1:scheme('错',{checks:'start:1:3:42:ge:1'})},
    {scheme1:scheme('错',{wonder:15,checks:'second:1:3:total:ge:0'})},{scheme1:scheme('错',{wonder:15,checks:'world:0:0:42:le:'})},
    {scheme1:scheme('错',{...local,checks:'window:1:5:42:ge:1'})},{scheme1:scheme('错',{...at,checks:'start:1:3:42:ge:1;'.repeat(17)})}
  ])await call('scan',{...map,...bad},400);
  assert.equal((await call('status')).jobId,job.jobId);
  // 同一方案有多个满足的组时只收录优先组，其他方案不能漏。与独立调用逐列比较。
  const shared={first:2147483580,count:143,size:2,threads:4,map:'lakes',temperature:1,sea:3};
  const sets=[{wonder:15,report:'auto'}, {leader:'PETER',game:93300555,ai:5,minors:9},
    {leader:'QIN',game:93300555,ai:5,minors:9,checks:'start:1:3:total:ge:1'},
    {leader:'PETER',game:93300555,ai:5,minors:9,natural:true,radius:2},
    {leader:'PETER',game:93300556,ai:5,minors:8,flex:true,wonder:19},
    {wonder:45,lux:1,report:'auto'},{'cluster-singletons':1,'cluster-radius':8,report:'auto'},
    {around:'plot',radius:2,'same-resource':3,report:'full'}];
  const params=Object.fromEntries(sets.map((g,i)=>['scheme'+(i+1),scheme('测试'+i,g)]));
  await call('scan',{...shared,...params},202);const full=await until();
  const union=new Set();let count=0;
  for(const [i,g] of sets.entries()){
    const expected=single({...shared,...g}),actual=parse(await call('download?scheme='+(i+1)));
    assert.equal(full.schemes[i].hits,expected.length);assert.equal(actual.length,expected.length);
    count+=actual.length;
    for(const [j,r] of actual.entries()){
      union.add(r.地图种子);
      for(const [key,value] of Object.entries(expected[j]))assert.equal(r[key],value,`方案 ${i} 第 ${j} 行 ${key}`);
    }
  }
  assert.equal(full.hits,union.size);assert.equal(full.rowTotal,count);
  const csv=await call('download');
  await call('scan',{...shared,...params,threads:1},202);await until();assert.equal(await call('download'),csv);
  console.log(`8 方案 ${shared.count} 张，去重后 ${union.size} 张 / ${count} 条，逐列与单跑相同、单线程和四线程 CSV 一致。`);
  const wide={size:1,count:3000,threads:1,first:80,scheme1:scheme('全部',{report:'auto','min-res':1}),scheme2:scheme('全图',{checks:'world:0:0:total:ge:1'})};
  const append=11,total=wide.count+append;
  const running=await call('scan',wide,202),id={jobId:running.jobId};
  await until(s=>s.running && s.checkpoint>0);await call('stop',id);const paused=await until();
  assert(paused.canResume);assert.equal(paused.safeRows,2*paused.checkpoint);
  await stop();await start();assert.equal((await call('status')).checkpoint,paused.checkpoint);
  assert.equal((await call('schemes'))[0].form,named);
  await call('resume',{...id,revision:0,append},202);const done=await until();
  assert.equal(done.hits,total);assert.equal(done.rowTotal,2*total);assert.deepEqual(done.schemes.map(x=>x.hits),[total,total]);
  const tab=(await call('download?scheme=2')).trimEnd().split('\n').slice(1);
  assert.deepEqual(tab.map(line=>+line.split(',')[0]),Array.from({length:total},(_,i)=>80+i));
  assert.deepEqual((await call('results?scheme=2&offset=1031&limit=17')).rows,tab.slice(1031,1048));
  assert.equal(parse(await call('download?scheme=0')).length,total);
  await call('open',{jobId:job.jobId});await call('delete',id);await call('schemes/delete',{name:'森林丘陵'});
  assert.deepEqual(await call('schemes'),[]);assert.deepEqual(parse(await call('download')),all);
  const list={...body,'seed-list':'392215087,923783730,-5'};delete list.first;delete list.count;
  await call('scan',list,202);const end=await until();assert.equal(end.total,3);assert(!end.canAppend);
  console.log('组合命中、附加条件、配座补放、方案库、任务切换、暂停重启续跑与独立分页通过。');
}
test().catch(e=>{console.error(e);process.exitCode=1;}).finally(async()=>{
  await stop();
  for(const name of fs.readdirSync(cwd)) if(/^seedlab\.(?:lock|db)(?:-journal|-wal|-shm)?$/.test(name))
    fs.unlinkSync(path.join(cwd,name));
  fs.rmdirSync(cwd);
});
