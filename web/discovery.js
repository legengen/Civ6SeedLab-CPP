'use strict';
const $ = id => document.getElementById(id);
const form = $('config');
const fields = form.elements;
const labels = {temperature:'气温', world_age:'世界年龄', rainfall:'降雨', sea:'海平面', resources:'资源', start:'起始位置', ley:'地脉'};
const names = {idle:'未启动', history:'历史样本 · 只读', running:'统计中', stopping:'正在暂停', paused:'已暂停', complete:'已完成'};
const metrics = ['粮食', '生产力', '金币', '科技', '文化', '信仰'];
const fmt = value => value.toLocaleString('zh-CN');
const sum = values => values.reduce((a, b) => a + b, 0);
const percent = (n, total) => !total ? '—' : n && n / total < .0001 ? '<0.01%' : (100 * n / total).toFixed(2) + '%';
const gib = n => (n / 2**30).toFixed(1) + ' GiB';
const optionName = (key, value) => [...fields[key].options].find(o => Number(o.value) === value).text;
const title = spec => optionName('script', spec.script) + ' · ' + optionName('size', spec.size);
const history = id => id.startsWith('report-');
const running = () => current.id && current.active === current.id;
const scope = () => document.querySelector('[name=scope]:checked').value;
let config, current, selected = '', board = 0, threshold = null, busy = false;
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

function controls() {
  const continuous = fields.mode.value === 'continuous';
  $('limit').hidden = continuous;
  fields.count.disabled = continuous;
  const locked = busy || !!current.active;
  $('settings').disabled = locked;
  $('reset').disabled = locked;
  $('tasks').disabled = busy || !current.id;
  $('active').hidden = !current.active || running();
  $('startBtn').disabled = locked;
  $('pauseBtn').disabled = busy || !running() || current.status === 'stopping';
  $('startBtn').querySelector('span').textContent = running() ? '统计中' : canResume() ? '继续统计' :
    current.id && !history(current.id) ? '新建统计' : '开始统计';
  $('hint').textContent = current.active ? (running() ? '后台统计全部 15 榜。关闭页面不会停止任务。' : '另一任务正在统计，返回运行任务可暂停。') :
    canResume() ? `从地图种子 ${current.next} 继续。修改配置会新建任务，保留原记录。` :
    ['history','complete'].includes(current.status) && !current.custom && Number(fields.first.value) === current.next ?
      '从上批下一张开始，单独保存新统计。关闭页面不影响运行。' :
      '新任务独立保存全部 15 榜。关闭页面不会停止统计。';
}

function updateMenu() {
  const stamp = JSON.stringify([current.active, current.tasks]);
  if (lastMenu !== stamp) {
    lastMenu = stamp;
    const menu = $('tasks');
    menu.replaceChildren();
    for (const id of Object.keys(current.tasks).sort().reverse()) {
      const spec = current.tasks[id];
      const date = id.slice(9, 11) + '/' + id.slice(11, 13) + ' ' + id.slice(14, 16) + ':' + id.slice(16, 18) + ':' + id.slice(18,20);
      const prefix = history(id) ? '历史样本' : (current.active === id ? '运行中 · ' : '') + date;
      menu.add(new Option(`${prefix} · ${title(spec)}${history(id) ? '' : ' · ' + spec.first}`, id));
    }
    if (!menu.options.length) menu.add(new Option('暂无统计记录', ''));
  }
  $('tasks').value = current.id;
}

function summary() {
  const {id, stats, spec, done, next, elapsed, status, free, rate} = current;
  const archived = history(id);
  $('title').textContent = id ? title(spec) : '地图统计';
  $('status').dataset.status = status;
  $('status').textContent = names[status];
  $('progress').textContent = !id ? '配置后开始运行' : spec.count == null ? `持续统计 · 已处理 ${fmt(done)} 张` :
    `${fmt(done)} / ${fmt(spec.count)} 张 · ${percent(done, spec.count)}`;
  $('params').textContent = id ? Object.entries(labels).map(([key, label]) => label + ' ' + optionName(key, spec[key])).join('　') : '未生成地图。选择统计配置，或从右上角切换历史记录。';
  $('track').hidden = archived || !spec.count;
  $('track').firstElementChild.style.width = spec.count ? 100 * done / spec.count + '%' : '0';
  $('valid').textContent = fmt(stats.valid);
  $('centers').textContent = fmt(stats.centers);
  $('speedLabel').textContent = archived ? '本榜候选数' : running() ? '实时速度 · 张/秒' : '平均速度 · 张/秒';
  $('rate').textContent = archived ? fmt(sum(stats.candidates[board])) : running() ? fmt(rate) : elapsed ? fmt(Math.round(done / elapsed)) : '—';
  const ended = archived || status === 'complete';
  $('nextLabel').textContent = ended ? '末张地图种子' : '下一地图种子';
  $('next').textContent = !id || current.custom ? '—' : ended ? (next - 1) | 0 : next;
  $('quality').textContent = `本榜适用 ${fmt(sum(stats.maps[board]))}　不适用 ${fmt(stats.missing[board])}　失败 ${fmt(stats.failed)}　重复 ${fmt(stats.duplicates)}`;
  const duration = [elapsed / 3600, elapsed / 60 % 60, elapsed % 60]
    .map(t => String(Math.floor(t)).padStart(2,'0')).join(':');
  $('runtime').textContent = archived ? (current.custom ? 'dev-full · 指定种子清单' : `dev-full · 地图种子 ${spec.first} 至 ${(next-1)|0}`) :
    id ? `${spec.threads} 线程 · ${duration} · 数据库 ${(current.bytes / 2**20).toFixed(1)} MiB` : '';
  $('free').textContent = gib(free);
}

function boardMeta() {
  if (board === 0) return ['奇观', '奇观周围森林丘陵与雨林丘陵的合计格数', '林丘数', '自然奇观 · 邻接陆地'];
  if (board === 1) return ['奇观对', '两座奇观最近占格间的六角距离，越小越好', '间距', '自然奇观组合'];
  if (board <= 8) return ['陆格', '普通陆格可见裸产出，不提前揭示战略资源', '产出', '同格可见产出'];
  if (board === 10) return ['城址', '城址一至三环内陆地奢侈品的份数，不含中心格', '奢侈份数', '三环奢侈品'];
  return ['城址', (board >= 11 ? `三环奢侈${board === 14 ? '至少 3' : '恰好 ' + (board - 11)} 份，` : '') + '前两环最佳三格粮食与生产力之和', '粮锤', '同址三环奢侈品'];
}

function distribution() {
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

function detail(row) {
  const d = row.detail;
  const wonder = id => config.wonders?.[id] || `奇观 ${id}`;
  if (board === 0) return `${wonder(d[0])} · ${d[2]} 陆格 / ${d[3]} 丘陵`;
  if (board === 1) return `${wonder(d[0])} × ${wonder(d[1])}`;
  if (board <= 8) return d.map((v, i) => v ? `${metrics[i]} ${v}` : '').filter(Boolean).join(' · ') || '无产出';
  const luxuries = new Map();
  for (const id of d) luxuries.set(id, (luxuries.get(id) || 0) + 1);
  return [...luxuries].map(([id,n]) => (config.resources?.[id] || `资源 ${id}`) + ' ×' + n).join(' · ') || '无奢侈品';
}

function ranks() {
  const {top, stats} = current;
  const total = sum(stats.maps[board]);
  const [, , unit, detailTitle] = boardMeta();
  $('rankTitle').textContent = config.boards[board] + ' · 种子榜';
  $('k').textContent = 'TOP ' + config.top;
  $('rankHint').textContent = total ? `每图取${board === 1 ? '最小' : '最大'}值 · 点种子复制，点坐标看图` : '每图最多入榜一次';
  $('unit').textContent = unit;
  $('detailTitle').textContent = detailTitle;
  const stamp = JSON.stringify([current.id, board, current.wonder, total, top]);
  if (stamp === lastRows) return;
  lastRows = stamp;
  const rows = $('rows');
  if (!top.length) {
    rows.innerHTML = '<tr><td class="empty" colspan="6">本榜暂时没有结果</td></tr>';
    return;
  }
  rows.replaceChildren(...top.map((row, i) => {
    const tr = document.createElement('tr');
    const better = row.atLeastAsGood;
    const coords = row.xy.join(', ') + (board === 1 ? ` ↔ ${row.position[1] % row.width}, ${Math.floor(row.position[1] / row.width)}` : '');
    tr.innerHTML = `<td><span>${i+1}</span></td>
      <td><button data-seed="${row.seed}" aria-label="复制地图种子 ${row.seed}">${row.seed}<svg class="icon"><use href="#copy"/></svg></button></td>
      <td title="本图并列 ${fmt(row.ties)} 个位置">${row.value}</td><td>${coords}</td><td></td>
      <td title="${fmt(better)} / ${fmt(total)} 张地图">${fmt(better)} 张<small>${percent(better, total)}</small></td>`;
    tr.cells[4].textContent = detail(row);
    return tr;
  }));
  // 坐标列可能是单格、双奇观或多行组合，由小地图保留原始坐标文本。
  top.forEach((row, i) => minimap.attach(rows.rows[i].cells[3], current.id, row, board, config.boards[board]));
}

async function refresh() {
  clearTimeout(timer);
  const version = ++revision;
  try {
    const result = await api(`state?${new URLSearchParams({id:selected, board})}`);
    if (version !== revision) return;
    if (current?.id !== result.id) {
      const spec = {...result.spec};
      // 已完成区间默认接着下一张开始，独立建库，不重复上次样本。
      if (history(result.id)) spec.count = null;
      if (!result.custom && ['history','complete'].includes(result.status)) spec.first = result.next;
      fill(spec);
      threshold = null;
      document.querySelector('.scroll').scrollTop = 0;
    }
    if (current?.id === result.id && current.status !== 'complete' && result.status === 'complete') {
      fields.first.value = result.next;
    }
    current = result;
    selected = result.id;
    updateMenu();
    controls();
    summary();
    distribution();
    joint();
    ranks();
    alertText(result.error);
  } catch (e) {
    if (version !== revision) return;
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
  config.boards.forEach((name, i) => $('board').add(new Option(name, i)));
  form.onsubmit = e => {
    e.preventDefault();
    if (!current || current.active) return;
    if (canResume()) action('resume', {id:current.id});
    else action('start', readSpec());
  };
  $('pauseBtn').onclick = () => action('pause', {id:current.id});
  $('reset').onclick = () => { fill(config.defaults); controls(); };
  form.oninput = controls;
  $('tasks').onchange = e => { selected = e.target.value; refresh(); };
  $('active').onclick = () => { selected = current.active; refresh(); };
  $('board').onchange = e => {
    board = Number(e.target.value);
    threshold = null;
    document.querySelector('.scroll').scrollTop = 0;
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
  $('rows').onclick = async e => {
    const button = e.target.closest('[data-seed]');
    if (!button) return;
    try {
      await navigator.clipboard.writeText(button.dataset.seed);
      toast('已复制地图种子 ' + button.dataset.seed);
    } catch {
      window.prompt('请手动复制地图种子', button.dataset.seed);
    }
  };
  await refresh();
  new ResizeObserver(() => { if (current) distribution(); }).observe($('plot'));
}
init().catch(e => alertText('初始化失败，请刷新重试：' + e.message));
