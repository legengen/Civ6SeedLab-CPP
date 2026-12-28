'use strict';
// 通过真实的本机服务验证选择策略、实际后端、暂停跨后端接续及 CSV 一致性。
const assert = require('node:assert/strict');
const fs = require('node:fs'), path = require('node:path'), os = require('node:os');
const {spawn,spawnSync} = require('node:child_process');
const {once} = require('node:events');
const {setTimeout: wait} = require('node:timers/promises');
const exe = path.resolve(process.argv[2]), gpu = ['cuda','metal'].includes(process.argv[3]);
const tmp = fs.mkdtempSync(path.join(os.tmpdir(),'seedlab-compute-'));
// 子进程共享本次测试的隔离目录，不读取或替换用户的编译缓存。
process.env.SEEDLAB_CUDA_CACHE_DIR=tmp;
const encode = params => new URLSearchParams(params).toString();
let child, exit, url;
async function start(binary=exe,visible=gpu) {
  const env = {...process.env,SEEDLAB_DATA_DIR:tmp};
  if(!visible){env.CUDA_VISIBLE_DEVICES='-1';env.SEEDLAB_DISABLE_METAL='1';}
  child=spawn(binary,['serve','--port','auto'],{cwd:tmp,windowsHide:true,env,stdio:['ignore','pipe','inherit']});
  exit=once(child,'exit');
  let log='';
  for await(const chunk of child.stdout){
    log+=chunk; url=log.match(/http:\/\/127\.0\.0\.1:\d+\//)?.[0];
    if(url)return;
  }
  throw Error('服务未启动：'+log);
}
async function stop(){if(child){child.kill();await exit;child=null;}}
async function api(route,params,expected=200) {
  const r=await fetch(url+'api/'+route,params?{method:'POST',body:encode(params)}:{});
  const text=await r.text();
  assert.equal(r.status,expected,route+' '+text.slice(0,200));
  return route.startsWith('download')?text:JSON.parse(text);
}
async function until(check=s=>s.finished) {
  for(let i=0;i<1800;++i){
    const s=await api('status');
    assert(!s.error,s.error);
    if(check(s))return s;
    assert(!s.finished,'任务提前结束'); await wait(20);
  }
  throw Error('超时');
}
const manual={first:190000,count:769,threads:4,wonder:45,leader:'TOMYRIS',game:93300000,
  ai:11,minors:18,'max-distance':6,around:'start',horses:10,radius:10};
async function run(mode,params,expected) {
  await api('scan?backend='+mode,params,202);
  const s=await until();
  assert.equal(s.backend,expected,s.backendDetail);
  assert.equal(s.backendRequested,mode);
  assert.equal(s.total,s.checkpoint);assert.equal(s.safeRows,s.rowTotal);
  return s;
}
async function compare(params,mode='gpu') {
  const cpu=await run('cpu',params,'cpu');assert(cpu.hits>0);
  const rows=await api('download');
  const best=cpu.prefer==='cluster'?(await api('best')).rows:[];
  const gpu=await run(mode,params,'gpu');
  for(const key of ['hits','rowTotal','schemes','checkpoint','nextSeed']) assert.deepEqual(gpu[key],cpu[key],key);
  assert.equal(await api('download'),rows);
  if(cpu.prefer==='cluster')assert.deepEqual((await api('best')).rows,best);
}
// CLI 的强制 GPU 不允许静默回退；常规扫描仍默认 CPU。
function checkCli(){
  const scan=(backend,settings=manual)=>spawnSync(exe,['scan','--backend',backend,
    ...Object.entries(settings).flatMap(([k,v])=>['--'+k,String(v)])],{cwd:tmp,windowsHide:true});
  assert.notEqual(scan('unknown').status,0);
  if(!gpu)return;
  const cpu=scan('cpu'),mixed=scan('gpu');
  assert.equal(cpu.status,0,cpu.stderr.toString());
  assert.equal(mixed.status,0,mixed.stderr.toString());
  assert.match(mixed.stderr.toString(),/CUDA: |Metal: /);
  assert.deepEqual(mixed.stdout,cpu.stdout);
  if(process.argv[3]==='cuda'){
    assert.match(mixed.stderr.toString(),/CUDA cache: compile/);
    const cached=scan('gpu');
    assert.match(cached.stderr.toString(),/CUDA cache: disk/);
    assert.deepEqual(cached.stdout,cpu.stdout);
    const dir=path.join(tmp,'Civ6SeedLab','CUDA');
    const files=fs.readdirSync(dir);assert.equal(files.length,1);
    const file=path.join(dir,files[0]), data=fs.readFileSync(file);
    data[data.length-1]^=1;fs.writeFileSync(file,data);
    const repair=scan('gpu');
    assert.match(repair.stderr.toString(),/CUDA cache: compile/);
    assert.deepEqual(repair.stdout,cpu.stdout);
  }
  const standard={first:-100,count:207,size:3,map:'pangaea',threads:4,wonder:15};
  const other=scan('gpu',standard);
  assert.equal(other.status,0,other.stderr.toString());
  assert.deepEqual(other.stdout,scan('cpu',standard).stdout);
  assert.notEqual(scan('gpu',{'seed-list':'3,4',wonder:15}).status,0);
}
async function test() {
  checkCli();
  await start();
  const info=await api('compute');assert.equal(info.available,gpu,info.reason);
  await api('scan?backend=unknown',manual,400);
  const small=await run('auto',{...manual,count:1},'cpu');
  if(gpu)assert.match(small.backendDetail,/不足/);
  else assert.equal(small.backendDetail,info.reason);
  assert.match((await run('gpu',{'seed-list':'3,5',wonder:15},'cpu')).backendDetail,/连续/);
  if(!gpu){
    const s=await run('gpu',manual,'cpu');assert(s.hits>0);assert(s.backendDetail);
    const rows=await api('download');
    await run('cpu',manual,'cpu');assert.equal(await api('download'),rows);
    return;
  }
  assert(info.device);
  await compare(manual);
  const warm=await api('compute');assert(warm.autoMin<info.autoMin);
  await compare({first:2147483500,count:warm.autoMin+1,threads:8,temperature:1,age:3,sea:3,rainfall:4,
    resources:1,ley:0,'exclude-wonders':15,wonder:45,checks:'wonder:1:3:lux:ge:1:land:final'},'auto');
  // 巨大千湖和巨大盘古共用编译结果，但不应提前预热其他尺寸或开放东西边界。
  assert.equal(Object.keys(warm.maps).length,17);
  assert.equal(warm.maps.pangaea.autoMin[5],warm.autoMin);
  assert.equal(warm.maps.pangaea.autoMin[3],info.maps.pangaea.autoMin[3]);
  assert.equal(warm.maps.inlandsea.autoMin[5],info.maps.inlandsea.autoMin[5]);
  assert(warm.maps.pangaea.cpuLand && !warm.maps.archipelago.cpuLand);
  const cold=await run('auto',{count:warm.autoMin+1,size:3,map:'pangaea',wonder:15},'cpu');
  assert.equal(cold.autoMin,info.maps.pangaea.autoMin[3]);
  await compare({first:-123,count:413,threads:4,map:'pangaea',size:3,wonder:15});
  await compare({first:-61,count:229,threads:4,map:'inlandsea',size:3,wonder:15});
  const ready=await api('compute');
  assert.equal(ready.maps.tiltedaxis.autoMin[3],warm.autoMin);
  assert.equal(ready.maps.shuffle.autoMin[3],warm.autoMin);
  const scheme=(name,group)=>encode({name,group1:encode(group)});
  await compare({first:-25,count:612,threads:6,map:'shuffle',size:3,scheme1:scheme('地形',{wonder:15}),
    scheme2:scheme('开局',{leader:'QIN',game:93300000,wonder:15})});
  await compare({first:500,count:131,threads:4,'cluster-singletons':1,'cluster-radius':8});
  // 只给一个 CPU 消费者以保证可以在中间暂停。改为 CPU 续算后再用 GPU 追加不满一槽的尾批。
  const pause={...manual,count:3073,threads:1};
  await api('scan?backend=gpu',pause,202);
  let s=await until(s=>s.checkpoint>0);assert.equal(s.backend,'gpu');
  await api('stop',{jobId:s.jobId,revision:s.revision});
  s=await until();assert(s.canResume && s.checkpoint>0 && s.checkpoint<pause.count);
  await api('resume?backend=cpu',{jobId:s.jobId,revision:s.revision},202);
  s=await until();assert.equal(s.backend,'cpu');assert.equal(s.checkpoint,pause.count);
  await api('resume?backend=gpu',{jobId:s.jobId,revision:s.revision,append:31},202);
  s=await until();assert.equal(s.backend,'gpu');assert.equal(s.checkpoint,pause.count+31);
  const rows=await api('download'); await stop();
  // 模拟把任务库带到不可用的设备，历史记录仍可看、原请求可安全退回 CPU。
  if(process.argv[3]==='metal'){
    await start(exe,false);
    assert.equal((await api('status')).backend,'gpu');
    const fallback=await run('gpu',{...pause,count:pause.count+31,threads:6},'cpu');
    assert.match(fallback.backendDetail,/Metal/);assert.equal(await api('download'),rows);
    return;
  }
  const copy=path.join(tmp,'seedlab.exe');fs.copyFileSync(exe,copy);
  await start(copy);
  assert.match((await api('compute')).reason,/NVRTC/);
  assert.equal((await api('status')).backend,'gpu');
  const fallback=await run('gpu',{...pause,count:pause.count+31,threads:6},'cpu');
  assert.match(fallback.backendDetail,/NVRTC/);assert.equal(await api('download'),rows);
}
test().finally(async()=>{
  await stop();
  if(path.dirname(tmp)===path.resolve(os.tmpdir()) && path.basename(tmp).startsWith('seedlab-compute-'))
    fs.rmSync(tmp,{recursive:true,force:true,maxRetries:5});
}).catch(e=>{console.error(e);process.exitCode=1;});
