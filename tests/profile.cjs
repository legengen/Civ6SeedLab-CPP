// 不对机器速度作假设，只检查计数、汇总、随机流和输出通道。
const assert = require('node:assert/strict');
const {spawnSync} = require('node:child_process');
const run = (...args) => spawnSync(process.argv[2], args, {encoding: 'utf8'});
function compare(map, end, ...options) {
    const args = ['bench', '--map', map, '--first', '-7', '--count', '17', '--warmup', '2', ...options];
    const baseline = run(...args);
    const measured = run(...args, '--profile', '--threads', '4');
    assert.equal(baseline.status, 0, baseline.stderr);
    assert.equal(measured.status, 0, measured.stderr);
    assert.equal(baseline.stderr, '');
    const a = JSON.parse(baseline.stdout), b = JSON.parse(measured.stdout);
    for (const key of ['checksum', 'count', 'wonders']) assert.equal(a[key], b[key]);
    const report = JSON.parse(measured.stderr);
    assert.equal(report.maps, 17);
    const stages = new Map(report.stages.map(s => [s.name, s]));
    assert.equal(stages.size, report.stages.length);
    for (const key of ['plots', 'climate', 'continents', 'volcanoes', 'rivers', 'lakes', 'cover', 'wonders'])
        assert.equal(stages.get(key).calls, report.maps, key);
    assert.equal(stages.has('tectonics'), map !== 'highlands');
    assert.equal(stages.has('resources'), end !== 'wonders');
    assert.equal(stages.has('starts'), end === 'starts');
    assert.equal(stages.get('water_bodies').calls, report.maps * (end === 'wonders' ? 1 : 2));
    const details = new Map(report.details.map(s => [s.name, s]));
    assert.equal(details.size, report.details.length);
    for (const key of ['extras', 'neighbors', 'lowlands', 'index', 'luxuries', 'strategics', 'bonus', 'cleanup'])
        assert.equal(details.get('resource_' + key)?.calls, end !== 'wonders' ? report.maps : undefined, key);
    for (const key of ['flags', 'fertility', 'regions', 'partition', 'choose', 'assign']) {
        const calls = ['regions', 'assign'].includes(key) ? 1 : 2;
        assert.equal(details.get('start_' + key)?.calls, end === 'starts' ? calls * report.maps : undefined, key);
    }
    for (const key of ['continent_split', 'continent_spread', 'continent_water',
                       'wonder_masks', 'wonder_shapes', 'wonder_place'])
        assert.equal(details.get(key)?.calls, report.maps, key);
    for (const key of ['river_scores', 'river_sources'])
        assert.equal(details.get(key)?.calls, map === 'highlands' ? undefined : report.maps, key);
    for (const prefix of ['resource', 'start', 'continent', 'river', 'wonder']) {
        const value = report.details.filter(s => s.name.startsWith(prefix + '_')).reduce((n, s) => n + s.ns, 0);
        assert.ok(value <= (stages.get(prefix + 's')?.ns ?? 0), prefix);
    }
    assert.equal(report.worker_ns, report.stages.reduce((sum, s) => sum + s.ns, 0));
    for (const s of report.stages) {
        if (s.name !== 'water_bodies') assert.equal(s.calls, report.maps, s.name);
        assert.ok(s.ns >= 0 && s.percent >= 0);
        assert.ok(Math.abs(s.us_per_map - s.ns / 1000 / report.maps) < .001);
        if (report.worker_ns) assert.ok(Math.abs(s.percent - 100 * s.ns / report.worker_ns) < .001);
    }
}
compare('lakes', 'wonders');
compare('highlands', 'resources', '--goods');
compare('lakes', 'starts', '--leader', 'QIN', '--game', '93300001');
assert.equal(run('inspect', '1', '--profile').status, 2);
const args = ['scan', '--count', '47', '--threads', '3', '--wonder', '15'];
const scan = run(...args, '--profile');
assert.equal(scan.status, 0, scan.stderr);
assert.equal(scan.stdout, run(...args).stdout);
const measured = JSON.parse(scan.stderr.trim().split('\n').at(-1));
assert.equal(measured.maps, 47);
assert.equal(measured.stages.find(s => s.name === 'wonders').calls, 47);
