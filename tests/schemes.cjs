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
  // 直接跑网页的转换函数，既覆盖未访问的其它方案，又验证再次加载不会重复叠加门槛。
  const source=fs.readFileSync(path.join(__dirname,'../web/requirements.js'),'utf8');
  const normalize=require('node:vm').runInNewContext(source+'\nrequirements.normalize');
  const old={leader:'PETER',water:'on',natural:'1',from:'2',radius:'5','min-res':10,lux:4,horses:2,
    'same-resource':3,resource:'0',min:2,checks:'world:0:0:lux:le:200;start:1:1:42:eq:1:land:final'};
  const upgraded=normalize(old);
  assert.equal(upgraded.checks,['total:ge:10','lux:ge:4','42:ge:2','same:ge:3','0:ge:2']
    .map(x=>`start:2:5:${x}:all:natural`).concat('world:0:0:lux:le:200:all:natural','start:1:1:42:eq:1:land:final').join(';'));
  assert.equal(old.horses,2);assert(!('horses' in upgraded));assert.deepEqual(normalize(upgraded),upgraded);
  assert.equal(normalize({lux:2}).checks,'world:0:0:lux:ge:2:land:final');
  assert.equal(normalize({wonder:15,lux:2},true).checks,'start:1:3:lux:ge:2:land:final');
  assert.equal(normalize({around:'settle',resource:42}).checks,'window:1:3:42:ge:1:land:final');
  const oldRare={around:'wonder',wonder:15,water:'on',from:'2',radius:'4',singletons:1,monopolies:1,
    'monopoly-resource':'12','max-improvements':'0'};
  const rowsRare=normalize(oldRare);
  assert.equal(rowsRare.checks,'wonder:2:4:singletons:ge:1:all:final:12;wonder:2:4:monopolies:ge:1:all:final:12:0');
  assert.deepEqual(normalize(rowsRare),rowsRare);assert(!('monopoly-resource' in rowsRare));
  assert.equal(normalize({'monopoly-resource':12}).checks,'world:0:0:monopolies:ge:1:land:final:12:2');
  assert.equal(normalize({'max-improvements':0,'report-luxury':12},true).checks,undefined);
  assert.equal(normalize({around:'plot'}).checks,'window:1:3:total:ge:0:land:final');
  // 种数而非份数，同范围的多行共用全图分母，但各自指定可坐城抵扣后的改良上限。
  const sparse={first:1,count:1,size:3,resources:1,threads:1};
  const scarce=['world:0:0:singletons:eq:1:land:final','world:0:0:monopolies:eq:1:land:final:any:0',
    'world:0:0:monopolies:ge:2:land:final:any:1','world:0:0:monopolies:eq:12:land:final:any:any',
    'world:0:0:monopolies:le:0:land:final:26:0'].join(';');
  const [area]=single({...sparse,report:'auto',checks:scarce,'cluster-singletons':1,'continent-singletons':1});
  assert.match(area.条件实测,/孤品×1种（陆地；熏香）.*可垄断×1种（陆地，仅坐城；熏香）.*可垄断×2种（陆地，每种改良≤1处；熏香、银）.*可垄断：银×0种/);
  assert.equal(area.达标大陆数,'1');assert.equal(area.区域孤品数,'1');
  assert.equal(single({...sparse,checks:scarce.replace(':26:0',':26:1')}).length,0);
  const coast=['world:0:0:monopolies:eq:3:water:final:any:any','world:0:0:monopolies:eq:0:water:final:any:0',
    'world:0:0:monopolies:eq:4:all:final','world:0:0:monopolies:eq:0:land:final:32:any'].join(';');
  assert.match(single({...map,report:'auto',checks:coast})[0].条件实测,/鲸鱼、琥珀、海龟.*水域，仅坐城.*可垄断：鲸鱼×0种/);
  const coffee={...sparse,map:'pangaea',first:129,wonder:15,report:'auto'};
  const near='wonder:1:3:monopolies:eq:1:land:final:12:1';
  assert.match(single({...coffee,checks:near})[0].条件实测,/主奇观 1–3 环 可垄断：咖啡×1种/);
  assert.equal(single({...coffee,checks:near.slice(0,-1)+'0'}).length,0);
  const honey={...sparse,first:53,leader:'QIN',checks:'start:1:3:singletons:eq:1:land:final:53;'+
    'start:1:3:monopolies:ge:1:land:final:53:0;start:1:2:singletons:le:0:land:natural:any;world:0:0:singletons:eq:6:all:final'};
  const [normal]=single(honey),[again]=single({...honey,games:1,'report-luxury':13});
  assert.match(normal.条件实测,/孤品：蜂蜜×1种.*可垄断：蜂蜜×1种.*仅坐城.*孤品×0种.*仅天然.*全图 孤品×6种/);
  assert.equal(again.孤品种数,'0');assert.equal(normal.条件实测,again.条件实测);
  // 最多资源的城址有 13 份，但三环含孤品的城址最多 11 份，不能跨两个中心拼出命中。
  const atTile={...sparse,around:'settle',report:'auto'},inside='window:1:3:singletons:eq:1:land:final;window:1:3:monopolies:eq:1:land:final:any:0';
  assert.equal(single({...atTile,checks:inside})[0].资源中心坐标,'67:38');
  const many='window:1:3:total:ge:12:land:final';
  assert.equal(single({...atTile,checks:many}).length,1);assert.equal(single({...atTile,checks:inside+';'+many}).length,0);
  for(const bad of ['singletons:ge:29:land:final','singletons:ge:1','singletons:eq:1:land:final:any:0',
    'monopolies:eq:2:land:final:12:2','monopolies:ge:1:land:final:42','monopolies:ge:1:land:final:any:-1',
    'monopolies:ge:1:land:final:any:6997','lux:ge:1:land:final:any','singletons:eq:1:land:final:'])
    await call('schemes/check',{...map,scheme1:scheme('错误指标',{checks:'world:0:0:'+bad})},400);
  // 从旧参数生成列表应保留命中集合，自动计算、逐格搜索与开局三条路径分别比较。
  for(const opt of [{singletons:1,monopolies:2,report:'auto','max-improvements':1},
    {around:'plot',singletons:1,monopolies:1,'max-improvements':0,report:'auto'},
    {leader:'QIN',monopolies:1,'max-improvements':'any',radius:6}]) {
    const original={...sparse,count:64,...opt},baseline=single(original).map(r=>r.地图种子);
    assert(baseline.length);assert.deepEqual(single(normalize(original)).map(r=>r.地图种子),baseline);
  }
  // 同一位置的天然与开局马数不同，且逐条统计口径不随结果明细变化。
  const checks=['start:1:3:42:eq:2:land:natural','start:1:3:42:eq:3:land:final',
    'start:1:10:42:le:6:land:final','wonder:1:3:total:eq:13:land:final'];
  const opening={...map,wonder:15,leader:'PETER'};
  // 主奇观一环的旧快捷条件与任意环地形使用同一口径，林丘包含雨林丘陵。
  const rim=normalize({...map,wonder:15,report:'auto',hills:8,forest:7,both:7});
  assert.equal(rim.checks,'wonder:1:1:hills:ge:8:land:final;wonder:1:1:trees:ge:7:land:final;wonder:1:1:wood-hills:ge:7:land:final');
  const [land]=single(rim);
  assert.match(land.条件实测,/丘陵×8格 .*森林或雨林×7格 .*林丘×7格/);
  assert(!('资源总数' in land));
  assert.equal(single({...rim,checks:rim.checks.replace('wood-hills:ge:7','wood-hills:ge:8')}).length,0);
  // 双格奇观：一环和仅第二环互斥，合并统计时不能把两格重叠部分算两次。
  const rings=['1:1:land:eq:8','2:2:land:eq:14','1:2:land:eq:22','2:2:wood-hills:eq:2','1:2:wood-hills:eq:9'];
  assert.equal(single({...rim,checks:rings.map(r=>`wonder:${r}:land:final`).join(';')}).length,1);
  const mixed=[rim.checks,'wonder:1:1:woods-hills:eq:5:land:final','wonder:1:1:rain-hills:eq:2:land:final',
    'second:1:1:wood-hills:eq:1:land:final','world:0:0:wood-hills:eq:323:land:final',
    'start:1:3:wood-hills:eq:1:land:final','start:1:3:42:eq:3:land:final'].join(';');
  const [joined]=single({...opening,second:37,checks:mixed});
  assert.match(joined.条件实测,/第二奇观 1–1 环 林丘×1格 .*出生点 1–3 环 林丘×1格 .* 马×3/);
  const [landReplay]=single({...opening,second:37,checks:mixed,games:1,keep:'all'});
  assert.equal(landReplay.条件实测,joined.条件实测);
  assert.equal(single({...opening,second:37,checks:mixed.replace('start:1:3:wood-hills:eq:1','start:1:3:wood-hills:eq:2')}).length,0);
  const [spot]=single({...map,around:'settle',checks:'window:1:1:wood-hills:ge:3:land:final;window:1:3:42:ge:1:land:final'});
  assert.match(spot.条件实测,/同一格 1–1 环 林丘×[3-6]格 .* 马×[1-9]/);
  const [woods]=single({first:923783730,count:1,wonder:15,temperature:1,sea:3,report:'auto',checks:'wonder:1:1:grass-woods-hills:eq:8:land:final'});
  assert.match(woods.条件实测,/草原森林丘陵×8格/);
  for(const suffix of ['water:final','land:natural','all:final'])
    await call('schemes/check',{...map,scheme1:scheme('地形',{checks:'world:0:0:hills:ge:1:'+suffix})},400);
  const unified=single({...opening,checks:checks.join(';')})[0];
  assert.match(unified.条件实测,/马×2（陆地，仅天然） · 出生点 1–3 环 马×3（陆地，含补放）/);
  const most=single({...opening,checks:'start:1:3:same:eq:3:land:final'})[0];
  assert.match(most.条件实测,/同种最多：马×3/);
  const different=single({...opening,around:'wonder',radius:1,water:true,natural:true,checks:checks.join(';')})[0];
  assert.equal(different.条件实测,unified.条件实测);
  assert.equal(single({...opening,checks:checks.join(';').replace('eq:2','eq:3')}).length,0);
  const reversed=single({...opening,checks:[...checks].reverse().join(';')})[0];
  assert.deepEqual({...reversed,条件实测:reversed.条件实测.split(' · ').reverse().join(' · ')},unified);
  const world=['total:eq:1269:land','total:eq:234:water','total:eq:1503:all',
    'bonus:eq:668:all','strategic:eq:421:all','lux:eq:414:all','lux:eq:54:water'].map(x=>'world:0:0:'+x+':final');
  assert.equal(single({...map,checks:world.join(';')}).length,1);
  assert.equal(single({...map,checks:world.join(';').replace('eq:54','le:53')}).length,0);
  // 不同陆水口径取同一格。分别能满足的条件，不能拼成一条假命中。
  const nearby=['window:1:3:total:ge:5:water:final','window:1:3:total:ge:6:land:final',
    'window:1:3:lux:ge:2:water:final','window:1:3:total:eq:14:all:final'];
  for(const order of [nearby,[...nearby].reverse()]) {
    const hit=single({...map,around:'settle',checks:order.join(';')})[0];
    assert.equal(hit.资源中心坐标,'59:18');assert.equal(hit.资源总数,'9');
    assert.match(hit.条件实测,/同一格 1–3 环 资源×5（水域）/);
  }
  const combined=single({...map,around:'settle',checks:[...nearby,world[3],world[4]].join(';')})[0];
  assert.equal(combined.资源中心坐标,'59:18');assert.match(combined.条件实测,/加成资源×668（海陆） · 全图 战略资源×421（海陆）/);
  const disjoint=['window:1:1:total:ge:1:water:final','window:1:1:total:eq:0:water:final'];
  for(const check of disjoint)assert.equal(single({...map,around:'plot',checks:check}).length,1);
  assert.equal(single({...map,around:'plot',checks:disjoint.join(';')}).length,0);
  assert.equal(single({...map,checks:Array(32).fill(world[0]).join(';')}).length,1);
  for(const bad of ['water:bad','sea:final','all','all:final:','land:',':natural'])
    await call('schemes/check',{...map,scheme1:scheme('错误',{checks:'world:0:0:lux:ge:1:'+bad})},400);
  await call('schemes/check',{...map,scheme1:scheme('过多',{checks:Array(33).fill(world[0]).join(';')})},400);
  // 检查旧固定字段和统一列表在多张地图上的命中集合；保留原有 CLI 作为独立基线。
  const batch={first:723,count:48,threads:2,size:2,report:'auto'};
  for(const [legacy,rows] of [
    [{leader:'PETER',horses:1,lux:1,'min-res':7,'same-resource':2},
      ['start:1:3:42:ge:1','start:1:3:lux:ge:1','start:1:3:total:ge:7','start:1:3:same:ge:2']],
    [{around:'settle',resource:42,min:2,lux:2},['window:1:3:42:ge:2','window:1:3:lux:ge:2']],
    [{wonder:15,hills:1,both:1},['wonder:1:1:hills:ge:1','wonder:1:1:wood-hills:ge:1']],
    [{wonder:15,lux:1},['wonder:1:3:lux:ge:1']]
  ]) {
    const params={...batch,...legacy};if(legacy.leader)delete params.report;
    const expected=single(params).map(r=>r.地图种子);assert(expected.length);
    const next=normalize(params);
    assert.deepEqual(next.checks.split(';').sort(),rows.map(row=>row+':land:final').sort());
    const actual=single(next);
    assert.deepEqual(actual.map(r=>r.地图种子),expected);
  }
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
    {leader:'PETER',game:93300555,ai:5,minors:9,natural:true,radius:2,checks:'start:1:4:monopolies:ge:0:land:final:any:1'},
    {leader:'PETER',game:93300556,ai:5,minors:8,flex:true,wonder:19},
    {wonder:45,lux:1,report:'auto'},{'cluster-singletons':1,'cluster-radius':8,report:'auto',checks:'world:0:0:singletons:ge:1:land:final'},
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
  console.log('组合命中、平级资源条件、配座补放、方案库、任务切换、暂停重启续跑与独立分页通过。');
}
test().catch(e=>{console.error(e);process.exitCode=1;}).finally(async()=>{
  await stop();
  for(const name of fs.readdirSync(cwd)) if(/^seedlab\.(?:lock|db)(?:-journal|-wal|-shm)?$/.test(name))
    fs.unlinkSync(path.join(cwd,name));
  fs.rmdirSync(cwd);
});
