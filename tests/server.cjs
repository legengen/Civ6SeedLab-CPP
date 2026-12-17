'use strict';
// 仅连接当前测试启动的本机服务，临时目录不含用户的文件。
const assert = require('node:assert/strict');
const {spawn,execFileSync} = require('node:child_process');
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
    assert.match(await request(''),/单图查出生点/);
    assert.match(await request('starts.js'),/api\/starts/);
    const map = {first:923783730,count:1,temperature:1,sea:3,resources:2,start:1};
    const preview = JSON.parse(await request('api/preview',map));
    assert.equal(preview.map,'lakes');
    assert.equal(preview.tiles.length,6996);
    const catalog=JSON.parse(await request('api/catalog'));
    assert.ok(catalog.maps.some(m=>m.key==='pangaea'&&m.name==='盘古大陆'));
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
    console.log('单图回放、连续游戏种子、随机玩家、跨界、距离条件和任务隔离测试通过。');
  } finally {
    server.kill();await exit;
    fs.rmdirSync(cwd);
  }
}
test().catch(err=>{console.error(err);process.exitCode=1;});
