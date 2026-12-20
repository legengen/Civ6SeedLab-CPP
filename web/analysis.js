'use strict';
// 只读分析与原来的地图刷新分开。切换任务时使上次响应失效，禁止跨配置串榜。
const insights = (() => {
  const titles = {singles:'陆地孤品统计', rare:'稀有度排行', frontier:'帕累托前沿', rules:'自动发现'};
  const singleBoards = {local:'含中心 · 0–3 环', ring:'仅周边 · 1–3 环', direct:'直接坐城 · 二环粮锤', world:'全图 · 孤品种数'};
  const resourceName = id => config.resources?.[id] || `资源 ${id}`;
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
    if (next === 'singles' && !config.singletons) next = 'boards';
    if (next !== 'boards' && next !== 'custom' && !Object.hasOwn(titles, next)) next = 'boards';
    view = next;
    page = 0;
    for (const button of $('views').children) button.setAttribute('aria-pressed', button.dataset.view === view);
    const basic = view === 'boards';
    document.querySelector('.charts').hidden = basic === false;
    document.querySelector('.rankings').hidden = !basic;
    $('customStats').hidden = view !== 'custom';
    $('insights').hidden = basic || view === 'custom';
    if (view === 'custom') {
      ++serial;
      loading = false;
      clearTimeout(retry);
      if (current) { summary(); syncUrl(current.id); update(current); }
      return;
    }
    if (current) { summary(); syncUrl(current.id); }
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
    if (scopes[view]) url.searchParams.set('scope', scopes[view]); else url.searchParams.delete('scope');
    if (view === 'frontier' && selectedPoint) {
      url.searchParams.set('point', selectedPoint.split(' / ').join(','));
      url.searchParams.set('layer', $('depth').value);
    } else {
      url.searchParams.delete('point');
      url.searchParams.delete('layer');
    }
    if (location.href !== url.href) window.history.replaceState(null, '', url);
  }

  function update(state) {
    // 固定榜单只为已有旧库保留；空白页及方案任务没有隐含分析页。
    const byPlan = !state.id || !!state.storage;
    $('views').hidden = byPlan;
    if (byPlan && view !== 'custom') return switchView('custom');
    if (!byPlan && state.id !== task && view === 'custom' && task !== undefined) switchView('boards');
    if (state.id !== task) {
      if (task !== undefined) selectedPoint = '';
      syncUrl(state.id);
      serial++;
      clearTimeout(retry);
      task = state.id;
      count = -1;
      data = null;
      loading = false;
      page = lastRun = 0;
      $('analysisBody').hidden = true;
      $('depth').disabled = $('verdict').disabled = true;
      $('insightScope').replaceChildren();
      $('insightScope').hidden = true;
    }
    if (view === 'custom') return statistics.update(state);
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
      if (!res.ready && !res.data) {
        $('insightLoad').textContent = `正在重建索引 ${showCount(res.processed,res.total)}，不重新生成地图。`;
        if (view !== 'boards') {
          retry = setTimeout(() => load(token, done), current.stream ? 1200 : 120);
          return;
        }
      } else {
        data = res.data;
        count = res.processed ?? done;
        $('insightLoad').textContent = res.ready ? '' : `已统计 ${showCount(res.processed,res.total)} · 后台增量更新`;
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
    const choices = view === 'singles' ? Object.entries(singleBoards) : view === 'frontier' ? [['0','同址 · 粮锤与奢侈']] : view === 'rules' ?
      [['all','全部范围'],['0','同图 · 奇观与城址']] : [['all','全部 · 按全图分'],['0','全图基础指标']];
    if (view === 'frontier' && data.singles) choices.push(['singles','同址 · 粮锤与孤品']);
    const ids = view === 'singles' ? [] : view === 'frontier' ? Object.keys(data.wonders) : Object.keys(data.rare);
    for (const id of ids) if (+id) choices.push([id, wonderName(id)]);
    menu.replaceChildren(...choices.map(([id,name]) => new Option(name,id)));
    menu.value = choices.some(([id]) => id === scopes[view]) ? scopes[view] : choices[0][0];
    menu.hidden = choices.length < 2 || (view === 'singles' && !data.singles);
    $('analysisBody').hidden = false;
    $('depth').disabled = $('verdict').disabled = false;
    if (view === 'singles') singles();
    if (view === 'rare') rare();
    if (view === 'frontier') frontier();
    if (view === 'rules') rules();
  }

  function goodsText(goods) {
    return goods.map(([id,,d,canSettle]) => {
      const place = d == null ? (canSettle ? '' : '（不可坐城）') : d ? `（${d}环）` : '（坐城）';
      return resourceName(id) + place;
    }).join('、');
  }

  function singleBars(target, items, total, noData) {
    const box = $(target);
    const max = Math.max(...items.map(v=>v[1]), 1);
    const nodes = items.map(([name,n,tip]) => {
      const row = element('div');
      row.title = tip || `${name}：${fmt(n)} / ${fmt(total)} 张`;
      const bar = element('i');
      bar.style.width = 100*n/max + '%';
      row.append(element('span', name),bar,element('b',fmt(n)),element('span',percent(n,total)));
      return row;
    });
    box.replaceChildren(...(nodes.length ? nodes : [empty(noData)]));
  }

  function singles() {
    const s = data.singles;
    $('singlesView').hidden = !s;
    if (!s) {
      $('insightHelp').textContent = '未统计：该任务没有保存孤品数据。请用新版探针新建任务，原记录不会被修改。';
      return;
    }
    const which = scopeId(), {eligible,hist,top} = s.boards[which];
    const direct = which === 'direct', world = which === 'world';
    const unit = direct ? ' 粮锤' : ' 种';
    $('insightHelp').textContent = '全球只有一处产地，且在陆地上的奢侈品。全球计数包括水上产地。按天然地图统计，不含出生补偿和城邦清格。';
    const counts = [['有陆地孤品',s.withAny],['可在孤品上坐城',s.settleable],
      ['同址 0–3 环 ≥ 2 种',sum(s.boards.local.hist.slice(2))],['同址 0–3 环 ≥ 3 种',sum(s.boards.local.hist.slice(3))]];
    $('singleStats').replaceChildren(...counts.map(([name,n]) => {
      const cell = element('div');
      cell.append(element('span',name),element('strong',percent(n,s.valid)),element('small',showCount(n,s.valid)+' 张','hint'));
      return cell;
    }));
    $('singleDistTitle').textContent = `${singleBoards[which]}分布 · ${fmt(eligible)} 张`;
    const bars = hist.map((n,i)=>[i+unit,n]);
    singleBars('singleDist',direct ? bars.filter(([,n])=>n) : bars,eligible,'没有满足本榜条件的城址');
    singleBars('singleGoods',s.resources.map(r=>[resourceName(r.id),r.count,
      `${resourceName(r.id)}：${fmt(r.count)} 张，其中可直接坐城 ${fmt(r.settleable)} 张`]),s.valid,'本批没有陆地孤品');
    $('singleTitle').textContent = singleBoards[which] + ' · 种子榜';
    const note = {world:'坐标是其中一个孤品的产地，其他产地可能很远。',
      direct:'中心必须是孤品。按二环内粮食加生产力最高的三个可工作格之和排名，不含市中心。',
      local:'同一城址及其一至三环，包含坐城压住的孤品。',ring:'只计同一城址一至三环，排除中心格。'};
    $('singleHelp').textContent = note[which] + `榜内分按 ${fmt(eligible)} 张适用图、全图分按 ${fmt(s.valid)} 张有效图计算，含并列。`;
    $('singleValue').textContent = direct ? '三格粮锤' : '种数';
    $('singleCoord').textContent = world ? '代表产地' : '城址';
    $('singleDetail').textContent = world ? '全图孤品' : '范围内孤品';
    const rows = $('singleRows');
    rows.replaceChildren();
    top.forEach((r,i) => {
      const tr = rows.insertRow();
      const values = [element('span',i+1),copy(r.seed),r.value+unit,r.xy.join(', '),goodsText(r.goods),
        showCount(r.hits,r.eligible),r.score.toFixed(2),r.globalScore.toFixed(2)];
      for (const value of values) tr.insertCell().append(value);
      if (r.hits < 5) tr.cells[5].append(element('small','尾部不足 5 张','rareNote'));
      const caption = `${singleBoards[which]} · ${r.value}${unit}`;
      minimap.attach(tr.cells[3],task,{...r,caption},9,config);
    });
    if (!top.length) {
      const cell = rows.insertRow().insertCell();
      cell.colSpan = 8;
      cell.append(empty(direct ? '暂无可直接坐城且有三个工作格的孤品' : '暂无孤品入榜，零值只计入分布'));
    }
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
    const values = scopeId() === 'singles' ? data.singles?.sites : +scopeId() ? data.wonders[scopeId()] : data.sites;
    return (values || []).filter(p => p.layer === +$('depth').value);
  }

  function frontier() {
    const local = +scopeId() > 0;
    const values = points();
    const label = scopeId() === 'singles' ? '二环前三格粮锤 / 含中心三环孤品种数' : local ? '三格粮锤 / 林丘 / 单格六项和' : '二环前三格粮锤 / 三环奢侈份数';
    $('insightHelp').textContent = `${label} · ${values.length} 个组合。` + (local ?
      '同一种奇观内比较三个维度，点越大表示最高单格六项和越高。三格与单格不要求属于同一城址。' :
      '同一城址同时达标。第一层没有其他点能在两项上都不差且至少一项更高。第二、三层只在各图各档的最佳城址中逐层剥离。');
    $('pointList').replaceChildren();
    $('pointInfo').replaceChildren();
    $('skyline').replaceChildren();
    if (!values.length) {
      $('skyline').append(empty('本层暂无组合'));
      return;
    }
    // 孤品页跳转后优先展示种数最多的同址样例，而非粮锤最高的零孤品点。
    if (!values.some(p => pointName(p) === selectedPoint)) {
      selectedPoint = pointName(scopeId() === 'singles' ? values.at(-1) : values[0]);
    }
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
    syncUrl(task);
    for (const btn of document.querySelectorAll('#frontierView [data-point]')) {
      btn.setAttribute('aria-pressed', btn.dataset.point === selectedPoint);
    }
    const card = $('pointInfo');
    const [food, other, total] = p.values;
    const name = scopeId() === 'singles' ? '孤品' : '奢侈';
    card.replaceChildren(element('small', total == null ? '同一城址' : wonderName(scopeId())),
      element('strong', `${food} 粮锤 · ${other} ${total == null ? name : '林丘'}`));
    if (total != null) card.append(element('div',`最高单格 ${total} 产出`));
    card.append(element('p', `本组合 ${fmt(p.count)} 张${p.reached == null ? '' : ` · 同时达标 ${fmt(p.reached)} 张`}`, 'hint'));
    for (const ex of p.examples) {
      const row = element('div', null, 'row example');
      const coords = element('span',`(${ex.xy.join(', ')})`);
      const caption = total == null ? `同一城址 · ${food} 粮锤 / ${other} ${name}` :
        `${wonderName(scopeId())} · ${food} 粮锤 / ${other} 林丘 / 单格 ${total}`;
      minimap.attach(coords, task, {...ex, caption, wonder:total == null ? 0 : +scopeId()}, total == null ? 9 : config.wonderBoards.three, config);
      row.append(copy(ex.seed), coords);
      card.append(row);
      if (ex.goods?.length) card.append(element('div',goodsText(ex.goods),'hint'));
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
    const item = scopeId() === 'singles' ? '孤品种数' : '奢侈份数';
    shape('text',{x:8,y:14},local ? '受益林丘' : item);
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
      btn.title = `粮锤 ${a} · ${local ? `林丘 ${b} · 单格 ${c}` : `${item} ${b}`} · ${p.count} 张`;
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

  // 仅在用户展开某个假设后读取样本，避免统计每刷新一次就重扫所有摘要。
  function offerExamples(detail,r,caption) {
    const id=task;
    if (!integration || id.startsWith('archive-')) return;
    const list=element('div',null,'ruleExamples');
    const more=element('button','查看同时命中的地图','transfer');
    let offset=0;
    more.onclick=async()=>{
      more.disabled=true;more.textContent='正在查找样本…';
      const {board,wonder,feature,cutoff,threshold}=r;
      try {
        const args=new URLSearchParams({id,offset,board,wonder,feature,cutoff,threshold});
        const result=await api('examples?'+args);
        if(task!==id || !more.isConnected) return;
        list.replaceChildren();
        for(const sample of result.rows) {
          const row=element('div',null,'row'),coords=element('div',sample.xy.join(', '));
          minimap.attach(coords,id,{...sample,caption},board,config);
          row.append(copy(sample.seed),coords);list.append(row);
        }
        if(!result.rows.length) list.append(element('p','这一段没有同时命中的样本。'));
        offset=result.next;
        more.hidden=offset==null;more.textContent='查看下一段样本';
      } catch(e) {more.textContent='重新查看样本';toast(e.message);}
      finally {more.disabled=false;}
    };
    detail.append(list,more);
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
      offerExamples(detail,r,`${a} · ${b}`);
      d.append(detail);
      box.append(d);
    }
    if (!rows.length) box.append(empty('暂无符合条件的关联。可换一个范围或积累更多样本。'));
    $('pageInfo').textContent = `${fmt(rows.length)} 条结果` + (pages ? ` · 第 ${page+1} / ${pages} 页` : '');
    $('prevPage').disabled = page <= 0;
    $('nextPage').disabled = page + 1 >= pages;
  }

  function init(start) {
    statistics.init();
    $('views').hidden = false;
    $('singleTab').hidden = !config.singletons;
    const params = new URLSearchParams(location.search), scope = params.get('scope');
    if (start === 'frontier') {
      if (['1','2','3'].includes(params.get('layer'))) $('depth').value = params.get('layer');
      selectedPoint = (params.get('point') || '').split(',').join(' / ');
    }
    if (scope && Object.hasOwn(titles,start)) scopes[start] = scope;
    $('singleFront').onclick = () => {
      scopes.frontier = 'singles';
      selectedPoint = '';
      $('depth').value = '1';
      switchView('frontier');
    };
    $('views').onclick = e => { if (e.target.dataset.view) switchView(e.target.dataset.view); };
    $('insightScope').onchange = () => {
      scopes[view] = scopeId();
      page = 0;
      selectedPoint = '';
      syncUrl(task);
      render();
    };
    $('depth').onchange = () => { selectedPoint = ''; syncUrl(task); if (data) frontier(); };
    $('verdict').onchange = () => { page = 0; if (data) rules(); };
    const move = n => { page += n; rules(); $('insights').scrollIntoView({block:'start'}); };
    $('prevPage').onclick = () => move(-1);
    $('nextPage').onclick = () => move(1);
    new ResizeObserver(() => { if (view === 'frontier' && data) draw(points()); }).observe($('skyline'));
    switchView(start);
  }
  return {init, update, openProgram:()=>switchView('custom')};
})();
