'use strict';
// 只读分析与原来的地图刷新分开。切换任务时使上次响应失效，禁止跨配置串榜。
const insights = (() => {
  const titles = {rare:'稀有度排行', frontier:'帕累托前沿', rules:'自动发现'};
  const labels = {wood:'林丘', hills:'丘陵', trees:'森林或雨林', land:'受益陆格', double:'多重邻接格',
    resources:'可见资源格', doubleResource:'多重邻接资源格', woodResource:'带资源林丘'};
  const verdicts = {passed:'通过留出检验', hint:'待复核', small:'样本不足', weak:'未复现'};
  const pageSize = 12;
  let view = 'boards', task, data, count = -1, page = 0, selectedPoint = '', serial = 0, loading = false;
  let retry, lastRun = 0;
  const element = (tag, text, cls) => {
    const node = document.createElement(tag);
    if (text != null) node.textContent = text;
    if (cls) node.className = cls;
    return node;
  };
  const pointName = p => p.values.join(' / ');
  const copy = seed => {
    const b = element('button', String(seed), 'copySeed');
    b.dataset.seed = seed;
    b.title = '复制地图种子';
    return b;
  };
  const scopeId = () => $('insightScope').value;
  const scopes = {};
  const empty = text => element('p', text, 'empty');
  const pText = p => p == null ? '未检验' : p < 1e-12 ? '< 10⁻¹²' : p.toPrecision(3);
  const showCount = (n, total) => `${fmt(n)} / ${fmt(total)}`;
  const phaseText = s => `${showCount(s.hits,s.selected)} · ${percent(s.hits,s.selected)}`;
  const lift = s => s.lift == null ? '—' : `${s.lift.toFixed(2)} 倍`;

  function switchView(next) {
    if (next !== 'boards' && !Object.hasOwn(titles, next)) next = 'boards';
    view = next;
    page = 0;
    for (const button of $('views').children) button.setAttribute('aria-pressed', button.dataset.view === view);
    const basic = view === 'boards';
    document.querySelector('.charts').hidden = basic === false;
    document.querySelector('.rankings').hidden = !basic;
    $('insights').hidden = basic;
    if (current) syncUrl(current.id);
    if (basic) return;
    $('insightTitle').textContent = titles[view];
    $('depth').hidden = view !== 'frontier';
    $('verdict').hidden = view !== 'rules';
    for (const k of Object.keys(titles)) $(k + 'View').hidden = k !== view;
    if (data) render();
    else $('depth').disabled = $('verdict').disabled = true;
    if (current) update(current);
  }

  function syncUrl(id) {
    const url = new URL(location.href);
    if (id) url.searchParams.set('id', id); else url.searchParams.delete('id');
    if (view === 'boards') url.searchParams.delete('view'); else url.searchParams.set('view', view);
    if (location.href !== url.href) window.history.replaceState(null, '', url);
  }

  function update(state) {
    if (state.id !== task) {
      syncUrl(state.id);
      serial++;
      clearTimeout(retry);
      task = state.id;
      count = -1;
      data = null;
      loading = false;
      page = lastRun = 0;
      selectedPoint = '';
      $('analysisBody').hidden = true;
      $('depth').disabled = $('verdict').disabled = true;
      $('insightScope').replaceChildren();
      $('insightScope').hidden = true;
    }
    if (view === 'boards' || loading || count === state.done) return;
    if (!task || !state.stats.valid) {
      $('insightLoad').textContent = '暂无有效地图。请先开始统计或切换到已有记录。';
      return;
    }
    // 持续统计期间控制分析频率；暂停、完成或切换记录时立即追到最终断点。
    if (data && state.status === 'running' && Date.now() - lastRun < 4000) return;
    lastRun = Date.now();
    loading = true;
    load(++serial, state.done);
  }

  async function load(token, done) {
    if (!data) $('insightLoad').textContent = '正在读取已保存的逐图摘要…';
    try {
      const res = await api('analysis?' + new URLSearchParams({id:task}));
      if (token !== serial) return;
      if (!res.ready) {
        $('insightLoad').textContent = `正在重建索引 ${showCount(res.processed,res.total)}，不重新生成地图。`;
        if (view !== 'boards') {
          retry = setTimeout(() => load(token, done), 120);
          return;
        }
      } else {
        data = res.data;
        count = done;
        $('insightLoad').textContent = '';
        if (view !== 'boards') render();
      }
    } catch (e) {
      if (token !== serial) return;
      count = -1;
      $('insightLoad').textContent = '分析读取失败：' + e.message;
    }
    if (token === serial) loading = false;
  }

  function render() {
    const menu = $('insightScope');
    const choices = view === 'frontier' ? [['0','同址 · 粮锤与奢侈']] : view === 'rules' ?
      [['all','全部范围'],['0','同图 · 奇观与城址']] : [['all','全部 · 按全图分'],['0','全图基础指标']];
    const ids = view === 'frontier' ? Object.keys(data.wonders) : Object.keys(data.rare);
    for (const id of ids) if (+id) choices.push([id, wonderName(id)]);
    menu.replaceChildren(...choices.map(([id,name]) => new Option(name,id)));
    menu.value = choices.some(([id]) => id === scopes[view]) ? scopes[view] : choices[0][0];
    menu.hidden = choices.length < 2;
    $('analysisBody').hidden = false;
    $('depth').disabled = $('verdict').disabled = false;
    if (view === 'rare') rare();
    if (view === 'frontier') frontier();
    if (view === 'rules') rules();
  }

  function rare() {
    const all = scopeId() === 'all';
    const items = all ? data.overall : data.rare[scopeId()] || [];
    $('insightHelp').textContent = `每张地图只列最稀有的一项。分数 = −log₁₀（达到或更好的比例），每加 1 分表示频率降为十分之一。榜内分按适用图计算，全图分按 ${fmt(data.valid)} 张有效图计算。按${all ? '全图' : '榜内'}分降序；不是综合强度。点击指标看分布，点坐标看图。`;
    const rows = $('rareRows');
    rows.replaceChildren();
    items.forEach((r, i) => {
      const tr = element('tr');
      const name = (r.wonder ? wonderName(r.wonder) + ' · ' : '') + config.boards[r.board];
      const description = element('button', `${name} ${r.board === 1 ? '≤' : '≥'} ${r.value}`, 'metricLink');
      description.title = '回到该指标的分布';
      description.onclick = () => {
        board = r.board;
        wonder = r.wonder || -1;
        threshold = r.value;
        document.querySelector('[name=scope][value=maps]').checked = true;
        $('board').value = board;
        switchView('boards');
        refresh();
      };
      const values = [element('span', i+1),copy(r.seed),description, r.xy.join(', '),
        showCount(r.hits,r.eligible), r.score.toFixed(2), r.globalScore.toFixed(2)];
      values.forEach((item,j) => {
        const cell = tr.insertCell();
        cell.append(item);
        if (j === (all ? 6 : 5)) cell.className = 'highlight';
        if (j === 4 && r.hits < 5) cell.append(element('small','样本尾部不足 5 张','rareNote'));
      });
      minimap.attach(tr.cells[3], task, r, r.board, config);
      rows.append(tr);
    });
    if (!items.length) {
      const cell = rows.insertRow().insertCell();
      cell.colSpan = 7;
      cell.append(empty('暂无适用指标'));
    }
  }

  function points() {
    const values = +scopeId() ? data.wonders[scopeId()] : data.sites;
    return (values || []).filter(p => p.layer === +$('depth').value);
  }

  function frontier() {
    const local = +scopeId() > 0;
    const values = points();
    const label = local ? '三格粮锤 / 林丘 / 单格六项和' : '二环前三格粮锤 / 三环奢侈份数';
    $('insightHelp').textContent = `${label} · ${values.length} 个组合。` + (local ?
      '同一种奇观内比较三个维度，点越大表示最高单格六项和越高。三格与单格不要求属于同一城址。' :
      '同一城址同时达标。第一层没有其他点能在两项上都不差且至少一项更高。第二、三层只在各图各份数的最佳城址中逐层剥离。');
    $('pointList').replaceChildren();
    $('pointInfo').replaceChildren();
    $('skyline').replaceChildren();
    if (!values.length) {
      $('skyline').append(empty('本层暂无组合'));
      return;
    }
    if (!values.some(p => pointName(p) === selectedPoint)) selectedPoint = pointName(values[0]);
    for (const p of values) {
      const button = element('button', pointName(p));
      button.dataset.point = pointName(p);
      button.onclick = () => choose(p);
      $('pointList').append(button);
    }
    draw(values);
    choose(values.find(p => pointName(p) === selectedPoint));
  }

  function choose(p) {
    selectedPoint = pointName(p);
    for (const btn of document.querySelectorAll('#frontierView [data-point]')) {
      btn.setAttribute('aria-pressed', btn.dataset.point === selectedPoint);
    }
    const card = $('pointInfo');
    const [food, other, total] = p.values;
    card.replaceChildren(element('small', total == null ? '同一城址' : wonderName(scopeId())),
      element('strong', `${food} 粮锤 · ${other} ${total == null ? '奢侈' : '林丘'}`));
    if (total != null) card.append(element('div',`最高单格 ${total} 产出`));
    card.append(element('p', `本组合 ${fmt(p.count)} 张${p.reached == null ? '' : ` · 同时达标 ${fmt(p.reached)} 张`}`, 'hint'));
    for (const ex of p.examples) {
      const row = element('div', null, 'row example');
      const coords = element('span',`(${ex.xy.join(', ')})`);
      const caption = total == null ? `同一城址 · ${food} 粮锤 / ${other} 奢侈` :
        `${wonderName(scopeId())} · ${food} 粮锤 / ${other} 林丘 / 单格 ${total}`;
      minimap.attach(coords, task, {...ex, caption, wonder:+scopeId()}, total == null ? 9 : config.wonderBoards.three, config);
      row.append(copy(ex.seed), coords);
      card.append(row);
    }
    card.append(element('p', (total == null ? '城址坐标' : '三格中最佳格坐标') + ' · 点种子复制，点坐标看图' +
      (p.count > p.examples.length ? `，仅列前 ${p.examples.length} 张` : ''), 'hint'));
  }

  function draw(values) {
    const plot = $('skyline');
    if (!values.length || !plot.clientWidth) return;
    const w = plot.clientWidth, h = 252, local = +scopeId() > 0;
    const svg = document.createElementNS('http://www.w3.org/2000/svg','svg');
    svg.setAttribute('viewBox',`0 0 ${w} ${h}`);
    svg.setAttribute('aria-hidden','true');
    const shape = (tag, attrs, text) => {
      const el = document.createElementNS(svg.namespaceURI, tag);
      for (const key in attrs) el.setAttribute(key,attrs[key]);
      if (text != null) el.textContent = text;
      svg.append(el);
    };
    const range = axis => {
      const coords = values.map(p => p.values[axis]);
      return [Math.min(...coords),Math.max(...coords)];
    };
    const [x1,x2] = range(0), [y1,y2] = range(1);
    const x = v => 42 + (w-66) * (x2 === x1 ? .5 : (v-x1)/(x2-x1));
    const y = v => 35 + (h-85) * (y2 === y1 ? .5 : (y2-v)/(y2-y1));
    shape('text',{x:8,y:14},local ? '受益林丘' : '奢侈份数');
    shape('text',{x:w-5,y:h-3,'text-anchor':'end'},'三格粮锤');
    for (let i=y1; i<=y2; i+=Math.max(1,Math.ceil((y2-y1)/5))) {
      shape('line',{x1:30,y1:y(i),x2:w-10,y2:y(i)});
      shape('text',{x:20,y:y(i)+4,'text-anchor':'end'},i);
    }
    for (let i=x1; i<=x2; i+=Math.max(1,Math.ceil((x2-x1)*32/(w-66)))) {
      shape('text',{x:x(i),y:h-23,'text-anchor':'middle'},i);
    }
    if (!local) shape('polyline',{points:values.map(({values:[a,b]})=>`${x(a)},${y(b)}`).join(' ')});
    const prior = plot.querySelector('button:focus')?.dataset.point;
    plot.replaceChildren(svg);
    for (const p of values) {
      const [a,b,c] = p.values;
      const btn = element('button', null, 'dot');
      btn.dataset.point = pointName(p);
      btn.title = `粮锤 ${a} · ${local ? `林丘 ${b} · 单格 ${c}` : `奢侈 ${b}`} · ${p.count} 张`;
      btn.setAttribute('aria-label',btn.title);
      btn.setAttribute('aria-pressed',pointName(p) === selectedPoint);
      btn.style.left = x(a) + 'px';
      btn.style.top = y(b) + 'px';
      btn.style.setProperty('--radius',local ? `${7+c*.8}px` : '12px');
      btn.onclick = () => choose(p);
      plot.append(btn);
      if (prior === pointName(p)) btn.focus({preventScroll:true});
    }
  }

  function rules() {
    const status = $('verdict').value;
    const rows = data.rules.filter(r => (scopeId() === 'all' || r.wonder === +scopeId()) &&
      (status === 'all' || r.verdict === status));
    const pages = Math.ceil(rows.length / pageSize);
    page = Math.max(0, Math.min(page,pages-1));
    $('insightHelp').textContent = '发现集自动选阈值，验证集筛方向，留出集做单侧 Fisher 检验与 Holm 校正。同图关联不代表城址就在奇观旁；同座关联只比较该奇观的受益格。不是因果结论或硬性门槛。';
    $('phaseInfo').textContent = `按种子拆分 · 发现 ${fmt(data.folds[0])}　验证 ${fmt(data.folds[1])}　留出 ${fmt(data.folds[2])}　|　本快照共检验 ${data.rules.filter(r=>r.p!=null).length} 条，${data.rules.filter(r=>r.verdict==='passed').length} 条通过`;
    const box = $('ruleRows');
    const opened = new Set([...box.querySelectorAll('details[open]')].map(n=>n.dataset.key));
    box.replaceChildren();
    for (const r of rows.slice(page * pageSize,(page+1)*pageSize)) {
      const d = element('details',null,'ruleCard');
      d.dataset.key = [task,r.wonder,r.feature,r.cutoff,r.board,r.threshold].join('/');
      d.open = opened.has(d.dataset.key);
      const a = r.wonder ? `${wonderName(r.wonder)} · ${labels[r.feature]} ≥ ${r.cutoff}` : `出现${wonderName(r.feature)}`;
      const b = `${config.boards[r.board]} ≥ ${r.threshold}`;
      const phase = r.p == null ? r.validation : r.holdout;
      const top = element('summary');
      const headline = element('div',null,'hypothesis');
      headline.append(element('b',`${a} → ${b}`),element('span',verdicts[r.verdict],`badge ${r.verdict}`));
      const stats = element('div', null, 'ruleStats');
      const name = r.p == null ? '验证' : '留出';
      for (const [key,value] of [[name+'基准',percent(phase.target, phase.n)],['条件命中',percent(phase.hits, phase.selected)],
          ['提升',lift(phase)],['覆盖',percent(phase.hits,phase.target)],['硬筛漏掉',`${fmt(phase.missed)} 张`]]) {
        const stat = element('div');
        stat.append(element('small', key),element('strong', value));
        stats.append(stat);
      }
      top.append(headline,stats);
      d.append(top);
      const detail = element('div', null, 'ruleDetail');
      for (const [label,s] of [['发现',r.train],['验证',r.validation],['留出',r.holdout]]) {
        if (label === '留出' && r.p == null) continue;
        detail.append(element('p',`${label}集 · 基准 ${showCount(s.target,s.n)} · 条件内命中 ${phaseText(s)} · 命中目标 ${showCount(s.hits,s.target)} 张`));
      }
      detail.append(element('p',r.p == null ? '未通过验证集筛选，没有进行留出检验。' :
        `单侧 p ${pText(r.p)} · Holm 校正后 ${pText(r.adjusted)} · 以本次分析为单位，不跨批次保证。`));
      d.append(detail);
      box.append(d);
    }
    if (!rows.length) box.append(empty('暂无符合条件的关联。可换一个范围或积累更多样本。'));
    $('pageInfo').textContent = `${fmt(rows.length)} 条结果` + (pages ? ` · 第 ${page+1} / ${pages} 页` : '');
    $('prevPage').disabled = page <= 0;
    $('nextPage').disabled = page + 1 >= pages;
  }

  function init(start) {
    $('views').hidden = false;
    $('views').onclick = e => { if (e.target.dataset.view) switchView(e.target.dataset.view); };
    $('insightScope').onchange = () => {
      scopes[view] = scopeId();
      page = 0;
      selectedPoint = '';
      render();
    };
    $('depth').onchange = () => { if (data) frontier(); };
    $('verdict').onchange = () => { page = 0; if (data) rules(); };
    const move = n => { page += n; rules(); $('insights').scrollIntoView({block:'start'}); };
    $('prevPage').onclick = () => move(-1);
    $('nextPage').onclick = () => move(1);
    new ResizeObserver(() => { if (view === 'frontier' && data) draw(points()); }).observe($('skyline'));
    switchView(start);
  }
  return {init, update};
})();
