'use strict';
// 统计方案只向同一个看板提交文本。任务、版本和请求序号共同隔离旧的轮询响应。
const statistics = (() => {
  let task, version = 0, serial = 0, report, stamp, page = 0, pending = false, retry, dirty = false;
  const size = 25;
  const node = (tag, text, cls) => {
    const el = document.createElement(tag);
    if (text != null) el.textContent = text;
    if (cls) el.className = cls;
    return el;
  };
  const supported = () => task && !history(task);
  const compact = () => /^\s*存储\s*=\s*仅结果\s*$/m.test(text());
  const example = () => config.metricExamples[$('metricSamples').value];
  const text = () => $('metricText').value.trim();
  function mapText(spec) {
    return Object.entries(config.mapOptions).map(([key,[label, names]]) =>
      `${label} = ${(key==='script' ? config.scripts : names)[spec[key]]}`).join('\n');
  }
  function sharedText() {
    const spec = supported() && !dirty ? current.spec : readSpec();
    const included = Object.values(config.mapOptions).some(([label])=>new RegExp(`^\\s*${label}\\s*=`, 'm').test(text()));
    return included ? text() : `${mapText(spec)}\n\n${text()}`;
  }
  function feedback(message, error=false) {
    $('metricPlan').replaceChildren();
    $('metricFeedback').textContent = message;
    $('metricFeedback').dataset.error = String(error);
  }
  function edit(open) {
    $('metricEditor').hidden = !open;
    $('editMetrics').textContent = open ? '收起编辑' : '编辑方案';
    $('editMetrics').setAttribute('aria-expanded', String(open));
  }
  function buttons() {
    const writable = current?.storage === '完整明细' && !compact() && !current?.readOnly;
    $('metricReplay').hidden = !writable;
    $('metricSeeds').hidden = $('metricMode').value !== 'selected';
    $('metricNew').disabled = busy || pending || !!current?.active || current?.stream?.online === false;
    $('metricApply').hidden = !writable;
    $('metricApply').disabled = busy || pending || !writable;
    $('checkMetrics').disabled = $('metricPause').disabled = pending;
    $('metricVersions').disabled = pending;
    $('metricTip').textContent = current?.readOnly && !dirty ? '版本不同，此任务只读。可复制方案后另建任务。' : !text() ? '只运行你声明的指标。复制说明给 Agent，再粘贴返回的方案。' : compact() ?
      '仅结果 · 只保留指定榜单、命中或汇总，不存逐图明细。更换问题需新建任务，不能追溯未保留的结果。' :
      '完整明细 · 保存方案采集的数据。可以在线换榜、改门槛；新增逐格指标可用本机补算。';
  }
  function reset() {
    ++serial;
    clearTimeout(retry);
    stamp = report = undefined;
    page = 0;
    $('metricTitle').textContent = '统计方案';
    $('metricTests').replaceChildren();
    $('metricCards').replaceChildren();
    $('metricCoverage').replaceChildren();
    $('metricReport').hidden = $('metricPause').hidden = true;
    $('metricProgress').textContent = '';
    $('metricProgress').dataset.error = 'false';
    $('metricMode').value = 'future';
    $('metricSeeds').value = '';
    feedback('');
  }
  function update(state) {
    if (task !== state.id) {
      const keepDraft = task === undefined && dirty;
      reset();
      task = state.id;
      version = 0;
      dirty = keepDraft;
      $('metricVersions').hidden = true;
      if (!keepDraft) $('metricText').value = '';
      $('metricFlag').textContent = keepDraft ? '草稿未应用' : '未应用';
      edit(true);
    }
    buttons();
    if (!supported()) {
      $('metricProgress').textContent = task ? '静态归档只读。可按左侧设置新建统计任务。' : '先核对左侧地图参数，再按方案新建。';
      return;
    }
    if (!pending && (!report || report.processed !== state.done || report.running)) load();
  }
  async function load() {
    if (pending || !supported() || $('customStats').hidden) return;
    clearTimeout(retry);
    const token = ++serial;
    const target = task;
    try {
      const res = await api('metrics?' + new URLSearchParams({id:task, version,view:$('metricCards').selectedIndex,page}));
      if (token !== serial || target !== current.id) return;
      if (!res.versions.length) {
        $('metricProgress').textContent = '旧记录仅供查看，请选择示例或粘贴方案新建任务。';
        report = {processed:current.done};
        return;
      }
      const menu = $('metricVersions');
      menu.hidden = !!res.reduced;
      if (menu.options.length !== res.versions.length || menu.options[0]?.value !== String(res.versions[0])) {
        menu.replaceChildren(...res.versions.map((v,i)=>new Option(`版本 ${v}${i?'':' · 最新'}`, v)));
      }
      menu.value = res.version;
      if (report?.version !== res.version && !dirty) {
        $('metricText').value = res.text;
        edit(!!res.error);
      }
      report = res;
      buttons();
      $('metricFlag').textContent = dirty ? '草稿未应用' : `版本 ${res.version}`;
      const r = res.result;
      $('metricTitle').textContent = r.name || '统计方案';
      $('metricProgress').dataset.error = String(!!res.error);
      $('metricPause').hidden = !res.replay || !res.paused && (res.processed >= res.stop || !!res.error);
      $('metricPause').textContent = res.paused ? '继续补算' : '暂停补算';
      const missing = r.valid - r.covered;
      const mode = res.mode === 'selected' ? '指定种子补算 · 非全量样本 · ' : '';
      const volume = !res.reduced && current.done >= 128 && current.bytes ? ` · 按本任务已用空间估算 ${fmt(Math.round(current.bytes/current.done*10000/2**20))} MiB/万张` : '';
      $('metricProgress').textContent = res.error || `${res.paused && res.replay?'补算已暂停 · ':''}${mode}${res.running?'汇总中':'已汇总'} ${fmt(res.processed)} / ${fmt(res.total)} 张 · 共同覆盖 ${fmt(r.covered)} 张 · 筛选后 ${fmt(r.selected)} / ${fmt(r.objects)} 个对象` +
        (res.replayed ? ` · 本次已补算 ${fmt(res.replayed)} 张` : '') + (missing ? ` · ${fmt(missing)} 张缺列，各榜按有效样本统计` : '') +
        (res.stop ? ` · 应用时已提交 ${fmt(res.stop)} 张` : '') + volume;
      if (!res.processed && res.running) { retry = setTimeout(load, 400); return; }
      const sig = [res.version, res.processed, res.replayed, page].join(':');
      if (stamp !== sig) {
        stamp = sig;
        $('metricCoverage').replaceChildren(...Object.entries(r.coverage).map(([key,n])=>node('span', `${key} ${fmt(n)} / ${fmt(r.valid)}`)));
        $('metricTests').replaceChildren(...Object.entries(r.tests).map(([name,[hits,total]])=>{
          const card = node('article', null, 'panel');
          card.append(node('b',name), node('strong',percent(hits,total)),
            node('div',`${r.denominator} · ${fmt(hits)} / ${fmt(total)}` + (hits ? ` · 约 ${fmt(Math.round(total/hits))} 取 1` : ''),'hint'));
          return card;
        }));
        for (const [name,value] of Object.entries(r.scalars || {})) {
          const card = node('article', null, 'panel');
          card.append(node('b',name), node('strong',value == null ? '—' : fmt(value)),
            node('div',`统计量 · ${fmt(r.sumCount)} 个共同有效对象`,'hint'));
          $('metricTests').append(card);
        }
        const cards = $('metricCards'), old = cards.selectedIndex;
        cards.replaceChildren(...r.views.map((v,i)=>new Option(`${v.kind} · ${v.name}`,i)));
        cards.selectedIndex = old>=0 && old<r.views.length ? old : 0;
        $('metricReport').hidden = !r.views.length;
        if (r.views.length) draw();
      }
      if (res.running) retry = setTimeout(load, 500);
    } catch(e) {
      if (token === serial) { edit(true); feedback(e.message, true); }
    }
  }
  function frontier(view) {
    const svg = document.createElementNS('http://www.w3.org/2000/svg','svg');
    svg.setAttribute('viewBox','0 0 540 175');
    svg.setAttribute('aria-label','帕累托前沿');
    const add = (type, attrs, text) => {
      const el = document.createElementNS(svg.namespaceURI, type);
      for (const [attr,value] of Object.entries(attrs)) el.setAttribute(attr, value);
      if (text != null) el.textContent = text;
      svg.append(el);
      return el;
    };
    const dims = view.axes.map(([name])=>{
      const values = view.rows.map(r=>r.values[name]);
      const low = Math.min(...values), high = Math.max(...values);
      return {name, low, high, at:r=>high === low ? .5 : (r.values[name]-low)/(high-low)};
    });
    const [x,y,z] = dims;
    for (const [v,px] of [[0,56],[.5,278],[1,500]]) {
      add('line',{x1:px,x2:px,y1:24,y2:145});
      add('text',{x:px,y:165,'text-anchor':'middle'},fmt(x.low+(x.high-x.low)*v));
      add('line',{x1:56,x2:500,y1:145-121*v,y2:145-121*v});
      add('text',{x:45,y:149-121*v,'text-anchor':'end'},fmt(y.low+(y.high-y.low)*v));
    }
    view.rows.forEach((r,i)=>{
      const point = add('circle',{cx:56+444*x.at(r),cy:145-121*y.at(r),r:z?4+6*z.at(r):5,opacity:.78});
      const title = document.createElementNS(svg.namespaceURI,'title');
      title.textContent = dims.map(d=>`${d.name} ${r.values[d.name]}`).join(' · ');
      point.append(title);
      point.onclick = () => { page=Math.floor(i/size); draw(); $('metricTable').rows[i%size+1]?.scrollIntoView({block:'nearest'}); };
    });
    $('metricPlot').append(svg);
  }
  function draw() {
    const r = report.result, view = r.views[+$('metricCards').value];
    $('metricPlot').replaceChildren();
    const table = $('metricTable');
    table.replaceChildren();
    $('metricScroll').hidden = $('metricPager').hidden = true;
    if (view.summary) {
      const {count,low,high,mean} = view.summary;
      $('metricCaption').textContent = count ? `覆盖 ${fmt(view.coverage)} 张地图 · ${fmt(count)} 个有效值 · 最小 ${fmt(low)} · 平均 ${fmt(mean)} · 最大 ${fmt(high)}` : '暂无有效值';
      return;
    }
    if (view.hist) {
      const total = sum(view.hist.map(b=>b[1]));
      $('metricCaption').textContent = `覆盖 ${fmt(view.coverage)} 张地图 · 按对象统计 · ${fmt(total)} 个有效值`;
      const peak = Math.max(...view.hist.map(b=>b[1]));
      for (const [x,n] of view.hist) {
        const line = node('div',null,'bin'), bar = node('i');
        bar.style.width = `${100*n/peak}%`;
        line.append(node('b',fmt(x)),bar,node('span',fmt(n)),node('span',percent(n,total)));
        $('metricPlot').append(line);
      }
      return;
    }
    const matched = view.kind === '命中';
    const axes = view.axes.map(([n])=>n), total = matched ? view.count : view.rows.length;
    const front = view.kind === '前沿';
    const pages = Math.ceil(total/size);
    page = Math.max(0, Math.min(page,pages-1));
    if (matched && view.page !== page) { stamp=undefined; load(); return; }
    const description = matched ? `命中 ${fmt(view.hitMaps)} 张地图 · 按地图序号保存全部位置` : front ? '横轴、纵轴' + (axes.length === 3?'、点大小':'') + '依次为 ' + axes.join(' / ') + '，同值展示一例' :
      (view.kind==='分组榜' ? `按 ${axes[0]} 分组 · ` : '') + `按 ${axes.at(-1)} ${view.axes.at(-1)[1]>0?'降序':'升序'}`;
    $('metricCaption').textContent = total ? `${description} · 覆盖 ${fmt(view.coverage)} 张 · ${fmt(total)} 条` : '暂无匹配对象，请检查指标覆盖范围或筛选条件。';
    if (!total) return;
    if (front) frontier(view);
    $('metricScroll').hidden = false;
    const header = table.createTHead().insertRow();
    const names = [...new Set([...axes,...r.names])];
    for (const col of ['序号','地图种子','位置',...names,...(front?['同值对象']:[])]) header.append(node('th',col));
    const body = table.createTBody();
    (matched ? view.rows : view.rows.slice(page*size,(page+1)*size)).forEach((row,i)=>{
      const tr = body.insertRow();
      tr.insertCell().textContent = String(page*size+i+1);
      const copy = node('button',String(row.seed),'copySeed');
      copy.dataset.seed = row.seed;
      tr.insertCell().append(copy);
      const cell = tr.insertCell(), at = Math.max(0,row.tile);
      const xy = [at%row.width,Math.floor(at/row.width)];
      cell.textContent = row.wonder ? wonderName(row.wonder) : row.tile < 0 ? '全图' : xy.join(', ');
      minimap.attach(cell, task, {...row,xy,position:[at],whole:row.tile<0,caption:`${view.name} · ${cell.textContent}`}, -1, config);
      for (const key of names) {
        const td = tr.insertCell();
        td.textContent = row.values[key] == null ? '—' : fmt(row.values[key]);
        if (axes.includes(key)) td.dataset.axis = '1';
      }
      if (front) tr.insertCell().textContent = fmt(row.ties);
    });
    $('metricPager').hidden = pages<=1;
    $('metricPages').textContent = `第 ${page+1} / ${pages} 页`;
    $('metricPrev').disabled = !page;
    $('metricNext').disabled = page+1 >= pages;
  }
  async function start() {
    if (busy || pending || current.active || !form.reportValidity()) return;
    const spec = readSpec(), draft = text(), token = ++serial;
    pending = true;
    buttons();
    try {
      const info = await api('metrics/check', {text:draft});
      if (token !== serial || draft !== text()) return;
      if (!info.explicit) throw new Error('请为方案添加至少一个输出结果');
      if (Object.entries(info.settings).some(([k,v])=>spec[k] !== v)) {
        Object.assign(spec,info.settings);
        if (!window.confirm(`将用方案中的地图设置新建任务，种子范围和线程沿用左侧。\n\n${mapText(spec)}\n\n确认新建？`)) return;
      }
      await action('metrics/start', {spec, text:draft});
    } catch(e) { if (token === serial) { edit(true); feedback(e.message,true); } }
    finally { pending=false; buttons(); load(); }
  }
  async function submit(apply) {
    if (pending) return;
    const token = ++serial;
    pending = true;
    buttons();
    const body = {text:text(), id:task, mode:$('metricReplay').hidden?'future':$('metricMode').value};
    if (body.mode === 'selected') body.seeds = $('metricSeeds').value.split(/[,，\s]+/).filter(Boolean).map(Number);
    try {
      const info = await api('metrics/check',body);
      if (token !== serial || body.text !== text()) return;
      if (!info.explicit) throw new Error('请为方案添加至少一个输出结果');
      if (apply && info.differentMap) {
        feedback('方案校验通过，但地图设置与当前任务不同，请新建统计任务。',apply);
        return;
      }
      if (!apply) {
        const message = info.storage === '仅结果' ? '计算端按批汇总，不可重新排名' :
          info.differentMap ? '地图参数不同，需新建' : info.newTaskOnly ? '需另建任务' : !info.newColumns ? '按需采集，历史缺失项可补算' :
          info.newColumns.length ? `需新增：${info.newColumns.join('、')}，历史缺列可补算` : '可复用当前采集列';
        feedback(`${info.stage} · ${info.storage} · ${message}${info.stopAfter ? ` · 命中 ${info.stopAfter} 张即停` : ''}`);
        $('metricPlan').replaceChildren(...info.outputs.map(({kind,name,limit})=>
          node('span',`${name} · ${kind}${limit ? ' '+limit : ''}`)));
        return;
      }
      await api('metrics/apply',body);
      if (token !== serial) return;
      dirty = false;
      version = 0;
      reset();
      toast('方案已保存');
    } catch(e) { if (token === serial) feedback(e.message,true); }
    finally { pending=false; buttons(); if (!report || report.running) load(); }
  }
  async function pauseReplay() {
    if (pending || !report?.replay) return;
    const token = ++serial;
    pending = true;
    buttons();
    try {
      await api('metrics/pause', {id:task, version:report.version, paused:!report.paused});
      if (token === serial) stamp = undefined;
    } catch(e) { if (token === serial) toast(e.message); }
    finally { pending=false; buttons(); load(); }
  }
  async function copy(value) {
    try {await navigator.clipboard.writeText(value); toast('已复制');}
    catch {window.prompt('请手动复制',value);}
  }
  function init() {
    for (const key of Object.keys(config.metricExamples)) $('metricSamples').add(new Option(key,key));
    $('metricSamples').onchange = () => {
      if (!example()) return;
      $('metricText').value = example();
      $('metricSamples').value = '';
      $('metricText').oninput();
    };
    $('metricText').oninput = () => { dirty = true; $('metricFlag').textContent='草稿未应用'; feedback(''); buttons(); };
    $('metricVersions').onchange = e => {reset(); dirty=false; version=+e.target.value; load();};
    $('metricMode').onchange = buttons;
    $('editMetrics').onclick = () => edit($('metricEditor').hidden);
    $('metricNew').onclick = start;
    $('checkMetrics').onclick = () => submit(false);
    $('metricApply').onclick = () => submit(true);
    $('metricCards').onchange = () => {page=0; draw();};
    $('metricPrev').onclick = () => {page--; draw();};
    $('metricNext').onclick = () => {page++; draw();};
    $('metricPause').onclick = pauseReplay;
    $('metricCopy').onclick = () => copy(sharedText());
    $('metricGuide').onclick = () => copy(`请按我的需求生成一份可直接粘贴的文明 VI 天然统计方案，只返回纯文本，不写 JS、Python 或 C++。不要添加无关榜单，必须至少声明一个结果、统计量或概率。请完整保留以下地图配置行（可按我的需求修改），种子范围和线程由我在网页选择。\n${mapText(readSpec())}\n地图类型可选：${config.scripts.join('、')}。每行 字段 = 值，指标名用无标点中文，最多16项原始指标。\n地图摘要支持陆地孤品数、可坐城数、奇观数、最近双奇观距离。奇观受益区只含有正加成的普通陆格。指定奇观与全部可坐城格需要实时采集。对象=地图时可用 全图.孤品、全图.奢侈 等。逐格函数支持计数、求和、前N求和、最大值、最小值，内层用格.一环.计数(邻格.林丘)。可用格.有资源、格.陆地、格.湖泊、格.丘陵、格.淡水、格.沿海、格.可坐城、格.粮锤、格.总产出等。\n存储 = 完整明细（可改榜补算；按需附存 = 地图摘要, 奇观受益区）或 仅结果（只存聚合、候选，不支持改榜）。结果.名称 = 排行榜(指标) / 分布(指标) / 汇总(指标) / 分组榜(分组列,排序列) / 前沿(指标1,指标2) / 命中。独立条件用 条件.名称 = 比较式，保留.名称 = 1到100 和 每图.名称 = 最佳或全部 仅用于榜单。命中仅限仅结果，逐条保存，必须有条件或全局筛选。可选 停止 = 命中结果名, 地图数。\n筛选作用于所有结果，概率不改变其他结果。自定义统计量用 累计.量名 = 对象公式 按筛选后对象相加，再用 计算.统计量名 = 累计量之间的公式。可以引用之前的统计量，不能直接引用原始列。所有累计量取共同有效的对象。\n派生与筛选只用已命名的指标、四则运算、比较、&&、||、min、max、sqrt、abs、log10。分母可选全部地图/有对象地图/全部对象。每图=最佳或全部。每榜=1到100。汇总=指标名1,指标名2 计算各列均值、最小值、最大值。前沿用2或3列，↓取小。\n奇观：${Object.values(config.wonders||{}).join('、')}\n资源：${Object.values(config.resources||{}).join('、')}\n示例（独立方案，不要混用对象）：\n${Object.values(config.metricExamples).join('\n\n')}`);
  }
  return {init, update, start};
})();
