const fs = require('node:fs');
const path = require('node:path');
// 可选的离线数据转换。仅读取便携版三张表，构建和运行均不依赖该目录。
const root = path.resolve(process.argv[2] || path.join(__dirname, '../../Civ6SeedLab-Portable/core'));
const read = name => fs.readFileSync(path.join(root, name), 'utf8');
const names = JSON.parse(read('names.json'));
const {orderedLeaders: leaders, duplicates} = JSON.parse(read('leader-pool.json'));
const [civilizations, rules] = JSON.parse(read('engine.js').match(/const \[civNames,biasRules\]=(.*);/)[1]);
const keys = Object.keys(leaders), civs = Object.keys(civilizations).sort();
const lines = ['#pragma once', '#include "seedlab.hpp"', '', '// 由 tools/leader-data.cjs 生成。文明按键名排序，领袖保留抽签顺序。',
    'namespace seedlab::data {', 'struct Bias { int tier, channel, value; };',
    'struct Civilization { std::string_view key, name; int first, count; };',
    'inline constexpr Bias biases[] = {'];
for (const id of civs) {
    if (rules[id].length) lines.push(`    // ${civilizations[id]}`);
    for (const triple of rules[id]) {
        if (triple.length !== 3 || !triple.every(Number.isInteger)) throw Error(id);
        lines.push(`    {${triple.join(', ')}},`);
    }
}
lines.push('};', 'inline constexpr Civilization civs[] = {');
let offset = 0;
for (const id of civs) {
    lines.push(`    {"${id}", "${civilizations[id]}", ${offset}, ${rules[id].length}},`);
    offset += rules[id].length;
}
lines.push('};', 'inline constexpr Leader pool[] = {');
for (const key of keys) {
    const c = civs.indexOf(leaders[key]);
    if (!names[key] || c < 0) throw Error(key);
    lines.push(`    {"${key}", "${names[key]}", civs[${c}].key, civs[${c}].name},`);
}
lines.push('};', 'inline constexpr int civilization_index[] = {');
for (let i = 0; i < keys.length; i+=16)
    lines.push(`    ${keys.slice(i,i+16).map(key=>civs.indexOf(leaders[key])).join(', ')},`);
lines.push('};', 'inline constexpr int conflicts[][2] = {');
for (const pair of duplicates) {
    if (pair.length !== 2 || !pair.every(key => keys.includes(key))) throw Error(pair.join(','));
    lines.push(`    {${pair.map(key => keys.indexOf(key)).join(', ')}},`);
}
lines.push('};', '} // 命名空间 seedlab::data', '');
fs.writeFileSync(path.join(__dirname, '../src/leader_data.hpp'), lines.join('\n'));
