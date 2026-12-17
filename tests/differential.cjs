'use strict';
const fs = require('node:fs');
const path = require('node:path');
const {spawnSync} = require('node:child_process');
const {isDeepStrictEqual} = require('node:util');
const root = path.resolve(__dirname, '..');
const core = path.resolve(process.env.SEEDLAB_CORE || path.join(root, '../Civ6SeedLab-Portable/core'));
const executable = process.env.SEEDLAB_PROBE || path.join(root, 'build', process.platform === 'win32' ? 'probe.exe' : 'probe');
const goods = process.argv.includes('--resources');
const script = process.argv.includes('--pangaea') ? 'Pangaea' : 'Lakes';
const full = script === 'Pangaea' || process.argv.includes('--full');
const count = Number(process.argv[2] || 64);
if (!Number.isSafeInteger(count) || count < 1) throw Error('首个参数应为每组地图数量');
function reference() {
  if (!full) return require(path.join(core, 'fast-engine.js'));
  // 仅在测试进程内截取同一终点，避免后续湖泊重算、绿洲和资源改写被比较的图层。
  if (goods) return require(path.join(core,'engine.js'));
  const text = fs.readFileSync(path.join(core, 'engine.js'), 'utf8');
  const marker = 'placeWonders(g,land,r,opts);waterBodies(g,land);';
  if (text.split(marker).length !== 2) throw Error('完整引擎的奇观阶段入口已变更');
  const local = {exports: {}};
  new Function('module', text.replace(marker, 'placeWonders(g,land,r,opts);return land;'))(local);
  return local.exports;
}
const E = reference();
const stages = ['plots','ridges','coasts','desert','afterCoasts','afterStamp','afterEdge',
  'afterVolcanoes','afterRivers','afterLakes','afterIce','afterFeatures','afterWonders','state'];
const cases = [[5,3,1,3,2],[3,2,2,2,2],[4,1,3,1,3],[5,2,1,3,1],[3,1,2,3,1],[4,3,3,2,2],
  [5,1,3,2,3],[3,3,1,1,3],[4,2,2,1,1]];
let random = 0x7a15e3ac, plots = 0, maps = 0;
for (const [index,cfg] of cases.entries()) {
  const resources = [3,2,1][index%3], startKind = [3,1,2][Math.floor(index/3)], ley = index%2 === 0;
  if (goods) cfg.push(resources,startKind,Number(ley));
  const [size, temperature, worldAge, rainfall, sea] = cfg;
  const q = E.generator({script, detail:true, size, temperature, worldAge, rainfall, sea,
    withResources:goods, withStarts:false, stopAtWonders:!goods, resources, start:startKind, ley});
  const {w,h,n} = q.geo;
  // 重复种子与极值穿插，覆盖同一个工作区的清空与复用。
  const seeds = [392215087, 1, 0, -1, 2147483647, -2147483648, -589877881, 392215087, 392215087];
  while (seeds.length < count) {
    random ^= random << 13; random ^= random >>> 17; random ^= random << 5;
    seeds.push(random | 0);
  }
  for (let start = 0; start < count; start += 32) {
    const batch = seeds.slice(start, Math.min(count, start+32));
    const res = spawnSync(executable, [...cfg.map(String),script], {input:batch.join('\n')+'\n', maxBuffer:8 << 20});
    if (res.error) throw res.error;
    if (res.status !== 0) throw Error(`探针退出码 ${res.status} ${res.stderr}`);
    const data = res.stdout;
    let pos = 0;
    const read = () => { const x = data.readUInt32LE(pos); pos += 4; return x; };
    const list = () => Array.from({length:read()}, read);
    for (const seed of batch) {
      const a = q.generate(seed), t = a.trace;
      const issues = [];
      function check(key, actual, expected) {
        if (!isDeepStrictEqual(actual,expected)) issues.push(`${key} C++=${JSON.stringify(actual)} JS=${JSON.stringify(expected)}`);
      }
      const current = goods ? stages.slice(0,-1) : stages;
      for (const key of current) check(key, read(), (key === 'coasts' ? t.ridges+t.coastalRolls : t[key]) >>> 0);
      if (goods) {
        const rng = new E.Stream(seed);
        for(let j=0;j<t.afterWonders;j++)rng.next(1);
        check('奇观阶段状态',read(),rng.s>>>0);
        for(const key of ['afterExtras','afterLux','afterWaterLux','afterStrat','afterResources','resourceState']) check(key, read(), t[key]>>>0);
      }
      for (const key of [...(goods?['lowland','resource']:[]),'land','elevation','biome','feature','lake','wet','fresh','boundary','wonder','continent','rivers']) {
        const layer = key === 'land' ? a : a[key];
        const expected = key==='resource' ? Buffer.from(layer) : Buffer.from(layer.buffer, layer.byteOffset, layer.byteLength);
        const bytes = data.subarray(pos, pos + expected.length);
        pos += expected.length;
        if (bytes.equals(expected)) continue;
        for (let i = 0; i < layer.length; ++i) {
          const val = key === 'continent' ? bytes.readInt16LE(2*i) : ['rivers','resource','lowland'].includes(key) ? bytes.readInt8(i) : bytes[i];
          if (val !== layer[i]) {
            const j = key === 'rivers' ? Math.floor(i/3) : i;
            check(`${key}[${i}] 格(${j%w},${Math.floor(j/w)})`, val, layer[i]);
            break;
          }
        }
      }
      check('大陆编号',list(),t.continentIds);
      check('火山',list(),a.volcanoes);
      check('奇观',Array.from({length:read()}, () => [read(),list()]),a.wonders.map(x=>[x.id,x.tiles]));
      if (issues.length) throw Error(`配置 ${cfg}，地图 ${seed}，组内序号 ${maps%count}\n${issues.join('\n')}`);
      maps++; plots += n;
    }
    if (pos !== data.length) throw Error(`数据长度不匹配 ${pos}/${data.length}`);
  }
  console.log(`${w}×${h} 参数 ${cfg.slice(1).join('/')}，通过 ${count} 张`);
}
console.log(`${script} ${full ? '完整' : '快速'}引擎${goods?'含天然资源':'至奇观'}逐格一致，合计 ${maps} 张，${plots} 格。`);
