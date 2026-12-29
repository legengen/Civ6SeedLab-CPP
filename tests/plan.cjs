'use strict';
// 检查文本协议、公式和三阶段扫描。对同一批种子与原来的固定参数入口做差分。
const assert = require('node:assert/strict');
const {spawnSync} = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const exe = path.resolve(process.argv[2]);
const cwd = fs.mkdtempSync(path.join(path.dirname(exe),'方案测试-'));
const input = path.join(cwd,'输入.txt');
const example = name=>fs.readFileSync(path.join(__dirname,`../examples/${name}.txt`),'utf8');
function run(args,code=0) {
  const result=spawnSync(exe,args,{encoding:'utf8',cwd,windowsHide:true,timeout:30000});
  if(result.error) throw result.error;
  assert.equal(result.status,code,result.stderr);
  return (code ? result.stderr : result.stdout).replaceAll('\r','').trimEnd();
}
function set(text,changes) {
  return text.split('\n').map(line=>{
    const key=line.split(' = ')[0];
    return Object.hasOwn(changes,key) ? `${key} = ${changes[key]}` : line;
  }).join('\n');
}
function plan(text,changes={},check=false,code=0) {
  fs.writeFileSync(input,'\ufeff'+set(text,changes).replaceAll('\n','\r\n'));
  return run(['plan',input,...check?['--check']:[]],code);
}
function read(csv) {
  const [header,...rows]=csv.split('\n');
  const keys=header.split(',');
  return rows.map(row=>{
    const values=row.replace(/"[^"]*"/g,'坐标').split(',');
    assert.equal(values.length,keys.length);
    return Object.fromEntries(keys.map((key,i)=>[key,values[i]]));
  });
}
try {
  const open=example('百内开局'), maps=example('百内找图');
  assert.match(plan(open,{},true),/每张至多 60 组/);
  assert.equal(fs.readdirSync(cwd).length,1);
  const restricted=read(plan(open+'\n城邦池 = 排除:塔鲁加',{奇观池:'排除:百慕大三角区'}));
  assert.equal(restricted[0].排除奇观,'百慕大三角区');assert.equal(restricted[0].排除城邦,'塔鲁加');
  assert.match(plan(open,{奇观池:'排除:百内国家公园'},true,2),/目标奇观已被排除/);
  assert.match(plan(maps+'\n城邦池 = 排除:塔鲁加',{},true,2),/需要 --leader/);
  const ranked=read(plan(open));
  assert.equal(ranked.length,3);
  assert.deepEqual(ranked.map(r=>r.游戏种子),['93300000','93300001','93300003']);
  assert.equal(ranked[0].随机AI,'9');assert.equal(ranked[0].方案评分,'-55');
  assert.equal(ranked[0].本图达标,'14');assert.equal(ranked[0].本图尝试,'60');
  const retained=read(plan(open,{条件:'出生点.X == 9 && 出生点.Y == 45 && 出生点.三环.开局马 == 2 && 出生点.三环.天然马 == 1',评分:'AI + 城邦数 + if(出生点.淡水, 0.5, 0)'}));
  assert.equal(retained[0].方案评分,'27.5');
  const many={资源:'标准,丰富',起始位置:'平衡,传奇',秘密结社:'开启,关闭',游戏种子:'93300000+2',随机AI:'11,10',每图保留:'全部',条件:'true',评分:'主奇观.三环.原始石头 + 出生点.三环.开局马 * 10 + 全图.原始孤品 * 100'};
  const together=read(plan(open,many));
  const isolated=[];
  for(const 资源 of ['标准','丰富']) for(const 起始位置 of ['平衡','传奇']) for(const 秘密结社 of ['开启','关闭'])
    isolated.push(...read(plan(open,{...many,资源,起始位置,秘密结社})));
  assert.equal(together.length,32);
  assert.deepEqual(together.map(r=>r.方案评分),isolated.map(r=>r.方案评分));
  const noCity={城邦:'0',条件:'主奇观.最近城邦距离 > 5'};
  assert.equal(read(plan(open,noCity)).length,0);
  assert.ok(read(plan(open,{...noCity,条件:'城邦数 == 0 || 主奇观.最近城邦距离 > 5'})).length);
  const area={地图种子:'392215087+32',条件:'主奇观.一环.林丘 >= 0'};
  const fromPlan=read(plan(maps,area));
  const standard=read(run(['scan','--first','392215087','--count','32','--wonder','15','--max-improvements','2']));
  assert.ok(fromPlan.length>1);
  assert.deepEqual(fromPlan.map(({方案评分,...r})=>r),standard);
  assert.ok(fromPlan.every(row=>Number(row.方案评分)===10*row.奢侈数+Number(row.资源总数)));
  // 同一个帕依提提周围有淡水格，也有双邻接硝石，但两个条件不在同一格。
  const tile=example('帕依提提找图');
  const inspectTile=(评分,条件='true')=>read(plan(tile,{地图种子:'50',条件,评分}));
  const peak=inspectTile('主奇观.一环.最大值(格.总产出)',
    '主奇观.一环.淡水格 == 1 && 主奇观.一环.可坐城淡水格 == 1 && 主奇观.一环.存在(格.主奇观邻接数 == 2 && 格.资源 == 硝石)');
  assert.deepEqual([peak[0].方案评分,peak[0].命中地块],['14','66:44']);
  assert.equal(inspectTile('0','主奇观.一环.存在(格.淡水 && 格.主奇观邻接数 == 2)').length,0);
  assert.equal(inspectTile('帕依提提.一环.计数(格.淡水 && 格.森林 && 格.可坐城)')[0].命中地块,'63:43');
  assert.equal(inspectTile('主奇观.一环.最大值(格.总产出,格.淡水)')[0].方案评分,'8');
  assert.equal(inspectTile('主奇观.一环.最大值(格.可见总产出)')[0].方案评分,'12');
  assert.equal(inspectTile('主奇观.一环.最大值(格.总产出,格.马)').length,0);
  assert.equal(inspectTile('主奇观.一环.最小值(格.总产出)')[0].方案评分,'8');
  assert.equal(inspectTile('主奇观.一环.最大值(-格.总产出)')[0].方案评分,'-8');
  assert.equal(inspectTile('主奇观.一环.前N求和(3,格.总产出)')[0].命中地块,'66:44|64:44|64:45');
  assert.equal(inspectTile('主奇观.一环.前N求和(64,格.总产出,格.资源 != 铁)')[0].方案评分,'42');
  assert.equal(inspectTile('主奇观.一环.前N求和(2,格.金币,格.马)')[0].方案评分,'0');
  assert.equal(inspectTile('主奇观.一环.求和(格.粮锤) - 主奇观.一环.总产出')[0].方案评分,'0');
  const site=inspectTile('主奇观.一环.最大值(格.一环.前N求和(2,邻格.可见总产出),格.淡水 && 格.可坐城)')[0];
  assert.deepEqual([site.命中地块,site.方案评分],['63:43','15']);
  // 原始、开局、天然三层逐格计数应和已有的统计在多组资源和席位上逐项相符。
  const layered=read(plan(open,{...many,条件:'出生点.三环.计数(格.开局马) == 出生点.三环.开局马 && 出生点.三环.计数(格.天然马) == 出生点.三环.天然马',
     评分:'主奇观.三环.计数(格.原始石头) + 出生点.三环.计数(格.开局资源 == 马) * 10 + 全图.原始孤品 * 100'}));
  assert.deepEqual(layered.map(r=>r.方案评分),together.map(r=>r.方案评分));
  const paine=read(plan(open,{条件:'主奇观.一环.计数(格.粮食 == 4 && 格.生产力 == 3) == 8',评分:'主奇观.一环.求和(格.粮锤)'}));
  assert.equal(paine[0].方案评分,'56');
  for(const 评分 of ['格.总产出','主奇观.一环.最大值(邻格.总产出)','主奇观.一环.最大值(格.淡水)',
    '主奇观.一环.计数(格.资源 == 不存在)','主奇观.一环.最大值(格.第二奇观邻接数)',
    '主奇观.一环.前N求和(0,格.金币)','主奇观.一环.前N求和(65,格.金币)',
    '主奇观.一环.最大值(格.一环.计数(格.一环.存在(邻格.淡水)))','主奇观.一环.最大值(格.四环.求和(邻格.粮食))',
    '主奇观.一环.计数(格.开局马)','主奇观.一环.最大值(格.出生距离)'])
    assert.match(plan(tile,{评分},true,2),/错误/);
  const global={地图:'盘古大陆',尺寸:'决斗',地图种子:'-1,4,8',主奇观:'无',条件:'地图高度 == 26 && 地图宽度 == 44',评分:'全图.原始可垄断 + 0.5 * 全图.原始孤品'};
  for(const 地图 of ['盘古大陆','高地','湿地','七大汪洋','大陆','大陆和岛屿','小型大陆','分形体','原始',
                    '内海','岛屿板块','分裂碎片','特拉','倾斜轴线','随机','群岛']) {
    const all=read(plan(maps,{...global,地图}));
    assert.equal(all.length,3);assert.ok(all.every(r=>r.地图类型===地图));
    assert.ok(all.every(r=>Number(r.方案评分)===Number(r.可垄断种数)+0.5*r.孤品种数));
  }
  const either={主奇观:'无',地图种子:'0+24',条件:'百内国家公园.存在 || 帕依提提.存在',评分:'if(百内国家公园.存在,百内国家公园.一环.林丘,帕依提提.三环.奢侈)'};
  assert.ok(read(plan(maps,either)).length);
  // 正式规则的全图集合和枚举中心是两种粒度，不能把一张图的几个位置拼成一个命中。
  const sites=example('全图丘陵找城');
  const bySite=(settings={})=>read(plan(sites,{地图种子:'50',...settings}));
  const picks=bySite();
  assert.deepEqual(picks.map(r=>[r.资源中心坐标,r.方案评分]),[['62:17','511'],['37:49','510'],['26:17','411']]);
  assert.ok(picks.every((r,i)=>r.命中地块===r.资源中心坐标 && +r.图内排名===i+1 && r.本图保留==='3' && !r.领袖键));
  const noLimits={中心条件:'true',条件:'true',评分:'0',中心最小间距:0};
  // 17 种地图均可直接选任意地块。用全图集合嵌套邻格路径，复核逐中心四环内的快速路径。
  const ordinary=sites.replace(/^(搜索对象|中心条件|每图保留|中心最小间距) = .*$/gm,'');
  for(const 地图 of ['千湖','盘古大陆','高地','湿地','七大汪洋','大陆','大陆和岛屿','小型大陆','分形体',
                     '原始','内海','岛屿板块','分裂碎片','特拉','倾斜轴线','随机','群岛']) {
    const params={地图,地图种子:'-19',尺寸:'决斗',水上资源:'计入',条件:'true'};
    const direct=bySite({...noLimits,...params,搜索对象:'全部地块',每图保留:1,
      评分:'中心.三环.资源 * 100 + 中心.一环.前N求和(3,格.可见粮锤)'});
    const nested=read(plan(ordinary,{...params,
      评分:'地块.最大值(格.三环.计数(邻格.有资源) * 100 + 格.一环.前N求和(3,邻格.可见粮锤))'}));
    assert.deepEqual(direct.map(r=>[r.命中地块,r.方案评分]),nested.map(r=>[r.命中地块,r.方案评分]),地图);
    assert.equal(direct.length,1,地图);
  }
  const raw=sites.replace(/^中心条件 = .*\n|^每图保留 = .*\n|^中心最小间距 = .*$/gm,'');
  const every=bySite({每图保留:'全部',中心最小间距:0});
  assert.ok(every.length>3);
  assert.equal(read(plan(raw,{地图种子:'50',条件:'中心.淡水 && 中心.丘陵 && 中心.一环.丘陵 >= 4 && 中心.三环.资源 >= 10'}))[0].命中地块,every[0].命中地块);
  const count=read(plan(ordinary,{
    地图种子:'50',条件:'全图.丘陵 == 地块.计数(格.丘陵) && 全图.计数(格.丘陵) > 0',
    评分:'地块.计数(格.可坐城 && 格.丘陵 && 格.淡水 && 格.一环.计数(邻格.丘陵) >= 4 && 格.三环.计数(邻格.有资源) >= 10)'}));
  assert.equal(+count[0].方案评分,every.length);
  const terrain=bySite({...noLimits,搜索对象:'全部地块',水上资源:'计入',
    条件:'地块.计数(格.平地 || 格.丘陵 || 格.山脉) == 全图.陆地 && 地块.计数(格.山脉) > 0',
    中心条件:'中心.奇观 && 中心.最近奇观距离 == 0',每图保留:1});
  assert.equal(terrain.length,1);
  const different=bySite({条件:'中心.三环.同种资源最多 >= 5 && 中心.三环.资源 >= 10',评分:'中心.三环.最大值(格.总产出,格.有资源)'});
  assert.ok(different.length && different.every(r=>+r.同种份数>=5 && +r.资源总数>=10 && r.命中地块===r.资源中心坐标));
  // 同分时按行优先；地图接缝两侧的中心在千湖相邻，在不环绕的内海不相邻。
  const seam={...noLimits,搜索对象:'全部地块',水上资源:'计入',每图保留:'全部',尺寸:'决斗',
    中心条件:'中心.Y == 0 && (中心.X == 0 || 中心.X == 1 || 中心.X == 12 || 中心.X == 地图宽度 - 1)',中心最小间距:2};
  assert.deepEqual(bySite(seam).map(r=>r.命中地块),['0:0','12:0']);
  assert.deepEqual(bySite({...seam,地图:'内海'}).map(r=>r.命中地块),['0:0','12:0','43:0']);
  assert.equal(bySite({...seam,中心条件:'中心.X == 0',条件:'中心.X == 1'}).length,0);
  assert.equal(bySite({...seam,条件:'!中心.陆地',水上资源:'排除'}).length,0);
  assert.equal(bySite({...seam,评分:'中心.一环.最大值(格.总产出,false)'}).length,0);
  assert.deepEqual(bySite({...seam,评分:'-中心.X - 1',中心最小间距:0,每图保留:2}).map(r=>r.方案评分),['-1','-2']);
  // 对每一个候选格复核邻域缓存、稀有度、跨公式复用和内外层中心依赖。
  const checks={...noLimits,垄断与公司:'开启',每图保留:'全部',尺寸:'决斗',水上资源:'计入',
    评分:'中心.三环.同种资源最多 * 100 + 中心.三环.孤品 * 10 + 中心.三环.可垄断'};
  const rows=bySite(checks);
  assert.ok(rows.length>100 && rows.every(r=>+r.方案评分===100*r.同种份数+10*r.孤品种数+Number(r.可垄断种数)));
  const equivalent=bySite({...checks,条件:'中心.三环.资源种数 == 中心.三环.去重计数(格.资源编号,格.有资源) && 中心.三环.丘陵 == 中心.三环.计数(格.丘陵) && 中心.三环.资源 == 中心.三环.计数(格.有资源) && 中心.三环.可坐城格 == 中心.三环.计数(格.可坐城)'});
  assert.deepEqual(equivalent,rows);
  const anchored=bySite({...noLimits,地图种子:392215087,气温:'寒冷',秘密结社:'开启',主奇观:'百内国家公园',
    中心条件:'中心.主奇观邻接数 > 0',条件:'主奇观.一环.存在(格.X == 中心.X && 格.Y == 中心.Y)',每图保留:'全部'});
  assert.ok(anchored.length>1 && anchored.every(r=>r.资源中心坐标===r.命中地块));
  const adjacent=bySite({...noLimits,地图种子:392215087,气温:'寒冷',秘密结社:'开启',主奇观:'百内国家公园',
    中心条件:'中心.主奇观距离 == 1',条件:'中心.最近奇观距离 == 1',每图保留:'全部'});
  assert.deepEqual(adjacent,anchored);
  for(const invalid of [open+'\n搜索对象 = 全部地块',maps+'\n中心条件 = true',maps.replace(/^条件 = .*$/m,'条件 = 中心.丘陵')])
    assert.match(plan(invalid,{},true,2),/不计算|搜索对象/);
  for(const patch of [{中心条件:'中心.X'},{中心条件:'中心.开局马'},{中心最小间距:-1},{每图保留:'每位领袖'},
    {搜索对象:'其他'},{条件:'出生点.淡水'},{条件:'中心.一环.计数(邻格.丘陵) >= 3'},
    {评分:'地块.计数(格.X == 中心.X)'},{条件:'中心.一环.可垄断 > 0'},{条件:'中心.主奇观距离 < 4'}])
    assert.match(plan(sites,patch,true,2),/错误/);
  assert.ok(read(plan(maps,{地图种子:'392215087',第二奇观:'乞力马扎罗山',条件:'奇观间距 == 14 && 第二奇观.存在'})).length);
  for(const patch of [{条件:'距离 < 4'},{评分:'主奇观.存在'},{条件:'主奇观.一环.不存在 > 1'},
    {评分:'1/0'},{条件:'true &&'},{条件:'('.repeat(40)+'true'+')'.repeat(40)},
    {气温:'随意'},{奇观池:'指定'},{地图种子:'0+0'},{评分:'全图.可垄断',垄断与公司:'关闭'},
    {第二奇观:'百内国家公园'},{条件:'主奇观.0环.丘陵 == 0'},{资源:'稀少,标准'}])
    assert.match(plan(maps,patch,true,2),/错误/);
  for (const patch of [{尺寸:'小',随机AI:10},{玩家:'不存在'},{随机AI:'9,9'},{游戏种子:'3+100001'},{城邦:'25'}])
    assert.match(plan(open,patch,true,2),/错误/);
  for(const invalid of [open.replace('SeedLab/1','SeedLab/2'),open+'\n气温 = 标准',open+'\n命令 = 无',open.replace(/气温 = .*\n/,'')])
    assert.match(plan(invalid,{},true,2),/错误/);
  console.log('完整方案、条件与评分、缺失值、分层缓存、席位、全图和输入校验通过。');
} finally {
  if(fs.existsSync(input)) fs.unlinkSync(input);
  fs.rmdirSync(cwd);
}
