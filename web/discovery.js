'use strict';
const $ = id => document.getElementById(id);
const form = $('config');
const fields = form.elements;
const labels = {temperature:'气温', world_age:'世界年龄', rainfall:'降雨', sea:'海平面', resources:'资源', start:'起始位置', ley:'地脉'};
const names = {idle:'未启动', waiting:'等待 Mac 重连', history:'历史样本 · 只读', running:'统计中', stopping:'正在暂停', paused:'已暂停', complete:'已完成'};
const metrics = ['粮食', '生产力', '金币', '科技', '文化', '信仰'];
const biomes = ['海洋', '海岸', '草原', '平原', '沙漠', '冻土', '雪地'];
const features = ['', '火山', '泛滥平原', '冰', '沼泽', '雨林', '森林', '礁石', '绿洲', '地热裂缝'];
const wonderName = id => config.wonders?.[id] || `奇观 ${id}`;
const yieldText = (values, plus = '') => values.map((v, i) => v ? `${plus}${v} ${metrics[i]}` : '').filter(Boolean).join(' · ') || '无产出';
const fmt = value => value.toLocaleString('zh-CN');
const sum = values => values.reduce((a, b) => a + b, 0);
const percent = (n, total) => !total ? '—' : n && n / total < .0001 ? '<0.01%' : (100 * n / total).toFixed(2) + '%';
const gib = n => (n / 2**30).toFixed(1) + ' GiB';
const optionName = (key, value) => [...fields[key].options].find(o => Number(o.value) === value).text;
const title = spec => optionName('script', spec.script) + ' · ' + optionName('size', spec.size);
const history = id => id.startsWith('report-') || id.startsWith('archive-');
const running = () => current.id && current.active === current.id;
const scope = () => document.querySelector('[name=scope]:checked').value;
let integration, config, current, selected = '', board = 0, threshold = null, busy = false;
let wonder = -1;
const wonderMetric = new Set();
const wonderBoard = () => Object.values(config.wonderBoards || {}).includes(board);
const boardTitle = () => current.wonder > 0 ? `${wonderName(current.wonder)} · ${config.boards[board]}` : config.boards[board];
let timer, revision = 0, toastTimer, lastMenu, lastRows, lastBars;

async function api(path, body) {
  const response = await fetch('/api/' + path, body ? {
    method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(body)
  } : {});
  const result = await response.json();
  if (!response.ok) throw new Error(result.error || '服务请求失败');
  return result;
}

function alertText(message) {
  $('alert').hidden = !message;
  $('alert').textContent = message;
}

function toast(message) {
  clearTimeout(toastTimer);
  $('toast').hidden = false;
  $('toast').textContent = message;
  toastTimer = setTimeout(() => $('toast').hidden = true, 1800);
}

function fill(spec) {
  for (const key of Object.keys(config.defaults)) fields[key].value = spec[key] ?? 10000;
  fields.mode.value = spec.count == null ? 'continuous' : 'fixed';
}

function readSpec() {
  const spec = {};
  for (const key of Object.keys(config.defaults)) spec[key] = Number(fields[key].value);
  if (fields.mode.value === 'continuous') spec.count = null;
  return spec;
}

function canResume() {
  const spec = readSpec();
  return current.status === 'paused' && Object.keys(spec).every(key => spec[key] === current.spec[key]);
}

function unusedClimate(id) {
  const script = config.scriptKeys?.[id] ?? (Number(id)===2 ? 'highlands' : '');
  return {highlands:['world_age','sea'],sevenseas:['sea'],inlandsea:['sea','rainfall'],
    tiltedaxis:['temperature'],shuffle:['world_age','sea','temperature','rainfall']}[script] || [];
}
function controls() {
  // 保留未生效选项的数值，切回其他地图或续跑时不改变原配置。
  const ignored = unusedClimate(fields.script.value);
  for (const key of ['world_age','sea','temperature','rainfall']) fields[key].disabled = ignored.includes(key);
  const continuous = fields.mode.value === 'continuous';
  $('limit').hidden = continuous;
  fields.count.disabled = continuous;
  const locked = busy || !!current.active;
  $('settings').disabled = locked;
  $('reset').disabled = locked;
  $('tasks').disabled = busy || !current.id;
  $('active').hidden = !current.active || running();
  $('startBtn').disabled = locked || current.stream?.online === false;
  $('pauseBtn').disabled = busy || !running() || current.status === 'stopping';
  $('startBtn').querySelector('span').textContent = running() ? (current.status === 'waiting' ? '等待连接' : '统计中') : canResume() ? '继续统计' :
    current.id && !history(current.id) ? '新建统计' : '开始统计';
  $('hint').textContent = current.active ? (running() ? '后台按已提交方案运行，关闭页面不会暂停。' : '另一任务正在统计，返回运行任务可暂停。') :
    canResume() ? `从地图种子 ${current.next} 继续已保存的方案，不应用未提交的草稿。` :
    current.status === 'history' ? '旧版记录只读。切换到统计方案，选择示例或粘贴程序后新建。' :
    '新任务独立保存，只执行方案声明的统计。请先检查方案，再开始。';
  streamInfo();
  if (ignored.length) $('hint').textContent += ` 本地图不使用${ignored.map(k=>labels[k]).join('、')}设置。`;
}

function streamInfo() {
  const node = current.stream;
  if (!node) return;
  document.title = 'Mac 分布式探索 · SeedLab';
  $('remoteNode').hidden = false;
  $('linkStatus').textContent = node.online ? '已连接' : '离线';
  $('linkStatus').dataset.status = node.online ? 'running' : 'paused';
  $('diskLabel').textContent = `Windows ${node.drive} 可用空间`;
  $('diskHelp').textContent = `每 ${node.block} 张提交一批，低于 ${gib(node.reserve)} 自动暂停。`;
  if (node.readOnly) {
    $('hint').textContent = '历史引擎记录只读。可查看榜单，或从下一张种子新建统计。';
  } else if (!node.online) {
    $('hint').textContent = current.active ? '进度已保留，Mac 重连后自动接续。点击暂停可取消自动接续。' :
      'Mac 离线，仍可查看已保存的记录。请检查分布式启动窗口中的连接提示。';
  } else if (running()) {
    $('hint').textContent = 'Mac 计算，Windows 保存。进度只计入已写入磁盘的地图。关闭页面不影响运行。';
  }
}

function updateMenu() {
  const stamp = JSON.stringify([current.active, current.tasks, current.titles]);
  if (lastMenu !== stamp) {
    lastMenu = stamp;
    const menu = $('tasks');
    menu.replaceChildren();
    for (const id of Object.keys(current.tasks).sort().reverse()) {
      const spec = current.tasks[id];
      const date = id.slice(9, 11) + '/' + id.slice(11, 13) + ' ' + id.slice(14, 16) + ':' + id.slice(16, 18) + ':' + id.slice(18,20);
      const prefix = id.startsWith('archive-') ? `归档 ${fmt(spec.count)} 张` : history(id) ? '历史样本' : (current.active === id ? '运行中 · ' : '') + date;
      const name = current.titles?.[id];
      menu.add(new Option(`${name ? name+' · ' : ''}${prefix} · ${title(spec)}${history(id) ? '' : ' · ' + spec.first}`, id));
    }
    if (!menu.options.length) menu.add(new Option('暂无统计记录', ''));
  }
  $('tasks').value = current.id;
}

function updateWonder() {
  const menu = $('wonder');
  menu.hidden = !wonderBoard() || !current.wonderChoices;
  if (menu.hidden) return;
  // 保持用户的奇观选择，不随每一批样本中出现次数的变化自动跳榜。
  if (current.wonder > 0) wonder = current.wonder;
  const ids = Object.keys(current.wonderChoices).map(Number);
  if (wonder > 0 && !ids.includes(wonder)) ids.push(wonder);
  const cross = board !== config.wonderBoards.wood;
  const key = `${cross}/${ids.join(',')}`;
  if (menu.dataset.key !== key) {
    menu.dataset.key = key;
    menu.replaceChildren();
    if (cross) menu.add(new Option('全部奇观对照', 0));
    if (!ids.length) menu.add(new Option('等待受益格', -1));
    for (const id of ids) menu.add(new Option(wonderName(id), id));
  }
  menu.value = String(wonder);
  menu.disabled = !ids.length;
}

function summary() {
  const {id, stats, spec, done, next, elapsed, status, free, rate} = current;
  const archived = history(id);
  $('title').textContent = id ? title(spec) : '地图统计';
  $('status').dataset.status = status === 'waiting' ? 'paused' : status;
  $('status').textContent = current.stopped ? '已命中目标' : names[status];
  $('progress').textContent = !id ? '配置后开始运行' : spec.count == null ? `持续统计 · 已处理 ${fmt(done)} 张` :
    `${fmt(done)} / ${fmt(spec.count)} 张 · ${percent(done, spec.count)}`;
  $('params').textContent = id ? Object.entries(labels).filter(([key])=>!unusedClimate(spec.script).includes(key)).map(([key, label]) => label + ' ' + optionName(key, spec[key])).join('　') : '未生成地图。选择统计配置，或从右上角切换历史记录。';
  if (current.stopped) $('progress').textContent = `按方案结束 · 已处理 ${fmt(done)} 张`;
  $('track').hidden = archived || !spec.count || current.stopped;
  $('track').firstElementChild.style.width = spec.count ? 100 * done / spec.count + '%' : '0';
  $('valid').textContent = fmt(stats.valid);
  $('storageLabel').textContent = id && !current.storage ? '累计可坐城址' : '存储策略';
  $('centers').textContent = current.storage || (id ? fmt(stats.centers) : '—');
  // 专项分析有各自的分母，不显示上一个基础榜的适用数或候选数。
  const basic = id && !current.storage && (!config.analysis || ($('insights').hidden && $('customStats').hidden));
  if (archived) {
    $('speedLabel').textContent = basic ? '本榜候选数' : '每图平均可坐城址';
    $('rate').textContent = basic ? fmt(sum(stats.candidates[board])) : stats.valid ? fmt(Math.round(stats.centers / stats.valid)) : '—';
  } else {
    $('speedLabel').textContent = running() ? '实时速度 · 张/秒' : '平均速度 · 张/秒';
    $('rate').textContent = running() ? fmt(rate) : elapsed ? fmt(Math.round(done / elapsed)) : '—';
  }
  const ended = archived || status === 'complete';
  $('nextLabel').textContent = ended ? '末张地图种子' : '下一地图种子';
  $('next').textContent = !id || current.custom ? '—' : ended ? (next - 1) | 0 : next;
  const eligible = basic ? `本榜适用 ${fmt(sum(stats.maps[board]))}　不适用 ${fmt(stats.missing[board])}　` : '';
  $('quality').textContent = `${eligible}失败 ${fmt(stats.failed)}　重复 ${fmt(stats.duplicates)}`;
  const duration = [elapsed / 3600, elapsed / 60 % 60, elapsed % 60]
    .map(t => String(Math.floor(t)).padStart(2,'0')).join(':');
  $('runtime').textContent = current.archive ? `只读归档 · 地图种子 ${spec.first} 至 ${(next-1)|0}` : archived ? (current.custom ? 'dev-full · 指定种子清单' : `dev-full · 地图种子 ${spec.first} 至 ${(next-1)|0}`) :
    id ? `${spec.threads} 线程 · ${duration} · ${current.stream ? '压缩库' : '数据库'} ${(current.bytes / 2**20).toFixed(1)} MiB` : '';
  $('free').textContent = gib(free);
}

function boardMeta() {
  const w = config.wonderBoards;
  if (board === w?.total) return ['受益陆格', '按受益陆格的开局可见六项产出之和排名，不提前揭示战略资源', '六项和', '受益格产出 · 含奇观加成'];
  if (board === w?.food) return ['受益陆格', '仅看获得奇观加成的陆格，按粮食与生产力之和排名', '粮锤', '受益格产出 · 含奇观加成'];
  if (board === w?.three) return ['奇观', '同一奇观受益陆格中粮锤最高的三格之和，不要求同一城址', '粮锤', '三格合计 · 含奇观加成'];
  if (board === w?.wood) return ['奇观', '只比较同种奇观的森林丘陵和雨林丘陵数量。分母是实际受益陆格数。', '林丘 / 受益格', '最肥单格 · 所有受益格均值'];
  if (board === 0) return ['奇观', '旧版仅统计奇观周围林丘，不区分是否有相邻产出', '林丘数', '自然奇观 · 邻接陆地'];
  if (board === 1) return ['奇观对', '两座奇观最近占格间的六角距离，越小越好', '间距', '自然奇观组合'];
  if (board <= 8) return ['陆格', '普通陆格可见裸产出，不提前揭示战略资源', '产出', '同格可见产出'];
  if (board === 10) return ['城址', '城址一至三环内陆地奢侈品的份数，不含中心格', '奢侈份数', '三环奢侈品'];
  return ['城址', (board >= 11 ? `三环奢侈${board === 14 ? '至少 3' : '恰好 ' + (board - 11)} 份，` : '') + '前两环最佳三格粮食与生产力之和', '粮锤', '同址三环奢侈品'];
}

function distribution() {
  // 旧榜图表的 ResizeObserver 在隐藏时也会触发；方案任务没有这些直方图。
  if (!current?.id || current.storage) return;
  const stats = current.stats, group = scope(), hist = stats[group][board];
  const total = sum(hist), [kind, description] = boardMeta();
  const units = group === 'maps' ? '张地图' : `个${kind}`;
  $('scopeHint').textContent = description;
  const plot = $('plot');
  if (!total) {
    lastBars = null;
    plot.innerHTML = '<div class="empty">暂无适用样本</div>';
    $('frequency').textContent = '—';
    return;
  }
  const first = hist.findIndex(v => v > 0), last = hist.findLastIndex(v => v > 0);
  const length = last - first + 1, max = Math.max(...hist);
  const target = threshold ?? (board === 1 ? first : last);
  const step = Math.max(1, Math.ceil(length * 25 / Math.max(200, plot.clientWidth)));
  const bars = [];
  let reached = 0;
  for (let i = first; i <= last; i++) {
    const count = hist[i], picked = board === 1 ? i <= target : i >= target;
    if (picked) reached += count;
    const label = `数值 ${i}：${fmt(count)} ${units}（${percent(count, total)}）`;
    const text = (i - first) % step === 0 || i === target;
    const height = count ? `max(3px,${100 * count / max}%)` : '0px';
    bars.push(`<button class="bar${picked ? ' picked' : ''}" type="button" data-value="${i}" aria-label="${label}" aria-pressed="${i === target}" title="${label}" style="--h:${height}">
      <i></i><small>${text ? i : ''}</small><b>${count && length * (String(count).length * 8 + 10) < plot.clientWidth ? fmt(count) : ''}</b></button>`);
  }
  const html = bars.join('');
  if (lastBars !== html) {
    plot.innerHTML = html;
    lastBars = html;
  }
  $('frequency').innerHTML = `<span>${board === 1 ? '≤' : '≥'} ${target}　<strong>${fmt(reached)} / ${fmt(total)} ${units} · ${percent(reached,total)}</strong></span><span class="hint">点击柱形切换阈值</span>`;
}

function joint() {
  const {valid, joint} = current.stats;
  const ok = $('food').validity.valid && $('lux').validity.valid;
  const count = ok ? sum((joint[$('lux').valueAsNumber] || []).slice($('food').valueAsNumber)) : 0;
  $('fraction').textContent = ok ? percent(count, valid) : '—';
  $('hits').textContent = ok ? `${fmt(count)} / ${fmt(valid)} 张地图` : '请输入有效下限';
  $('ring').style.setProperty('--pct', (valid ? 100 * count / valid : 0) + '%');
}

function wonderDetail(row, opened) {
  const {wonder, tiles} = row.detail;
  const {wood, three, food} = config.wonderBoards;
  const [first, , second, third] = row.position;
  const chosen = board === three ? [first, second, third] : [first];
  const selected = t => board === wood ? t.hill && [5,6].includes(t.feature) : chosen.includes(t.index);
  const score = t => board === food || board === three ? t.visible[0] + t.visible[1] : sum(t.visible);
  // 林丘数不代表产出；林丘榜也展示全部受益格里产出最高的一格，明细另标林丘。
  const sorted = [...tiles].sort((a,b) => (board !== wood && selected(b) - selected(a)) ||
    score(b) - score(a) || a.index - b.index);
  const picked = board === three ? sorted.slice(0,3) : sorted.slice(0,1);
  const combined = key => metrics.map((_,k) => sum(picked.map(t => t[key][k])));
  const place = t => [biomes[t.biome] + (t.hill ? '丘陵' : ''), features[t.feature],
    t.resource >= 0 ? config.resources?.[t.resource] || `资源 ${t.resource}` : ''].filter(Boolean).join(' · ');
  const coords = t => `${t.index % row.width}, ${Math.floor(t.index / row.width)}`;
  const box = document.createElement('details');
  box.className = 'benefits';
  box.open = opened;
  box.dataset.key = `${current.id}/${board}/${row.seed}`;
  const summary = document.createElement('summary');
  const subtitle = board === three ? '三格合计' : board === wood ? `最佳受益格 ${coords(picked[0])}` : place(picked[0]);
  summary.append(`${wonderName(wonder)} · ${subtitle}`);
  const line = (parent, tag, text) => {
    const node = document.createElement(tag);
    node.textContent = text;
    parent.append(node);
  };
  line(summary, 'strong', yieldText(combined('visible')));
  line(summary, 'small', '其中奇观 ' + yieldText(combined('bonus'), '+'));
  const mean = sum(tiles.map(t => t.visible[0] + t.visible[1])) / tiles.length;
  const perTile = sum(tiles.map(t => sum(t.visible))) / tiles.length;
  line(summary, 'small', `每格平均 ${mean.toFixed(2)} 粮锤 · 六项合计均值 ${perTile.toFixed(2)}`);
  line(summary, 'span', `林丘 ${row.detail.wood} / ${tiles.length} 受益格 · 逐格明细`);
  box.append(summary);
  for (const t of sorted) {
    const item = document.createElement('div');
    if (selected(t)) item.className = 'selected';
    line(item, 'b', `${coords(t)}　${place(t)}`);
    line(item, 'p', yieldText(t.visible));
    line(item, 'small', `相邻 ${t.contacts} 格 · 其中奇观 ${yieldText(t.bonus, '+')}`);
    box.append(item);
  }
  return box;
}

function detail(row) {
  const d = row.detail;
  if (board === 0) return `${wonderName(d[0])} · ${d[2]} 陆格 / ${d[3]} 丘陵`;
  if (board === 1) return `${wonderName(d[0])} × ${wonderName(d[1])}`;
  if (board <= 8) return yieldText(d);
  const luxuries = new Map();
  for (const id of d) luxuries.set(id, (luxuries.get(id) || 0) + 1);
  return [...luxuries].map(([id,n]) => (config.resources?.[id] || `资源 ${id}`) + ' ×' + n).join(' · ') || '无奢侈品';
}

function ranks() {
  const {top, stats} = current;
  const total = sum(stats.maps[board]);
  const [, , unit, detailTitle] = boardMeta();
  $('rankTitle').textContent = boardTitle() + ' · 种子榜';
  $('k').textContent = 'TOP ' + config.top;
  $('rankHint').textContent = total ? `每图取${board === 1 ? '最小' : '最大'}值 · 点种子复制，点坐标看图` : '每图最多入榜一次';
  $('unit').textContent = unit;
  $('detailTitle').textContent = detailTitle;
  const stamp = JSON.stringify([current.id, board, current.wonder, total, stats.valid, top]);
  if (stamp === lastRows) return;
  lastRows = stamp;
  const rows = $('rows');
  if (!top.length) {
    rows.innerHTML = '<tr><td class="empty" colspan="6">本榜暂时没有结果</td></tr>';
    return;
  }
  const opened = new Set([...rows.querySelectorAll('details[open]')].map(box => box.dataset.key));
  rows.replaceChildren(...top.map((row, i) => {
    const tr = document.createElement('tr');
    const better = row.atLeastAsGood;
    const coords = row.xy.join(', ') + (board === 1 ? ` ↔ ${row.position[1] % row.width}, ${Math.floor(row.position[1] / row.width)}` : '');
    tr.innerHTML = `<td><span>${i+1}</span></td>
      <td><button data-seed="${row.seed}" aria-label="复制地图种子 ${row.seed}">${row.seed}<svg class="icon"><use href="#copy"/></svg></button></td>
      <td title="本图并列 ${fmt(row.ties)} 个位置">${row.value}</td><td>${coords}</td><td></td>
      <td title="${fmt(better)} / ${fmt(total)} 张地图">${fmt(better)} 张<small>${percent(better, total)}</small></td>`;
    const score = document.createElement('small');
    score.className = 'rareNote';
    score.textContent = `榜内 ${Math.log10(total / better).toFixed(2)}` +
      (total !== stats.valid ? ` · 全图 ${Math.log10(stats.valid / better).toFixed(2)}` : '');
    score.title = '稀有度 = −log₁₀(达到或更好的比例)。榜内以本榜适用地图为分母，全图以同配置有效地图为分母。';
    tr.cells[5].append(score);
    if (row.detail.tiles) {
      tr.cells[4].append(wonderDetail(row, opened.has(`${current.id}/${board}/${row.seed}`)));
      if (board === config.wonderBoards.wood) {
        const count = row.detail.tiles.length;
        tr.cells[2].textContent = `${row.value} / ${count}`;
        const ratio = document.createElement('small');
        ratio.textContent = percent(row.value, count);
        tr.cells[2].append(ratio);
      }
      if (board === config.wonderBoards.three) {
        tr.cells[3].className = 'coordinates';
        tr.cells[3].textContent = [row.position[0], ...row.position.slice(2)].map(j => `${j % row.width}, ${Math.floor(j / row.width)}`).join('\n');
      }
    } else tr.cells[4].textContent = detail(row);
    return tr;
  }));
  // 坐标列可能是单格、双奇观或多行组合，由小地图保留原始坐标文本。
  top.forEach((row, i) => minimap.attach(rows.rows[i].cells[3], current.id, row, board, config));
}

async function refresh() {
  clearTimeout(timer);
  const version = ++revision;
  try {
    const query = new URLSearchParams({id:selected, board});
    if (wonderBoard()) query.set('wonder', wonder);
    const result = await api(`state?${query}`);
    if (version !== revision) return;
    if (current?.id !== result.id) {
      const spec = {...result.spec};
      // 已完成区间默认接着下一张开始，独立建库，不重复上次样本。
      if (history(result.id)) spec.count = null;
      if (!result.custom && ['history','complete'].includes(result.status)) spec.first = result.next;
      fill(spec);
      threshold = null;
      document.querySelector('.rankings .scroll').scrollTop = 0;
    }
    if (current?.id === result.id && current.status !== 'complete' && result.status === 'complete') {
      fields.first.value = result.next;
    }
    if (current?.archive !== result.archive) {
      for (const opt of $('board').options) opt.hidden = opt.disabled = !!result.archive && wonderMetric.has(+opt.value);
      $('archiveNote').hidden = !result.archive;
    }
    board = result.board;
    $('board').value = board;
    current = result;
    integration?.update(result);
    selected = result.id;
    updateMenu();
    updateWonder();
    controls();
    summary();
    if (current.id && !current.storage) {
      distribution();
      joint();
      ranks();
    }
    alertText(result.error);
    if (config.analysis) insights.update(current);
  } catch (e) {
    if (version !== revision) return;
    if (selected && e.message === '任务不存在') {
      // 旧链接可能来自已移走的任务库。回到默认记录，避免永久请求已失效的编号。
      selected = '';
      return refresh();
    }
    alertText('统计服务连接异常：' + e.message + '，将自动重试。');
  } finally {
    if (version === revision) timer = setTimeout(refresh, current?.active ? 1000 : 5000);
  }
}

async function action(name, body) {
  if (busy) return;
  busy = true;
  revision++;
  clearTimeout(timer);
  controls();
  let message;
  try {
    selected = (await api(name, body)).id;
  } catch (e) {
    message = e.message;
  } finally {
    busy = false;
    await refresh();
    if (message) toast(message);
  }
}

async function init() {
  config = await api('config');
  if (config.uiOrigin && window.parent!==window) integration=(await import('/discovery-bridge.js')).connect(config);
  if (config.uiOrigin && window.parent===window) {
    const link = document.createElement('a');
    link.className = 'link';
    link.textContent = '返回主工程 ↗';
    link.title = '普通筛选、统计筛选和查出生点';
    link.href = config.uiOrigin + '/' + location.search + '#stats';
    link.onclick = () => { link.href = config.uiOrigin + '/' + location.search + '#stats'; };
    document.querySelector('header .brand').append(link);
  }
  // 旧服务没有地图名录，沿用页面内的千湖和盘古大陆，不向旧探针发送新编号。
  if (config.randomRain) fields.rainfall.add(new Option('随机', 4));
  if (config.scripts) fields.script.replaceChildren(...config.scripts.map((name, i) => new Option(name, i)));
  // 旧服务仍可查看原来的地形榜，不把没有逐格数据的旧样本冒充新版统计。
  const w = config.wonderBoards;
  const first = w ? [w.total, w.food, w.three, w.wood] : [];
  const order = [...first, ...config.boards.keys()].filter((v,i,a) => a.indexOf(v) === i);
  board = order[0];
  first.forEach(i => wonderMetric.add(i));
  if (config.analysis) {
    const params = new URLSearchParams(location.search);
    selected = params.get('id') || '';
    insights.init(params.get('view'));
  }
  for (const i of order) $('board').add(new Option(config.boards[i], i));
  form.onsubmit = e => {
    e.preventDefault();
    if (!current || current.active) return;
    if (canResume()) action('resume', {id:current.id});
    else if (!$('customStats').hidden) statistics.start();
    else insights.openProgram();
  };
  $('pauseBtn').onclick = () => action('pause', {id:current.id});
  $('reset').onclick = () => { fill(config.defaults); controls(); };
  form.oninput = controls;
  $('tasks').onchange = e => { selected = e.target.value; wonder = -1; refresh(); };
  $('active').onclick = () => { selected = current.active; wonder = -1; refresh(); };
  $('board').onchange = e => {
    board = Number(e.target.value);
    if (board === config.wonderBoards?.wood && !wonder) wonder = -1;
    threshold = null;
    document.querySelector('.rankings .scroll').scrollTop = 0;
    refresh();
  };
  $('wonder').onchange = e => {
    wonder = Number(e.target.value);
    threshold = null;
    document.querySelector('.rankings .scroll').scrollTop = 0;
    refresh();
  };
  document.querySelectorAll('[name=scope]').forEach(radio => radio.onchange = () => { threshold = null; distribution(); });
  $('plot').onclick = e => {
    const target = e.target.closest('[data-value]');
    if (!target) return;
    threshold = Number(target.dataset.value);
    distribution();
  };
  $('food').oninput = $('lux').oninput = joint;
  document.querySelector('.results').addEventListener('click', async e => {
    const button = e.target.closest('[data-seed]');
    if (!button) return;
    try {
      await navigator.clipboard.writeText(button.dataset.seed);
      toast('已复制地图种子 ' + button.dataset.seed);
    } catch {
      window.prompt('请手动复制地图种子', button.dataset.seed);
    }
  });
  await refresh();
  new ResizeObserver(() => { if (current) distribution(); }).observe($('plot'));
}
init().catch(e => alertText('初始化失败，请刷新重试：' + e.message));
