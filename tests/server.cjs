'use strict';
// 临时服务始终隔离于用户的自定义任务目录。
delete process.env.SEEDLAB_DATA_DIR;
// 仅连接当前测试启动的本机服务，临时目录不含用户的文件。
const assert = require('node:assert/strict');
const {spawn,spawnSync,execFileSync} = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const net = require('node:net');
const {once} = require('node:events');
const {setTimeout: pause} = require('node:timers/promises');
const exe = path.resolve(process.argv[2]);
async function test() {
  const probe = net.createServer();
  probe.listen(0,'127.0.0.1');
  await once(probe,'listening');
  const {port} = probe.address();
  await new Promise(resolve=>probe.close(resolve));
  const cwd = fs.mkdtempSync(path.join(path.dirname(exe),'服务测试-'));
  const server = spawn(exe,['serve','--port',String(port)],{cwd,windowsHide:true});
  const exit = once(server,'exit');
  const request = async (route,params,status=200) => {
    const opts = params ? {method:'POST',body:new URLSearchParams(params)} : {};
    const res = await fetch(`http://127.0.0.1:${port}/${route}`,opts);
    const text = await res.text();
    assert.equal(res.status,status,text.slice(0,200));
    return text;
  };
  try {
    for(let n=0;n<60;n++) {
      try {await request('api/status');break;}
      catch(err) {if(n===59 || server.exitCode!==null) throw err;await pause(50);}
    }
    // 手动指定的端口不能重复监听，自动模式只返回自己成功绑定的地址。
    const conflict=spawnSync(exe,['serve','--port',String(port)],{cwd,windowsHide:true,timeout:3000,encoding:'utf8'});
    assert.equal(conflict.status,2);assert.match(conflict.stderr,/监听/);
    const autoPort=spawn(exe,['serve','--port','auto'],{cwd,windowsHide:true});
    const autoExit=once(autoPort,'exit');
    try {
      let text='';
      for await (const bytes of autoPort.stdout) {
        text+=bytes.toString();
        if(text.includes('/\n') || text.includes('/\r\n')) break;
      }
      const url=text.match(/http:\/\/127\.0\.0\.1:\d+\//)?.[0];
      assert.ok(url);assert.notEqual(+new URL(url).port,port);
      assert.match(await (await fetch(url)).text(),/id="planTab"/);
    } finally {autoPort.kill();await autoExit;}
    const page=await request('');
    const maps=page.split('<main class="wrap" id="mapsPage">')[1].split('</main>')[0];
    assert.doesNotMatch(maps,/name="(leaders|games)"|id="reverseSettings"/);
    assert.match(maps,/id="scanWithStarts" checked/);
    for (const name of ['leader','game','ai','minors','flex'])
      assert.ok(maps.includes(`name="${name}"`));
    assert.match(maps,/id="batchStarts"/);
    assert.match(page,/id="showDistribution"/);
    assert.doesNotMatch(page,/id="atlasAdd"|多城布局|单城选址/);
    assert.match(page.split('<main class="wrap" id="startsPage"')[1],/id="reverseSettings"/);
    // 打包后的程序也要携带全部分页资源和数字条件。
    for (const id of ['toolDock','openSettings','scanSettings','startsSettings','planSettings'])
      assert.ok(page.includes(`id="${id}"`));
    assert.match(maps,/id="schemeMenuButton" popovertarget="schemeMenu"/);
    assert.match(maps,/id="schemeLine"[^>]* hidden/);
    assert.match(maps,/id="resourceFilters"[^]*id="checkRows"[^]*id="addCheck"/);
    assert.doesNotMatch(page,/name="(?:hills|forest|both|resource|horses|min-res|same-resource|lux|min)"/);
    assert.match(page,/id="startCheckRows"[^]*id="addStartCheck"/);
    const schemes=await request('schemes.js');
    assert.match(schemes,/const requirements=/);
    assert.doesNotMatch(schemes,/metric-picker|选择指标或资源/);
    assert.match(schemes,/combobox/);
    assert.match(schemes,/wood-hills/);
    assert.deepEqual([...maps.matchAll(/role="tab" id="(\w+)"/g)].map(m=>m[1]),['mapOptionsTab','mapFiltersTab']);
    assert.doesNotMatch(maps,/rareFilters|scanAround|主奇观一环地形|name="(?:around|monopoly-resource|singletons|monopolies|max-improvements)"/);
    assert.match(schemes,/singletons:'孤品种数',monopolies:'可垄断种数'/);
    assert.match(schemes,/cluster:'孤品集中区',continents:'每洲孤品种数'/);
    assert.match(page,/name="report-luxury"/);
    assert.match(maps,/id="workspace"[^]*id="scanViewToggle"/);
    assert.match(schemes,/requirements.editor\(\)/);
    assert.match(await request('starts.js'),/requirements.editor\(true\)/);
    assert.match(await request('studio.js'),/setPointerCapture/);
    assert.match(await request('studio.css'),/#toolDock/);
    for (const id of ['mapOptions','mapFilters','queryOptions','startMapOptions','startFilters']) {
      assert.ok(page.includes(`aria-controls="${id}"`));
      assert.ok(page.includes(`role="tabpanel" id="${id}"`));
    }
    for (const name of ['from','radius','max-improvements']) {
      assert.match(page,new RegExp(`<input type="number"[^>]*name="${name}"`));
    }
    assert.match(page,/id="normalModes"/);
    for (const id of ['previewTrials','tryWonders','tryCities','cityCounts','restoreWonders','copyTrial'])
      assert.ok(page.includes(`id="${id}"`));
    assert.doesNotMatch(page,/id="(?:compareCities|variantMode)"/);
    assert.match(page,/id="statsTab"/);
    assert.match(await request('workspace.js'),/seedlab:candidates/);
    assert.match(await request('workspace.css'),/#normalModes/);
    assert.match(await request('panels.js'),/function setupPanels/);
    assert.match(await request('panels.css'),/\.panel-page/);
    assert.doesNotMatch(page,/id="(?:startMode|gamePreset|gameCount|startFlex)"/);
    assert.match(page,/value="all">保留全部命中/);
    assert.doesNotMatch(await request('starts.js'),/api\/starts/);
    const map = {first:923783730,count:1,temperature:1,sea:3,resources:2,start:1};
    const preview = JSON.parse(await request('api/preview',map));
    assert.equal(preview.map,'lakes');
    // 结果页切换明细沿用预览口径，只返回计数和文字，不传全图，不创建筛选任务。
    for(const scope of [{wonder:15,from:1,radius:2},{leader:'PETER',from:1,radius:3,natural:1,water:1}]) {
      const params={...map,...scope};
      const detail=JSON.parse(await request('api/result-detail',params));
      const atlas=JSON.parse(await request('api/atlas',params));
      assert.deepEqual(Object.keys(detail).sort(),['lux','text','total']);
      assert.equal(detail.total,atlas.counted.length);
      assert.equal(detail.lux,atlas.luxuries.reduce((n,l)=>n+l.local,0));
      assert.ok(detail.text);
    }
    assert.equal(preview.atlas,undefined);
    await require('./atlas.cjs')(request);
    assert.equal(preview.tiles.length,6996);
    const tileMap=JSON.parse(await request('api/preview',{first:50,count:1}));
    const peak=tileMap.tiles[44*106+66];
    assert.equal(peak[9],2);
    assert.deepEqual(peak[10],[2,2,6,0,4,0]);
    assert.deepEqual(peak[11],[1,1,6,0,4,0]);
    assert.equal(peak[8]&1,0);
    assert.equal(tileMap.tiles[43*106+63][8]&17,17);
    const catalog=JSON.parse(await request('api/catalog'));
    assert.equal(catalog.discoveryPort,0);
    assert.equal(catalog.cityStates.length,48);
    assert.equal(catalog.cityStates.find(c=>c.key==='CIVILIZATION_LISBON').name,'摩加迪沙');
    const baseCity={...map,leader:'T_ROOSEVELT',game:93300004,minors:18};
    const startView=JSON.parse(await request('api/preview',baseCity));
    const switched=JSON.parse(await request('api/atlas',{...baseCity,'exclude-city-states':'塔鲁加'}));
    const at=(m,x,y)=>m.cityStates.find(c=>c.tile===x+106*y);
    assert.equal(at(startView,2,55).name,'塔鲁加');assert.equal(at(switched,2,55).name,'罕萨');
    assert.equal(at(switched,2,55).category,'贸易');assert.deepEqual(switched.cities,startView.cities);
    assert.deepEqual(switched.tiles,startView.tiles);
    assert.deepEqual(switched.cityStates.map(c=>c.tile).sort(),[...switched.cities].sort());
    // 与预览的显示选项无关，差分应完整记录天然层到开局层的每次变更。
    const edits=preview.tiles.flatMap((t,i)=>t[6]===startView.tiles[i][6]?[]:[[i,t[6],startView.tiles[i][6]]]);
    assert.ok(edits.length>0);
    assert.deepEqual(switched.resourceEdits,edits);
    assert.deepEqual(JSON.parse(await request('api/atlas',{...baseCity,natural:1})).resourceEdits,edits);
    const counts=JSON.parse(await request('api/city-variants',baseCity));
    assert.deepEqual(counts.map(r=>r.minors),[18,17,19,16,20]);
    assert.deepEqual(counts[0].cityStates,startView.cityStates);
    assert.equal(counts[3].resourceChanges,4);assert.equal(counts[3].movedAI,0);
    assert.equal(counts[3].player,startView.player);
    const few=JSON.parse(await request('api/city-variants',{...baseCity,minors:0,'exclude-city-states':catalog.cityStates.slice(1).map(c=>c.key).join(',')}));
    assert.deepEqual(few.map(r=>r.minors),[0,1]);assert.deepEqual(few[0].cityStates,[]);
    assert.equal(few[1].cityStates[0].name,catalog.cityStates[0].name);
    const changed=JSON.parse(await request('api/preview',{...baseCity,'exclude-wonders':'百内国家公园'}));
    assert.equal(changed.player,98+40*106);assert.ok(!changed.tiles.some(t=>t[5]===15));
    // 同一局可连续修改两个名单和城邦数量，无须重新执行筛选。
    const combined={...baseCity,'exclude-wonders':'百内国家公园','exclude-city-states':'塔鲁加'};
    const combinedCounts=JSON.parse(await request('api/city-variants',combined));
    const adjusted=JSON.parse(await request('api/atlas',{...combined,minors:16}));
    assert.deepEqual(adjusted.cityStates,combinedCounts.find(r=>r.minors===16).cityStates);
    assert.equal(adjusted.cityStates.length,16);
    assert.ok(!adjusted.cityStates.some(c=>c.name==='塔鲁加'));
    assert.ok(!adjusted.tiles.some(t=>t[5]===15));
    assert.equal(adjusted.player,changed.player);
    // 一次排除多座已生成奇观，只预览当前种子；后续读取原始名单不受影响。
    const excluded=[...new Set(preview.tiles.map(t=>t[5]).filter(Boolean))].slice(0,2);
    assert.equal(excluded.length,2);
    const trial={'exclude-wonders':excluded.map(id=>catalog.wonders.find(w=>w.id===id).name).join(',')};
    for (const base of [map,baseCity]) {
      const updated=JSON.parse(await request('api/atlas',{...base,...trial}));
      assert.ok(!updated.tiles.some(t=>excluded.includes(t[5])));
      assert.equal(updated.player>=0,!!base.leader);
    }
    assert.deepEqual(JSON.parse(await request('api/atlas',map)).tiles,preview.tiles);
    const custom=JSON.parse(await request('api/preview',{map:'pangaea',size:1,first:46015349,count:1,resources:1,
      'exclude-wonders':catalog.wonders.filter(w=>![12,19,45].includes(w.id)).map(w=>w.name).join(',')}));
    assert.deepEqual(custom.tiles.flatMap((t,i)=>t[5]?[i]:[]),[280,281,1280,1281,1341,1421]);
    for(const invalid of [{'exclude-wonders':'34'},{'exclude-wonders':'百内国家公园,15'},
      {'exclude-wonders':'15',wonder:15},{'exclude-city-states':'无此城邦'},
      {'exclude-city-states':catalog.cityStates.slice(17).map(c=>c.key).join(',')}])
      await request('api/preview',{...baseCity,...invalid},400);
    await request('api/city-variants',map,400);
    await request('api/city-variants',{...baseCity,count:2},400);
    // 只拒绝无效开局。相同设置的天然地图仍可预览和转交。
    const conflictMap={map:'tiltedaxis',size:4,first:-1037254099,count:1,age:3,rainfall:4,start:2};
    assert.equal(JSON.parse(await request('api/preview',conflictMap)).player,-1);
    for (const route of ['api/preview','api/city-variants'])
      assert.match(await request(route,{...conflictMap,leader:'PETER',game:93300555},400),/同格/);
    assert.equal(catalog.maps.length,17);
    for(const [key,name] of [['pangaea','盘古大陆'],['highlands','高地'],['wetlands','湿地']])
      assert.ok(catalog.maps.some(m=>m.key===key&&m.name===name));
    assert.deepEqual(catalog.sizes.map(s=>[s.id,s.name,s.width,s.height,s.ai,s.maxAI,s.minors,s.maxMinors]),[
      [0,'决斗',44,26,1,3,3,6],[1,'极小',60,38,3,5,6,10],[2,'小',74,46,5,9,9,14],
      [3,'标准',84,54,7,13,12,18],[4,'大',96,60,9,15,15,22],[5,'巨大',106,66,11,19,18,24]
    ]);
    for(const s of catalog.sizes.slice(0,3)) for(const {key} of catalog.maps) {
      const data={first:12345,count:1,size:s.id,map:key,leader:'RANDOM'};
      const mini=JSON.parse(await request('api/preview',data));
      assert.equal(mini.map,key);
      assert.equal(mini.wrapX,!['inlandsea','tiltedaxis'].includes(key));
      assert.deepEqual([mini.width,mini.height,mini.tiles.length],[s.width,s.height,s.width*s.height]);
      assert.equal(mini.opponents.length,s.ai);assert.equal(mini.cities.length,s.minors);
      const [head,hit]=(await request('api/starts',data)).trim().split('\n');
      assert.equal(hit.split(',')[head.split(',').indexOf('尺寸')],String(s.id));
    }
    await request('api/preview',{...map,size:-1},400);
    await request('api/preview',{...map,size:6},400);
    const pan={first:-1143593355,map:'pangaea',size:3,leader:'LAURIER',game:-1143593356,ai:6,minors:12,count:1,wonder:36};
    const scene=JSON.parse(await request('api/preview',pan));
    assert.equal(scene.map,'pangaea');assert.equal(scene.tiles.length,4536);
    assert.equal(scene.tiles[1055][5],36);assert.equal(scene.player,1154);
    assert.equal(scene.opponents.length,6);assert.equal(scene.cities.length,12);
    assert.match(await request('api/starts',pan),/,盘古大陆,.*?,6,12,62,13,/);
    await request('api/preview',{...pan,map:'unsupported'},400);
    const honey={first:53,count:1,size:3,resources:1,leader:'QIN',singletons:1,'max-improvements':0,'monopoly-resource':53};
    const row=await request('api/starts',honey);
    assert.match(row,/孤品种数,可垄断种数,垄断明细/);
    assert.match(row,/,1,1,蜂蜜 1\/1 孤品 坐城 \(73，40\),0,53,1,0/);
    assert.equal((await request('api/starts',{...honey,'monopoly-resource':13})).trimEnd().split('\n').length,1);
    const mapped=JSON.parse(await request('api/preview',honey));
    assert.deepEqual(mapped.luxuries,[{id:53,world:1,local:1,required:1,tile:40*84+73,improvements:0,possible:true}]);
    assert.equal(mapped.tiles.filter(tile=>tile[6]===53).length,1);
    await request('api/starts',{...honey,'monopoly-resource':42},400);
    const coffee={first:129,map:'pangaea',count:1,size:3,resources:1,wonder:15,monopolies:1,'max-improvements':1};
    const sample=JSON.parse(await request('api/preview',coffee));
    assert.deepEqual(sample.luxuries.find(l=>l.id===12),{id:12,world:3,local:2,required:2,tile:20*84+10,improvements:1,possible:true});
    assert.equal(preview.player,-1);
    assert.deepEqual(preview.opponents,[]);
    const options = {...map,wonder:15,leader:'T_ROOSEVELT',game:93300004};
    const game = JSON.parse(await request('api/preview',options));
    assert.equal(game.player,4043);
    assert.equal(game.opponents.length,11);
    assert.equal(game.opponents.find(ai=>ai.tile===4671).civilization,'匈牙利');
    assert.equal(game.cities.length,18);
    const rows = await request('api/starts',{...options,count:3});
    assert.match(rows,/,93300004,LEADER_T_ROOSEVELT,美国,泰迪·罗斯福（进步党）,11,18,15,38,12,,8,/);
    const [header,...records] = rows.trimEnd().split('\n');
    assert.equal(records.length,3);
    for(let i=0;i<3;i++) {
      const args = Object.entries({...options,game:options.game+i}).flatMap(([key,value])=>['--'+key,String(value)]);
      const direct = execFileSync(exe,['scan',...args],{encoding:'utf8',windowsHide:true}).replaceAll('\r','');
      assert.equal(direct,`${header}\n${records[i]}\n`);
    }
    const results = await request('api/starts',{...options,count:2,'max-distance':3});
    assert.equal(results,`${header}\n${records[1]}\n`);
    const across = await request('api/starts',{...options,game:2147483647,count:2});
    assert.match(across,/,-2147483648,LEADER_T_ROOSEVELT,/);
    const random = {first:61402896,count:1,size:3,temperature:2,age:2,rainfall:2,ley:0,leader:'RANDOM',game:71256203};
    assert.match(await request('api/starts',random),/,71256203,RANDOM,高棉,阇耶跋摩七世,7,12,28,21,/);
    assert.equal(JSON.parse(await request('api/preview',random)).player,1792);
    for(const bad of [{...map,wonder:15},{...options,count:17},{...options,flex:1,count:5}]) {
      await request('api/starts',bad,400);
    }
    assert.equal(JSON.parse(await request('api/status')).jobId,'');
    assert.deepEqual(fs.readdirSync(cwd),[]);
    assert.match(await request('reverse.js'),/\/api\/reverse\//);
    const auto = {...map,wonder:15,games:2,leaders:'QIN,PETER','ai-list':'11,12','minor-list':'18,16',
      'resource-list':'1,2','start-list':'1,3','ley-list':'0,1',keep:'leader',prefer:'goods'};
    await request('api/starts',auto,400);
    await request('api/preview',auto,400);
    const wait = async (condition,route='api/status')=>{
      for (let i=0;i<500;i++) {
        const s=JSON.parse(await request(route));
        assert.equal(s.error,'');
        if(condition(s)) return s;
        await pause(15);
      }
      throw Error('等待批量任务超时');
    };
    // 规则工作区读完整文本，与另外两处的表单、进度、结果隔离。
    const sendPlan = async (route,body,status)=>{
      const response=await fetch(`http://127.0.0.1:${port}/api/plan/${route}`,{method:'POST',body});
      const result=await response.json();assert.equal(response.status,status,JSON.stringify(result));return result;
    };
    assert.match(page,/id="planTab"/);
    assert.match(await request('plan.js'),/SeedLab\/1/);
    const tileExample=await request('tile-example.txt');
    assert.equal((await sendPlan('check',tileExample,200)).maps,128);
    const example=await request('plan-example.txt');
    const checked=await sendPlan('check',example,200);
    assert.equal(checked.maps,1);assert.equal(checked.perMap,60);
    assert.match((await sendPlan('scan',example+'\n未知 = 3',400)).error,/未知/);
    assert.deepEqual(fs.readdirSync(cwd),[]);
    const firstPlan=await sendPlan('scan',example,202);
    assert.match(firstPlan.jobId,/^plan-\d+$/);
    const planState=await wait(s=>s.finished,'api/plan/status');
    assert.deepEqual([planState.hits,planState.trials,planState.rowTotal],[1,60,3]);
    assert.equal(JSON.parse(await request('api/plan/conditions')).form,example);
    assert.equal(fs.readFileSync(path.join(cwd,'seedlab-results',firstPlan.jobId+'.txt'),'utf8'),example);
    const planBest=JSON.parse(await request('api/plan/best'));
    assert.equal((await request('api/plan/download')).trimEnd(),[planState.header,...planBest.rows].join('\n'));
    const secondPlan=await sendPlan('scan',example.replace('93300000+10','93300000+100000'),202);
    await request('api/plan/stop',{jobId:firstPlan.jobId},409);
    await request('api/plan/stop',{jobId:secondPlan.jobId});
    assert.ok((await wait(s=>s.finished,'api/plan/status')).cancelled);
    {
      // 网页给 Agent 的提示词与文档必须一致。用预览原始地块独立验算丘陵、同种资源与间距。
      const guide=await request('plan-guide.txt');
      assert.equal(guide.trim().replaceAll('\r',''),fs.readFileSync(path.join(__dirname,'../docs/42-规则筛选Agent提示词.md'),'utf8').trim().replaceAll('\r',''));
      assert.equal((await sendPlan('check',guide.split('```text')[1].split('```')[0],200)).maps,32);
      const siteExample=await request('site-example.txt');
      assert.match(page,/id="loadSiteExample"/);
      assert.match((await sendPlan('check',siteExample,200)).summary,/全部可坐城格/);
      const newPlan=await sendPlan('scan',siteExample.replace('50+32','50+2'),202);
      const saved=await wait(s=>s.finished,'api/plan/status');
      assert.deepEqual([saved.hits,saved.rowTotal,saved.trials],[2,6,0]);
      const group=JSON.parse(await request('api/plan/best?offset=1&limit=4'));
      const line=group.rows.findIndex(row=>row.startsWith('50,'));
      assert.ok(line>=0);
      const csv=group.rows[line].split(','),offset=group.sequences[line]-Number(csv.at(-2))+1;
      assert.equal(offset,0);
      const centers=`api/plan/centers?jobId=${newPlan.jobId}&revision=${saved.revision}&offset=${offset}&limit=3`;
      const positions=JSON.parse(await request(centers)).centers;
      await request(centers.replace(newPlan.jobId,firstPlan.jobId),null,409);
      await request(centers.replace('limit=3','limit=7'),null,400);
      await request(centers.replace('limit=3','limit=2'),null,400);
      await request(centers.replace('offset=0','offset=1'),null,400);
      const siteMap=JSON.parse(await request('api/atlas',{first:50,count:1,temperature:2,ley:0}));
      const distanceAt=new (require('../web/atlas-model.js'))(siteMap);
      const choices=[];
      for(const [i,t] of siteMap.tiles.entries()) {
        if(t[1]!==1 || (t[8]&17)!==17)continue;
        let hills=0,total=0,most=0;
        const counts=new Map();
        for(const [j,n] of siteMap.tiles.entries()) {
          if(i===j || n[0]<2 || n[5] || n[1]===2 || n[2]===1 || n[2]===3) continue;
          const d=distanceAt.distance(i,j);
          if(d===1 && n[1]===1) hills++;
          if(d>3 || n[6]<0 || n[6]===54)continue;
          total++;const amount=(counts.get(n[6])||0)+1;counts.set(n[6],amount);most=Math.max(amount,most);
        }
        if(hills>=4 && total>=10)choices.push({i,score:100*most+total});
      }
      const retained=[];
      for(const point of choices.sort((a,b)=>b.score-a.score||a.i-b.i)) {
        if(retained.every(p=>distanceAt.distance(point.i,p.i)>=5)) retained.push(point);
        if(retained.length===3)break;
      }
      assert.deepEqual(positions,retained.map(({i})=>`${i%siteMap.width}:${Math.floor(i/siteMap.width)}`));
      assert.equal(+csv.at(-4),retained[Number(csv.at(-2))-1].score);
      const pinned=JSON.parse(await request('api/atlas',{first:50,count:1,temperature:2,ley:0,from:1,radius:3,'center-plot':positions[1]}));
      assert.equal(pinned.counted.length,retained[1].score%100);
      // 原有组序号在追加后仍有效，旧版本的预览请求不能混进新结果。
      await request('api/plan/resume',{jobId:newPlan.jobId,revision:saved.revision,append:1},202);
      const resumed=await wait(s=>s.finished,'api/plan/status');
      assert.equal(resumed.completed,3);
      await request(centers,null,409);
      const nextGroup=centers.replace(`revision=${saved.revision}`,`revision=${resumed.revision}`);
      assert.deepEqual(JSON.parse(await request(nextGroup)).centers,positions);
      const appended=JSON.parse(await request('api/plan/results?offset=6&limit=3'));
      assert.deepEqual(appended.sequences,[6,7,8]);
      assert.deepEqual(JSON.parse(await request(nextGroup.replace('offset=0','offset=6'))).centers,
        appended.rows.map(row=>row.split(',').at(-3)));
    }
    assert.equal(JSON.parse(await request('api/status')).jobId,'');
    assert.equal(JSON.parse(await request('api/reverse/status')).jobId,'');
    // 普通网页的默认环数和预算只用于预览；显式要求完整明细时保持原输出。
    const manual={first:392215087,count:1,wonder:15,from:1,radius:3,'max-improvements':'any'};
    assert.match(page,/name="report" form="scanForm"><option value="auto"/);
    await request('api/scan',{...manual,report:'auto'},202);
    const short=await wait(s=>s.finished);
    assert.equal(short.hits,1);
    assert.doesNotMatch(short.header,/资源总数|孤品种数/);
    assert.match(await request('api/download'),/千湖,3,3,1,0,1,3,any\n$/);
    await request('api/scan',{...manual,report:'full'},202);
    assert.match((await wait(s=>s.finished)).header,/资源总数.*孤品种数/);
    const detailed=await request('api/download');
    await request('api/scan',manual,202);await wait(s=>s.finished);
    assert.equal(await request('api/download'),detailed);
    // 未选奇观时，只提交资源总数，页面默认的改良预算不应开启垄断统计。
    const worldGoods={first:1,count:1,size:3,resources:1,report:'auto','max-improvements':2};
    await request('api/scan',worldGoods,400);
    await request('api/scan',{...worldGoods,'min-res':666},202);
    const worldResult=await wait(s=>s.finished);
    assert.equal(worldResult.hits,1);
    assert.doesNotMatch(worldResult.header,/孤品种数|垄断明细/);
    assert.match(await request('api/download'),/,0,0,666,179,33,香蕉×23 /);
    // 用同一张图核对两种资源层、两种一环和命中坐标的预览回放。
    const paititi={first:750,count:1,wonder:45,from:1,radius:10,horses:10};
    await request('api/scan',{...paititi,report:'auto'},202);
    assert.equal((await wait(s=>s.finished)).hits,0);
    const tomyris={...paititi,leader:'LEADER_TOMYRIS',game:93300000,around:'wonder'};
    await request('api/scan',tomyris,202);
    assert.equal((await wait(s=>s.finished)).hits,1);
    assert.match(await request('api/download'),/,103,22,11,.*马×9 马\*×2 .*LEADER_TOMYRIS/);
    const openingGoods=JSON.parse(await request('api/atlas',tomyris));
    assert.equal(openingGoods.counted.length,103);
    assert.equal(openingGoods.counted.filter(i=>openingGoods.tiles[i][6]===42).length,11);
    assert.equal(JSON.parse(await request('api/atlas',{...tomyris,radius:1})).counted.length,6);
    assert.equal(JSON.parse(await request('api/atlas',{...tomyris,radius:1,around:'start'})).counted.length,3);
    const windowParams={first:750,count:1,from:1,radius:3};
    await request('api/scan',{...windowParams,around:'settle','same-resource':7},202);
    assert.equal((await wait(s=>s.finished)).hits,1);
    assert.match(await request('api/download'),/,可坐城格,88:47,牛,7/);
    const nearby=JSON.parse(await request('api/atlas',{...windowParams,'center-plot':'88:47'}));
    const model=new (require('../web/atlas-model.js'))(nearby);
    const distances=nearby.counted.map(i=>model.distance(i,47*nearby.width+88));
    assert.ok(distances.every(d=>d>=1 && d<=3));
    assert.equal(new Set(nearby.counted).size,16);
    assert.equal(nearby.counted.filter(i=>nearby.tiles[i][6]===1).length,7);
    await request('api/atlas',{...windowParams,'center-plot':'106:47'},400);
    // 扫描文件保持输入顺序，按区域排行则从整个任务而非当前分页中选出。
    const clusters={map:'pangaea','seed-list':'100,840887222,732907704,13',sea:3,temperature:2,start:1,
      'cluster-singletons':2,'cluster-radius':8,threads:2};
    await request('api/scan',clusters,202);
    const group=await wait(s=>s.finished);
    assert.deepEqual([group.prefer,group.rowTotal,group.hits],['cluster',3,3]);
    const clusterTop=JSON.parse(await request('api/best?limit=2')).rows;
    assert.match(clusterTop[0],/^732907704,.*?,8,36:51,11,8,3,12,/);
    assert.match(clusterTop[1],/^840887222,.*?,8,54:40,10,8,3,11,/);
    assert.match(JSON.parse(await request('api/best?offset=2')).rows[0],/^100,.*?,8,53:19,4,6,2,4,/);
    assert.match(JSON.parse(await request('api/results')).rows[0],/^100,/);
    const list = {'seed-list':'53,-7,54',games:2,leaders:'QIN',size:3};
    await request('api/starts',list,400);
    await request('api/scan',{...list,count:1},400);
    await request('api/scan',{...list,'seed-list':'1,2,no'},400);
    await request('api/scan',list,202);
    const listed = await wait(s=>s.finished);
    assert.equal(listed.total,3);assert.equal(listed.trials,6);
    assert.deepEqual((await request('api/download')).trimEnd().split('\n').slice(1).map(l=>l.split(',')[0]),['53','-7','54']);
    await request('api/scan',auto,202);
    let status=await wait(s=>s.finished);
    assert.deepEqual([status.completed,status.hits,status.perMap,status.trials,status.passed,status.rowTotal],[1,1,128,128,128,2]);
    const top=JSON.parse(await request('api/best'));
    assert.equal(top.jobId,status.jobId);
    assert.equal(top.rows.length,2);
    assert.equal((await request('api/download')).trimEnd(),[status.header,...top.rows].join('\n'));
    await request('api/scan',{...auto,games:10000,threads:2},202);
    const running=await wait(s=>s.running && s.trials>4);
    await request('api/stop',{jobId:status.jobId},409);
    await request('api/stop',{jobId:running.jobId});
    status=await wait(s=>s.finished);
    assert.ok(status.cancelled && status.trials<status.perMap && !status.completed);
    assert.ok(status.rowTotal>0);
    for (const row of JSON.parse(await request('api/best')).rows) assert.ok(row.endsWith(`,${status.trials},${status.passed},0`));
    await request('api/scan',{...auto,'pre-min-res':6996},202);
    status=await wait(s=>s.finished);
    assert.equal(status.trials,0);assert.equal(status.candidates,0);assert.equal(status.rowTotal,0);
    assert.deepEqual(JSON.parse(await request('api/best')).rows,[]);
    // 比较全批次榜单与所有保留行，覆盖超过 250 行时较早出现的高分记录。
    await request('api/scan',{size:3,count:28,games:10,leader:'QIN',keep:10,prefer:'goods'},202);
    status=await wait(s=>s.finished);
    const full=(await request('api/download')).trimEnd().split('\n').slice(1);
    assert.ok(full.length>250);
    const keys=status.header.split(',');
    const indices=['资源总数','可垄断种数','孤品种数','奢侈数','马数'].map(k=>keys.indexOf(k));
    const sorted=full.map(line=>({line,fields:line.split(',')})).sort((a,b)=>{
      for (const i of indices) if(a.fields[i]!==b.fields[i]) return +b.fields[i]-a.fields[i];
      return 0;
    });
    assert.deepEqual(JSON.parse(await request('api/best')).rows,sorted.slice(0,250).map(r=>r.line));
    // 先无文明找图，再只对勾选的非连续种子反查。两个批次各自下载，不互相覆盖。
    const search = {'seed-list':'923783730,923783731,923783740',size:5,temperature:1,age:1,rainfall:3,sea:3,wonder:15,radius:3};
    const mapsJob=JSON.parse(await request('api/scan',search,202));
    const found=await wait(s=>s.finished);
    const snapshot=JSON.parse(await request('api/conditions'));
    assert.equal(snapshot.jobId,mapsJob.jobId);
    assert.equal(snapshot.form,new URLSearchParams(search).toString());
    assert.equal(found.jobId,mapsJob.jobId);assert.equal(found.rowTotal,3);assert.equal(found.trials,0);
    assert.doesNotMatch(found.header,/游戏种子|领袖|出生X/);
    const mapCsv=await request('api/download');
    const mapRows=await request('api/results');
    const lookup={...search,'seed-list':'923783730,923783740',games:3,leaders:'QIN,PETER','ai-list':'10,11,12',keep:'leader'};
    const waitStarts=condition=>wait(condition,'api/reverse/status');
    // 单张地图也走反查接口。核对连续种子与旧版逐组接口相同的字段。
    const exact={...options,'seed-list':String(options.first),games:3,keep:'all'};
    delete exact.first;delete exact.count;
    await request('api/reverse/scan',exact,202);
    const one=await waitStarts(s=>s.finished);
    assert.ok(one.keepAll);assert.equal(one.rowTotal,3);
    const same=(await request('api/reverse/download')).trimEnd().split('\n').slice(1);
    assert.equal(same.length, records.length);
    same.forEach((line,i)=>assert.ok(line.startsWith(records[i]+',')));
    await request('api/reverse/scan',{...exact,games:300,threads:4},202);
    const large=await waitStarts(s=>s.finished);
    assert.equal(large.rowTotal,large.passed);assert.ok(large.rowTotal>250);
    assert.equal((await request('api/reverse/download')).trimEnd().split('\n').length,large.passed+1);
    assert.equal(JSON.parse(await request('api/reverse/best')).rows.length,250);
    // 从所有已存行聚合，而非当前榜单。样本包含多格奇观坐标，快照可先读前缀再补齐。
    const positions=(s,args={})=>'api/reverse/distribution?'+new URLSearchParams({jobId:s.jobId,revision:s.revision,...args});
    const distribution=async(s,args)=>JSON.parse(await request(positions(s,args)));
    const totalPoints=d=>d.points.reduce((n,p)=>n+p[2],0);
    assert.equal(totalPoints(await distribution(large,{rows:19})),19);
    const allPoints=await distribution(large);
    assert.equal(allPoints.layers.length,1);assert.equal(allPoints.keepAll,true);
    assert.equal(totalPoints(allPoints),large.rowTotal);assert.equal(allPoints.indexed,large.rowTotal);
    assert.equal(new Set(allPoints.points.map(([x,y])=>x+':'+y)).size,allPoints.points.length);
    assert.equal(totalPoints(await distribution(large,{rows:19})),19);
    const exactRows=(await request('api/reverse/download')).trimEnd().split('\n').slice(1);
    const [x,y,n]=allPoints.points[0], pos={group:allPoints.group,x,y};
    const loc=allPoints.header.split(',').indexOf('出生X');
    const matching=exactRows.filter(line=>{
      const fields=line.replace(/"[^"]*"/g,'').split(',');
      return +fields[loc]===x && +fields[loc+1]===y;
    });
    assert.equal(matching.length,n);assert.ok(n>1);
    assert.deepEqual((await distribution(large,{...pos,limit:1})).rows,matching.slice(0,1));
    assert.deepEqual((await distribution(large,{...pos,offset:1,limit:12})).rows,matching.slice(1,13));
    await request(positions(large,{x}),null,400);
    await request(positions(large,{group:large.rowTotal}),null,400);
    await request(positions(large,{rows:large.rowTotal+1}),null,400);
    await request(positions(large,{revision:large.revision+1}),null,409);
    await request('api/plan/distribution',null,404);
    await request('api/reverse/scan',{'seed-list':'-7,0',size:0,games:2,keep:'all',leaders:'QIN',
      'resource-list':'1,3','start-list':'1,2','ley-list':'0,1','minor-list':'0,1'},202);
    const separated=await waitStarts(s=>s.finished);
    const layers=(await distribution(separated)).layers;
    assert.equal(layers.length,16);
    assert.equal(new Set(layers.map(l=>[l.seed,l.resources,l.start,l.ley].join('/'))).size,16);
    for (const l of layers) {
      const d=await distribution(separated,{group:l.group});
      assert.equal(totalPoints(d),l.count);assert.equal(+d.sample.split(',')[0],l.seed);
      const [x,y]=d.points[0];
      const rows=(await distribution(separated,{group:l.group,x,y})).rows;
      assert.equal(rows.length,d.points[0][2]);
      for (const line of rows) {
        const values=line.split(','), fields=d.header.split(',');
        assert.deepEqual(['地图种子','资源量','开局','地脉','出生X','出生Y'].map(k=>+values[fields.indexOf(k)]),
          [l.seed,l.resources,l.start,l.ley,x,y]);
      }
    }
    await request(positions(large),null,409);
    await request('api/reverse/scan',{...lookup,keep:'all',games:100000,threads:4},202);
    const partial=await waitStarts(s=>s.running && s.rowTotal>0);
    await request('api/reverse/stop',{jobId:partial.jobId});
    const cancelled=await waitStarts(s=>s.finished);
    assert.ok(cancelled.cancelled);assert.equal(cancelled.rowTotal,cancelled.passed);
    assert.equal((await request('api/reverse/download')).trimEnd().split('\n').length,cancelled.passed+1);

    await request('api/reverse/scan',search,400);
    await request('api/reverse/scan',auto,400);
    await request('api/reverse/scan',{...lookup,count:1},400);
    const reverseJob=JSON.parse(await request('api/reverse/scan',lookup,202));
    const result=await waitStarts(s=>s.finished);
    assert.notEqual(result.jobId,found.jobId);assert.equal(result.jobId,reverseJob.jobId);
    assert.deepEqual([result.total,result.trials,result.rowTotal],[2,36,4]);
    assert.deepEqual((await request('api/reverse/download')).trimEnd().split('\n').slice(1).map(l=>l.split(',')[0]),
      ['923783730','923783730','923783740','923783740']);
    assert.equal(JSON.parse(await request('api/reverse/best')).rows.length,4);
    const retained=await distribution(result);
    assert.equal(retained.keepAll,false);assert.deepEqual(retained.layers.map(l=>l.count),[2,2]);
    assert.equal(await request('api/download'),mapCsv);
    assert.equal(await request('api/results'),mapRows);
    // 两个槽位同时工作，旧任务标识与另一页的停止按钮均不能误停。
    await request('api/scan',{count:1000000,threads:1,wonder:15},202);
    const scanning=await wait(s=>s.running && s.completed>0);
    await request('api/reverse/scan',{...lookup,games:10000,threads:2},202);
    const searching=await waitStarts(s=>s.running && s.trials>4);
    await request('api/reverse/scan',lookup,409);
    await request('api/reverse/stop',{jobId:scanning.jobId},409);
    await request('api/stop',{jobId:searching.jobId},409);
    const active=JSON.parse(await request('api/conditions'));
    assert.equal(active.jobId,scanning.jobId);
    assert.equal(new URLSearchParams(active.form).get('count'),'1000000');
    await request('api/stop',{jobId:scanning.jobId});
    assert.ok((await wait(s=>s.finished)).cancelled);
    await waitStarts(s=>s.running && s.trials>searching.trials);
    await request('api/reverse/stop',{jobId:searching.jobId});
    const stopped=await waitStarts(s=>s.finished);
    assert.ok(stopped.cancelled && stopped.rowTotal>0);
    assert.ok(JSON.parse(await request('api/reverse/best')).rows.every(r=>r.endsWith(',0')));
    console.log('两阶段选图、批量状态、反查榜单、独立下载和并行停止测试通过。');
    console.log('单图回放、连续游戏种子、随机玩家、跨界、距离条件和任务隔离测试通过。');
  } finally {
    server.kill();await exit;
    const folder = path.join(cwd,'seedlab-results');
    if (fs.existsSync(folder)) {
      for (const file of fs.readdirSync(folder)) if (/^(?:seedlab\.(?:lock(?:-journal)?|db(?:-wal|-shm|-journal)?)|(?:scan|starts)-\d+\.csv|plan-\d+\.(?:txt|csv))$/.test(file)) fs.unlinkSync(path.join(folder,file));
      fs.rmdirSync(folder);
    }
    fs.rmdirSync(cwd);
  }
}
test().catch(err=>{console.error(err);process.exitCode=1;});
