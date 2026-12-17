'use strict';
// 可选对照。只读本机历史样本，不将存档或游戏文件放进仓库。
const {execFileSync} = require('node:child_process');
const {inflateSync} = require('node:zlib');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const suffix = process.platform === 'win32' ? '.exe' : '';
const probe = process.env.SEEDLAB_PROBE || path.resolve(__dirname, '../build/probe' + suffix);
const startsProbe = path.join(path.dirname(probe), 'starts_probe' + suffix);
const folder = path.resolve(process.argv[2] || path.join(__dirname, '../../Civ6SeedLab/offline'));

// 探针格式见 tests/probe.cpp。天然资源终点有 13+5 个计数和两个随机状态。
function readMap(options, seed, n) {
  const data = execFileSync(probe, [...options, 'pangaea'].map(String), {input:`${seed}\n`});
  let pos = (13 + 5 + 2) * 4;
  function layer(size = n) {
    const result = data.subarray(pos, pos + size);
    assert.equal(result.length, size);
    pos += size;
    return result;
  }
  layer(); // 低地
  const goods = layer(), land = layer(), height = layer(), biome = layer(), feature = layer();
  layer(4 * n); // 湖泊、河岸、淡水、大陆边界
  const wonder = layer();
  layer(2 * n); // 大陆编号
  return {goods, land, height, biome, feature, wonder, rivers:layer(3 * n)};
}

// 按启动参数重新抽取领袖和分配位置。存档内的坐标只用作断言。
function readStart(options, sample, n) {
  const config = [sample.seed, sample.gameSeed, 'LAURIER', 6, 12];
  const input = `${options.join(' ')}\n${config.join(' ')}\n`;
  const data = execFileSync(startsProbe, ['pangaea'], {input});
  let pos = 0;
  function word() { const value = data.readInt32LE(pos); pos += 4; return value; }
  function skip(width) { const length = word(); pos += length * width; }
  const list = () => Array.from({length:word()}, word);
  skip(4); skip(1); skip(2); skip(2); skip(4); skip(4); // 名单、资源、资格、肥力、陆地位置、回退
  word(); skip(1); word(); word(); // 海洋席位、准备资源和两个随机状态
  const seats = list();
  word(); word(); word(); skip(2); skip(2); // 同分数、随机状态、调用数、城邦资格和肥力
  const minors = list();
  skip(4); // 城邦回退
  const length = word();
  assert.ok(length >= n && pos + length === data.length);
  return {seats, minors, goods:data.subarray(pos, pos + n)};
}

for (const [file, seed] of [['regression', -1143593355], ['historical', -1670298166]]) {
  const data = JSON.parse(fs.readFileSync(path.join(folder, file + '.json'), 'utf8'));
  const sample = data.find(x => x.seed === seed && x.opts.script === 'Pangaea');
  assert.ok(sample, `${file}.json 中缺少盘古样本 ${seed}`);
  const {size, temperature, worldAge, rainfall, sea, resources, start, ley} = sample.opts;
  const options = [size, temperature, worldAge, rainfall, sea, resources, start, Number(!!ley)];
  const edited = file === 'regression';
  const n = edited ? 4536 : 6996;
  const actual = inflateSync(Buffer.from(sample.cells, 'base64'));
  assert.equal(actual.length, (edited ? 7 : 5) * n);
  const map = readMap(options, seed, n);
  const diff = {land:0, terrain:0, feature:0, actualWonders:0, predictedWonders:0, matchedWonders:0,
    riverEdges:0, riverDiff:0};
  for (let i = 0; i < n; i++) {
    const b = actual[i], f = actual[n + i], id = f >= 64 ? f - 64 : 0;
    diff.land += Number(map.land[i] !== Number((b & 7) >= 2));
    diff.terrain += Number(map.biome[i] + 8 * map.height[i] !== b);
    diff.actualWonders += Number(id > 0);
    diff.predictedWonders += Number(map.wonder[i] > 0);
    diff.matchedWonders += Number(id > 0 && id === map.wonder[i]);
    if ((map.wonder[i] ? 64 + map.wonder[i] : map.feature[i]) === f) continue;
    diff.feature++;
    // 编辑档仅允许额外的奇观。第 5 回合样本仅允许树林或雨林在存档中消失。
    assert.ok(edited ? id && !map.wonder[i] : !f && [5, 6].includes(map.feature[i]),
      `${seed} 出现未解释的地貌差异，地块 ${i}`);
  }
  for (let i = 0; i < 3 * n; i++) {
    const flow = actual[(edited ? 3 : 2) * n + i];
    diff.riverEdges += Number(flow !== 255);
    diff.riverDiff += Number(map.rivers[i] !== flow);
  }
  assert.equal(diff.land, 0);
  assert.equal(diff.terrain, 0);
  assert.equal(diff.riverDiff, 0);
  assert.equal(diff.riverEdges, edited ? 569 : 839);
  assert.equal(diff.actualWonders, edited ? 21 : 15);
  assert.equal(diff.predictedWonders, edited ? 12 : 15);
  assert.equal(diff.matchedWonders, diff.predictedWonders);
  if (edited) {
    assert.equal(diff.feature, 9);
    const replay = readStart(options, sample, n);
    const toTile = ([x, y]) => y * 84 + x;
    assert.deepEqual(replay.seats, sample.starts.map(toTile));
    assert.deepEqual(replay.minors.sort((a, b) => a - b), sample.minors.map(toTile).sort((a, b) => a - b));
    diff.majorSeats = replay.seats.length;
    diff.cityLocations = replay.minors.length;
    diff.startResourceDiff = 0;
    for (let i = 0; i < n; i++) {
      if (replay.goods[i] === actual[6 * n + i]) continue;
      diff.startResourceDiff++;
      assert.ok(actual[n + i] === 64 + 45 && !map.wonder[i] && actual[6 * n + i] === 255,
        `额外的帕依提提之外存在开局资源差异，地块 ${i}`);
    }
    assert.equal(diff.startResourceDiff, 3);
  } else {
    assert.equal(sample.turn, 5);
    assert.ok(diff.feature <= 16);
  }
  console.log(seed, n, diff);
}
