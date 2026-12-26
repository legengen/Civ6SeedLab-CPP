'use strict';
// 临时服务始终隔离于用户的自定义任务目录。
delete process.env.SEEDLAB_DATA_DIR;
// 只在测试自己创建的临时目录里运行服务。通过杀掉子进程覆盖断电式退出和 WAL 恢复。
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {spawn,execFileSync}=require('node:child_process');
const {once}=require('node:events');
const {setTimeout:wait}=require('node:timers/promises');
const exe=path.resolve(process.argv[2]);
const cwd=fs.mkdtempSync(path.join(path.dirname(exe),'断点回归-'));
let child,url,exited;
async function start(){
  child=spawn(exe,['serve','--port','auto'],{cwd,windowsHide:true});
  exited=once(child,'exit');
  let log='';child.stderr.on('data',s=>log+=s);
  let output='';
  for await(const chunk of child.stdout){
    output+=chunk;
    url=output.match(/http:\/\/127\.0\.0\.1:\d+\//)?.[0];
    if(url) return;
  }
  throw Error('启动失败 '+log);
}
async function kill(){if(child){child.kill('SIGKILL');await exited;child=null;}}
async function call(route,body,code=200){
  const res=await fetch(url+'api/'+route,body?{method:'POST',body:typeof body==='string'?body:new URLSearchParams(body)}:{});
  const data=await res.text();assert.equal(res.status,code,route+' '+data.slice(0,130));
  return route.includes('download')?data:JSON.parse(data);
}
async function until(prefix='',check=s=>s.finished){
  for(let n=0;n<1500;n++){
    const s=await call(prefix+'status');assert.ok(!s.error,s.error);
    if(check(s)) return s;
    if(s.finished) throw Error('未达到预期进度 '+JSON.stringify(s));
    await wait(12);
  }
  throw Error('等待进度超时');
}
const cli=(...args)=>execFileSync(exe,['scan',...args.map(String)],{cwd,encoding:'utf8',windowsHide:true}).replaceAll('\r','');
async function test(){
  await start();
  const options={size:1,wonder:15,first:2147483600,count:5000,threads:2};
  const first=await call('scan',options,202);
  const id={jobId:first.jobId};
  const running=await until('',s=>s.running && s.checkpoint>0 && s.rowTotal>0);
  await kill();await start();
  const recovered=await call('status');
  assert.equal(recovered.jobId,id.jobId);assert.ok(recovered.canResume && !recovered.running);
  assert.ok(recovered.checkpoint>=running.checkpoint);assert.equal(recovered.safeRows,recovered.rowTotal);
  assert.equal(recovered.nextSeed,(options.first+recovered.checkpoint)|0);
  const prefix=await call('download');
  await call('resume',{...id,revision:0},202);
  await call('stop',{...id,revision:0},409);
  await until('',s=>s.running && s.checkpoint>recovered.checkpoint);
  await call('stop',{...id,revision:1});
  const paused=await until();
  assert.ok(paused.canResume && paused.checkpoint>recovered.checkpoint);
  await call('resume',{...id,append:4294967296},400);
  await call('resume',{...id,append:17},202);
  const final=await until();
  assert.equal(final.completed,5017);assert.equal(final.checkpoint,5017);
  const data=await call('download');assert.ok(data.startsWith(prefix));
  const expected=cli('--first',options.first,'--size',options.size,'--wonder',15,'--threads',4,'--count',5017);
  assert.equal(data,expected);
  assert.equal(final.rowTotal,expected.trimEnd().split('\n').length-1);
  const last=await call(`results?offset=${final.rowTotal-2}&limit=2`);
  assert.deepEqual(last.rows,expected.trimEnd().split('\n').slice(-2));
  await call('rename',{...id,title:'跨界恢复'});
  console.log(`强制退出、暂停、追加及有符号跨界通过，${final.completed} 张，${final.rowTotal} 行与独立 CLI 一致。`);
  const list=await call('scan',{'seed-list':'923783730,2,-9,923783740',wonder:15},202);await until();
  await call('resume',{jobId:list.jobId,append:1},400);
  await call('resume',{...id,append:1},409);
  await call('open',id);assert.equal((await call('status')).title,'跨界恢复');
  await call('delete',{jobId:list.jobId});assert.equal((await call('history')).tasks.length,1);
  assert.equal(await call('download'),expected);
  // 规则工作区在区间延长后仍然能从原文编译，按评分分页与一次性全量结果相同。
  const example=fs.readFileSync(path.join(__dirname,'../examples/帕依提提找图.txt'),'utf8');
  const plan=await call('plan/scan',example,202);await until('plan/');
  await call('plan/resume',{jobId:plan.jobId,append:32},202);await until('plan/');
  const planCSV=await call('plan/download');const best=await call('plan/best');
  assert.deepEqual((await call('plan/best?offset=2&limit=3')).rows,best.rows.slice(2,5));
  const updated=(await call('plan/conditions')).form;
  assert.match(updated,/50\+160/);
  await call('plan/scan',updated,202);await until('plan/');
  assert.equal(await call('plan/download'),planCSV);assert.deepEqual((await call('plan/best')).rows,best.rows);
  // 反查在单张图中途暂停，暂存命中可读，重算后不得重复或遗漏任何一行。
  const rev={'seed-list':'923783730,923783740',targets:'0:0,3:5',size:0,leaders:'QIN',games:1300,keep:'all',threads:1};
  const r=await call('reverse/scan',rev,202);
  await until('reverse/',s=>s.running && s.checkpoint===1 && s.rowTotal>1300);
  await call('reverse/stop',{jobId:r.jobId});
  const partial=await until('reverse/');assert.ok(partial.canResume && partial.rowTotal>0);
  const temp=await call('reverse/download');
  const positions=s=>`reverse/distribution?jobId=${s.jobId}&revision=${s.revision}`;
  const indexed=await call(positions(partial));
  assert.equal(indexed.indexed,partial.rowTotal);
  await kill();await start();
  assert.equal((await call('focus')).kind,'starts');
  assert.equal(await call('reverse/download'),temp);assert.equal(await call('download'),expected);
  assert.deepEqual((await call('plan/best')).rows,best.rows);
  assert.deepEqual(await call(positions(partial)),indexed);
  await call('reverse/resume',{jobId:r.jobId},202);
  const done=await until('reverse/');assert.equal(done.trials,2600);
  await call(positions(partial),null,409);
  const recoveredPoints=await call(positions(done));
  assert.deepEqual(recoveredPoints.layers.map(l=>l.count),[1300,1300]);
  const recoveredCSV=await call('reverse/download');
  assert.match(recoveredCSV,/,0:0,/);
  assert.match(recoveredCSV,/,3:5,/);
  const recoveredRank=(await call('reverse/best')).rows;
  await call('reverse/scan',rev,202);const fresh=await until('reverse/');
  assert.equal(fresh.rowTotal,done.rowTotal);assert.equal(recoveredCSV,await call('reverse/download'));
  assert.deepEqual((await call('reverse/best')).rows,recoveredRank);
  assert.deepEqual((await call(positions(fresh))).points,recoveredPoints.points);
  await call('reverse/delete',{jobId:done.jobId});
  // 多线程下容许未命中地形先完成，但安全断点只确认连续且完整的反查地图。
  const mixed={'seed-list':Array.from({length:90},(_,i)=>i).join(','),wonder:15,leaders:'QIN',games:280,keep:3,threads:4};
  const mix=await call('reverse/scan',mixed,202);
  await until('reverse/',s=>s.running && s.trials>8);
  await call('reverse/stop',{jobId:mix.jobId});
  const part=await until('reverse/');assert.ok(part.canResume && part.checkpoint<=part.completed);
  await call('reverse/resume',{jobId:mix.jobId},202);
  const next=await until('reverse/');assert.equal(next.checkpoint,90);
  const rows=await call('reverse/download');
  await call('reverse/scan',mixed,202);const baseline=await until('reverse/');
  assert.equal(await call('reverse/download'),rows);
  for(const key of ['completed','hits','trials','candidates','scheduled','passed','rowTotal']) assert.equal(next[key],baseline[key],key);
  // 聚类排名应能跨追加和服务重启，保留整个任务的坐标与排序，而非当前页面的局部排名。
  const area={map:'pangaea',first:732907699,count:3,sea:3,temperature:2,start:1,
    'cluster-radius':8,'cluster-singletons':1,threads:2};
  const atlas=await call('scan',area,202);await until();
  const original=(await call('best')).rows;
  assert.equal(original.length,1);
  assert.match(original[0],/^732907700,/);
  await call('resume',{jobId:atlas.jobId,append:3},202);await until();
  const ranking=(await call('best')).rows;
  assert.match(ranking[0],/^732907704,.*?,8,36:51,11,8,3,12,/);
  assert.deepEqual(ranking.slice(1),original);
  await kill();await start();
  assert.equal((await call('status')).prefer,'cluster');
  assert.deepEqual((await call('best')).rows,ranking);
  await call('scan',{...area,count:6},202);await until();
  assert.deepEqual((await call('best')).rows,ranking);
  // 新表单必须从保存的条件恢复计算终点；多线程乱序完成、追加后的全量行与单线程相同。
  const reduced={...options,size:0,threads:6,count:513,report:'auto',from:2,radius:4,water:1,'max-improvements':0};
  const light=await call('scan',reduced,202);await until();
  await kill();await start();
  assert.equal(new URLSearchParams((await call('conditions')).form).get('report'),'auto');
  await call('resume',{jobId:light.jobId,append:49},202);
  const extended=await until();
  assert.equal(extended.checkpoint,562);assert.equal(extended.safeRows,extended.rowTotal);
  assert.doesNotMatch(extended.header,/资源总数|孤品种数/);
  assert.equal(await call('download'),cli('--first',options.first,'--size',0,'--wonder',15,'--threads',1,
    '--count',562,'--report','auto','--from',2,'--radius',4,'--water','--max-improvements',0));
  // 名单和排名与原查询一起持久化，重启后的大陆分布样例必须保留自选池。
  const variant={'seed-list':923783730,temperature:1,sea:3,resources:2,start:1,wonder:15,
    leaders:'T_ROOSEVELT',game:93300004,games:1,prefer:'city-gap','minor-list':'18,17,19,16,20',
    'exclude-wonders':'百慕大三角区','exclude-city-states':'塔鲁加','lock-player':1,keep:'all'};
  await call('reverse/scan',variant,202);const doneVariant=await until('reverse/');
  assert.equal(doneVariant.trials,5);assert.equal(doneVariant.rowTotal,5);
  const snapshot=await call('reverse/download');
  await kill();await start();
  const args=new URLSearchParams((await call('reverse/conditions')).form);
  for(const [k,v] of Object.entries(variant)) assert.equal(args.get(k),String(v));
  assert.equal(await call('reverse/download'),snapshot);
  assert.match((await call('reverse/best')).rows[0],/,11,16,15,38,12,,21,/);
  const point=await call(positions(doneVariant));
  assert.match(point.sample,/,百慕大三角区,塔鲁加,/);assert.deepEqual(point.points,[[15,38,5]]);
  console.log('历史切换、榜单分页、大陆聚类追加、规则方案扩展、部分反查恢复和三个工作区重启对照通过。');
}
test().catch(e=>{console.error(String(e).slice(0,1000),e.stack?.split('\n').slice(-3));process.exitCode=1;}).finally(async()=>{
  await kill();
  const dir=path.join(cwd,'seedlab-results');
  if(fs.existsSync(dir)) {
    for(const name of fs.readdirSync(dir)) if(/^(?:seedlab\.(?:lock|db)(?:-journal|-wal|-shm)?|plan-\d+\.txt)$/.test(name)) fs.unlinkSync(path.join(dir,name));
    fs.rmdirSync(dir);
  }
  fs.rmdirSync(cwd);
});
