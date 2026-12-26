'use strict';
// 统计方案只向同一个看板提交文本。任务、版本和请求序号共同隔离旧的轮询响应。
const statistics = (() => {
  let task, version = 0, serial = 0, report, stamp, page = 0, pending = false, retry, dirty = false;
  const size = 25;
  let link = new URLSearchParams(location.search);
  const node = (tag, text, cls) => {
    const el = document.createElement(tag);
    if (text != null) el.textContent = text;
    if (cls) el.className = cls;
    return el;
  };
  // 用已运行版本的表达式解释指标。名称可由用户任意指定，不能按名字猜口径。
  let rules = new Map();
  function definitions(source) {
    const fields = new Map();
    for (const line of source.split('\n')) {
      const i=line.indexOf('=');
      if (i>0 && !line.trimStart().startsWith('#')) fields.set(line.slice(0,i).trim(),line.slice(i+1).trim());
    }
    return fields;
  }
  const goldenRing = 'if(帕依提提.存在,帕依提提.一环.计数(格.出生距离<=3&&格.陆地&&!(格.沙漠&&!格.丘陵)&&格.可见粮锤>=3),0)';
  const cappedWonder = /^if\((.+)\.存在,min\(13,\1\.出生距离\),13\)$/;
  function explain(expr) {
    const f=expr.replace(/\s/g,'');
    const radius=rules.get('覆盖半径') ?? 3;
    const meanings={
      '中心.一环.求和(格.可见文化)':'一环所有普通格的可见文化合计，不是首回合收入。',
      '中心.一环.计数(格.可见粮锤>=5)':'一环内单格可见粮食与生产力合计至少为 5 的格数。',
      '中心.二环.前N求和(1,格.可见粮锤,格.奇观邻接数>0&&格.可见文化>=4)':'一至二环内紧邻自然奇观且至少 4 文化的地块中，取同一格最高粮锤。没有则为 0。',
      '中心.二环.前N求和(2,格.可见金币,格.奇观邻接数>0&&格.可见文化>=2)':'一至二环内紧邻奇观且至少 2 文化的格子，取金币最高的两格相加。',
      '中心.二环.前N求和(2,格.可见科技,格.奇观邻接数>0)':'一至二环内紧邻奇观的地块，取可见科技最高的两格相加。',
      '中心.二环.计数(格.奇观邻接数>0&&格.可见粮锤>=4)':'一至二环内紧邻任意奇观的 4 粮锤以上地块数。',
      '中心.三环.计数(格.森林)':'三环内森林总格数，含平地林，不含雨林。未判断逐格砍伐资格。',
      '中心.三环.计数(格.林丘)':'三环内有森林或雨林的丘陵数，不含平地林。',
      '中心.三环.计数(格.陆地&&格.奢侈)':'三环内陆地奢侈品的地块数，重复品种分别计算。',
      '中心.三环.计数(格.沙漠&&!格.丘陵&&格.无地貌&&格.可坐城&&格.资源编号<0)':'三环内无地貌、无资源（也不含地脉）的可坐城平沙。仅作为金字塔候选，未模拟实际建造。',
      [goldenRing]:'黄金国一环固定 9 格。首都三环内、非平沙、可见粮锤至少 3 的普通陆格才计入。山、水、低产和圈外格均扣名额。含出生格，取落城前地力。',
      'if(帕依提提.存在,帕依提提.一环.求和(格.可见粮锤,格.出生距离<=3&&格.陆地&&!(格.沙漠&&!格.丘陵)),0)':'黄金国一环且在首都三环内的非平沙普通陆格，可见粮锤之和。含不足 3 粮锤的格子和落城前的出生格，不是每回合收入。',
      '中心.三环.计数(格.沙漠&&!格.丘陵&&格.无地貌&&格.可坐城&&格.资源编号<0)-if(帕依提提.存在,帕依提提.一环.计数(格.出生距离>0&&格.出生距离<=3&&格.沙漠&&!格.丘陵&&格.无地貌&&格.可坐城&&格.资源编号<0),0)':'首都一至三环无地貌、无资源的可坐城平沙，扣除黄金国一环内的候选，避免金字塔占用加成格。',
      '九格命中':'累计满吃黄金国为 9/9 的地图数，不要求圈外平沙、淡水或石头。',
      '中心.三环.最小值(格.出生距离,格.石头)':'三环内最近石头的直线格距，没有则显示 —。',
      '中心.三环.最小值(格.出生距离,格.沙漠&&!格.丘陵&&格.无地貌&&格.可坐城&&格.资源编号<0)':'三环内最近的空平沙候选，排除地脉。格数不是移动回合，没有则显示 —。',
      '自然奇观.计数(格.出生距离<=10)':'距离首都出生格十格内的自然奇观座数。多格奇观只算一次。',
      '自然奇观.最小值(格.出生距离)':'离出生格最近的自然奇观，按最近占格取直线格距。',
      '自然奇观.第N小(2,格.出生距离)':'第二近的另一座奇观到出生格的直线格距，不是两座奇观之间的距离。',
      '分城.计数(true)':'同一套布局中满足下列条件且排除城距冲突的分城数，不含首都。不是最大可建城数。',
      '布局.计数(格.沿海)':'这套布局中所有沿海城市的数量。首都沿海时也计入。',
      '布局.计数(格.同陆块)':'与出生点在同一片连续陆地上的城市数，含首都。山脉不切断陆块。',
      '分城.计数(格.异大陆)':'大陆编号与首都不同的分城数。同一座岛也可能跨越多个大陆。',
      '覆盖区.计数(格.孤品)':`所有城心和周围 ${radius} 环内，全球只有一个产地的奢侈品数量。重叠地块只算一次，不代表已占有。`,
      '覆盖区.去重计数(格.奇观编号,格.奇观)':`城心和周围 ${radius} 环内的自然奇观座数。多格奇观只算一座，不是受加成的格数。`,
      '覆盖区.去重计数(格.资源编号,格.奢侈)':`城心和周围 ${radius} 环内的奢侈品种类数。多个相同产地只算一种。`,
      '布局.计数(true)':'首都与选出的分城总数。这是一套可行布局，不是最多能铺的城数。',
      '候选.计数(true)':'符合条件的分城候选格数。还没有排除候选格之间的城距冲突。',
      '文明.计数(格.陆海可达)':'不穿越深海，从玩家出生格可以走到的其他文明起点数，不等于已相遇。'
    };
    if (Object.hasOwn(meanings,f)) return meanings[f];
    let m=f.match(cappedWonder);
    if (m) return `到${m[1]}最近占格的直线距离。13 表示超过 12 格或未生成，不是精确距离。`;
    m=f.match(/^中心\.一环\.前N求和\((\d+),格\.可见(粮锤|生产力|总产出)\)$/);
    if (m) return `首都一环按${m[2]}单独取最好的 ${m[1]} 格相加，不含城心。`+
      (m[2]==='总产出'?'六项可见产出取自同一格，未经加权。':'不同列选中的地块可能不同。');
    m=f.match(/^自然奇观\.求和\(格\.一环\.前N求和\(2,邻格\.可见粮锤,邻格\.陆地\),格\.奇观次序==(\d+)&&格\.出生距离<=(\d+)\)$/);
    if (m) return `第 ${m[1]} 近的奇观，整座一环去重后取最强两块陆地的粮锤和。超过 ${m[2]} 格或没有则为 0。`;
    m=f.match(/^布局\.计数\(格\.沿海&&格\.陆海步数<=(\d+)\)$/);
    if (m) return `从出生点走陆地、浅海或湖泊，${m[1]} 步内可达的布局沿海城数。含沿海首都，步数不是回合数。`;
    m=f.match(/^分城\.计数\(!格\.对手陆海可达\|\|格\.对手陆海步数>=格\.陆海步数\+(\d+)\)$/);
    if (m) return `比最近对手至少少走 ${m[1]} 步，或对手无法到达的分城数。不含首都，不能保证实战不被抢。`;
    m=f.match(/^(文明|城邦)\.计数\((格\.沿海&&)?格\.陆海可达&&格\.陆海步数<=(\d+)\)$/);
    if (m) return `从出生点经陆地、浅海或湖泊，${m[3]} 步内可达的${m[1]==='文明'?'其他文明':'城邦'}${m[2]?'沿海':''}起点数。不是实际相遇数或可通商城市数。`;
    m=f.match(/^布局\.第N小\((\d+),格\.一环\.前N求和\((\d+),邻格\.可见粮锤\)\)$/);
    if (m) return `每座城取一环内可见粮食与生产力之和最高的 ${m[2]} 格相加，再取所有城市中第 ${m[1]} 低的值。不是平均值，不足 ${m[1]} 城时无值。`;
    if (f.includes('陆海步数')) return '陆海步数是经陆地、浅海和湖泊的最短路径长度，不是实际回合数。';
    return '';
  }
  function describe(name,kind) {
    if (kind==='同值') return '前沿各项指标取值完全相同的对象数量。图上只显示其中一个代表，数量不一定等于地图数。';
    const expr=rules.get(`${kind}.${name}`) ?? (kind==='指标' ? rules.get(`派生.${name}`) : null);
    if (!expr) return '';
    const lines=[];
    if (kind==='概率') {
      lines.push(`满足以下条件的比例，分母为${report.result.denominator}中可判定的样本。`,expr.replaceAll('&&','且').replaceAll('||','或').replaceAll('>=','≥').replaceAll('<=','≤'));
    } else {
      lines.push(explain(expr));
      if (/布局\.|分城\.|覆盖区\./.test(expr)) {
        const rule=rules.get('分城条件') || '';
        const limits=rule.replace(/\s/g,'').match(/^格\.沿海&&格\.陆海可达&&格\.陆海步数<=(\d+)&&\(!格\.对手陆海可达\|\|格\.陆海步数<格\.对手陆海步数\)$/);
        if (limits) lines.push(`分城只选 ${limits[1]} 步内的沿海城址，且我方路径比所有对手短，或对手不可达。`);
        else if (rule) lines.push(`分城条件：${rule}`);
      }
      lines.push(`${kind==='计算'?'计算':'公式'}：${expr}`);
    }
    return lines.filter(Boolean).join('\n');
  }

  // 浮层挂到页面根部，避免被表格滚动框裁掉。每次只允许一个待重建的缩略图。
  let activeTip, deferred=false;
  function dismiss() {
    if (!activeTip) return;
    const {anchor,card,controller,timer}=activeTip;
    activeTip=null;
    clearTimeout(timer);
    controller.abort();
    anchor.removeAttribute('aria-describedby');
    card.remove();
    if (deferred) { deferred=false; clearTimeout(retry); retry=setTimeout(load,150); }
  }
  function place(anchor,card) {
    const r=anchor.getBoundingClientRect(), gap=12, w=card.offsetWidth, h=card.offsetHeight;
    const right=document.documentElement.clientWidth-w-gap, bottom=innerHeight-h-gap;
    let left=r.right+gap, top=(r.top+r.bottom-h)/2;
    if (left>right) left=r.left-w-gap;
    if (left<gap) {
      left=(r.left+r.right-w)/2;
      top=r.bottom+gap<=bottom ? r.bottom+gap : r.top-h-gap;
    }
    card.style.left=Math.max(gap,Math.min(left,right))+'px';
    card.style.top=Math.max(gap,Math.min(top,bottom))+'px';
  }
  function hover(anchor,render) {
    const show=()=>{
      if (activeTip?.anchor===anchor || $('mini').open) return;
      dismiss();
      const card=node('div',null,'statTip');
      card.id='statTip'; card.setAttribute('role','tooltip');
      anchor.setAttribute('aria-describedby',card.id);
      activeTip={anchor,card,controller:new AbortController()};
      render(activeTip);
      document.body.append(card);
      place(anchor,card);
    };
    const hide=()=>{if(activeTip?.anchor===anchor) dismiss();};
    anchor.onpointerenter=e=>{if(e.pointerType!=='touch') show();};
    anchor.onpointerleave=anchor.onblur=hide;
    anchor.onfocus=()=>{if(anchor.matches(':focus-visible')) show();};
    anchor.onclick=show;
  }
  function help(el,name,kind='指标') {
    const detail=describe(name,kind==='覆盖'?'指标':kind);
    if (!detail) return el;
    el.tabIndex=0; el.classList.add('metricHelp');
    hover(el,({card})=>{
      card.append(node('b',name),node('p',detail));
      if (kind==='覆盖') card.append(node('small','有这一列数据的地图数 / 有效地图数，不是命中率。'));
    });
    return el;
  }
  function mapItem(row,view) {
    const at=Math.max(0,row.tile), xy=[at%row.width,Math.floor(at/row.width)];
    const location=row.wonder ? wonderName(row.wonder) : row.tile<0 ? '全图' : xy.join(', ');
    // 表格与散点使用同一份已应用快照。选格可变，原始出生格不可变。
    const opening=rules.get('对象')==='文明开局' && row.tile>=0 ? {
      tile:row.tile,leader:rules.get('领袖'),game:Number(rules.get('游戏种子') ?? 93300000),
      ai:rules.has('随机AI')?Number(rules.get('随机AI')):undefined,
      minors:rules.has('城邦数')?Number(rules.get('城邦数')):undefined,water:rules.get('水上资源')!=='排除'
    } : undefined;
    return {...row,xy,opening,planVersion:report.version,position:[at],whole:row.tile<0,location,caption:`${view.name} · ${location}`};
  }
  function previewPoint(point,row,view) {
    const id=task, item=mapItem(row,view), axes=view.axes.map(([name])=>name);
    point.setAttribute('aria-label',`查看地图 ${row.seed}，${axes.map(k=>k+' '+row.values[k]).join('，')}`);
    point.setAttribute('role','button');
    point.setAttribute('tabindex','0');
    hover(point,tip=>{
      const {card,controller:{signal}}=tip;
      card.classList.add('pointTip');
      const heading=node('div',null,'row');
      heading.append(node('b',`地图 ${row.seed}`),node('small',item.location));
      const scores=node('div',null,'pointValues');
      for (const key of axes) {
        const col=node('span',key); col.append(node('strong',fmt(row.values[key]))); scores.append(col);
      }
      const frame=node('div','正在预览地形…','pointMap'), legend=node('small','点击圆点打开交互地图');
      card.append(heading,scores,frame,legend);
      tip.timer=setTimeout(async()=>{
        const canvas=node('canvas');
        try {
          const key=await minimap.thumbnail(canvas,id,item,signal);
          if (signal.aborted) return;
          frame.replaceChildren(canvas);
          legend.textContent=key+' · 点击圆点看大图';
        } catch(e) {
          if (!signal.aborted) frame.textContent=e.message;
        }
        if (!signal.aborted) place(point,card);
      },160);
    });
    const open=()=>{
      dismiss();
      minimap.open(id,item,-1,config,integration?.candidate(id,item,-1));
    };
    point.onclick=open;
    point.onkeydown=e=>{if(e.key==='Enter' || e.key===' ') {e.preventDefault();open();}};
  }

  const supported = () => task && !history(task);
  const matrix = () => /^\s*存储\s*=\s*指标矩阵\s*$/m.test(text());
  const compact = () => matrix() || /^\s*存储\s*=\s*仅结果\s*$/m.test(text());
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
    $('metricMatrix').hidden = !config.freeFrontier || !text() || matrix();
    $('metricSeeds').hidden = $('metricMode').value !== 'selected';
    $('metricNew').disabled = busy || pending || !!current?.active || current?.stream?.online === false;
    $('metricApply').hidden = !writable;
    $('metricApply').disabled = busy || pending || !writable;
    $('checkMetrics').disabled = $('metricPause').disabled = pending;
    $('metricVersions').disabled = pending;
    $('metricTip').textContent = current?.readOnly && !dirty ? '版本不同，此任务只读。可复制方案后另建任务。' : !text() ? '只运行你声明的指标。复制说明给 Agent，再粘贴返回的方案。' : matrix() ?
      '指标矩阵 · 新任务按对象保存筛选后的指标和重建信息，可随时跨榜重排 2–8 维。不能补算新列；全部城址会显著增加体积。' : compact() ?
      '仅结果 · 只保留指定榜单、命中或汇总，不存逐图明细。更换问题需新建任务，不能追溯未保留的结果。' :
      '完整明细 · 保存方案采集的数据。可以在线换榜、改门槛；新增逐格指标可用本机补算。';
  }
  function reset() {
    deferred=false; dismiss(); free.reset();
    ++serial;
    clearTimeout(retry);
    stamp = report = undefined;
    page = 0;
    $('metricTitle').textContent = '统计方案';
    $('metricTests').replaceChildren();
    $('metricCards').replaceChildren();
    $('metricProjection').replaceChildren();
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
      if (res.version!==report?.version || res.text!==report?.text) {
        dismiss();
        rules=definitions(res.text);
        $('metricCards').replaceChildren();
        $('metricProjection').replaceChildren();
        page=0;
        stamp=undefined;
      }
      report = res;
      free.update();
      buttons();
      $('metricFlag').textContent = dirty ? '草稿未应用' : `版本 ${res.version}`;
      const r = res.result;
      $('metricTitle').textContent = r.name || '统计方案';
      $('metricProgress').dataset.error = String(!!res.error);
      $('metricPause').hidden = !res.replay || !res.paused && (res.processed >= res.stop || !!res.error);
      $('metricPause').textContent = res.paused ? '继续补算' : '暂停补算';
      const missing = r.valid - r.covered;
      const mode = res.mode === 'selected' ? '指定种子补算 · 非全量样本 · ' : '';
      const volume = current.storage!=='仅结果' && current.done >= 128 && current.bytes ? ` · 按本任务已用空间估算 ${fmt(Math.round(current.bytes/current.done*10000/2**20))} MiB/万张` : '';
      $('metricProgress').textContent = res.error || `${res.paused && res.replay?'补算已暂停 · ':''}${mode}${res.running?'汇总中':'已汇总'} ${fmt(res.processed)} / ${fmt(res.total)} 张 · 共同覆盖 ${fmt(r.covered)} 张 · 筛选后 ${fmt(r.selected)} / ${fmt(r.objects)} 个对象` +
        (res.replayed ? ` · 本次已补算 ${fmt(res.replayed)} 张` : '') + (missing ? ` · ${fmt(missing)} 张缺列，各榜按有效样本统计` : '') +
        (res.stop ? ` · 应用时已提交 ${fmt(res.stop)} 张` : '') + volume;
      if (!res.processed && res.running) { retry = setTimeout(load, 400); return; }
      const sig = [res.version, res.processed, res.replayed, page].join(':');
      // 每秒刷新计数，查看浮层时暂缓替换锚点，移开后按最新快照补画。
      if (stamp !== sig && activeTip) deferred=true;
      else if (stamp !== sig) {
        stamp = sig;
        $('metricCoverage').replaceChildren(...Object.entries(r.coverage).map(([key,n])=>help(node('span', `${key} ${fmt(n)} / ${fmt(r.valid)}`),key,'覆盖')));
        $('metricTests').replaceChildren(...Object.entries(r.tests).map(([name,[hits,total]])=>{
          const card = node('article', null, 'panel');
          const partial = r.denominator==='全部地图' && total<r.valid;
          card.append(help(node('b',name),name,'概率'), node('strong',percent(hits,total)),
            node('div',`${partial ? '可判定地图' : r.denominator} · ${fmt(hits)} / ${fmt(total)}` + (hits ? ` · 约 ${fmt(Math.round(total/hits))} 取 1` : ''),'hint'));
          if (partial)
            card.append(node('div',`缺列或缺值：${fmt(r.valid-total)} 张未计入分母`,'hint'));
          return card;
        }));
        for (const [name,value] of Object.entries(r.scalars || {})) {
          const card = node('article', null, 'panel');
          card.append(help(node('b',name),name,'计算'), node('strong',value == null ? '—' : fmt(value)),
            node('div',`统计量 · ${fmt(r.sumCount)} 个共同有效对象`,'hint'));
          $('metricTests').append(card);
        }
        // 同版本的榜单定义不变，轮询时不要重建用户正在操作的菜单。
        const cards = $('metricCards');
        if (!cards.length) {
          for (const [i,v] of r.views.entries()) {
            const type=v.kind==='前沿' ? (v.axes.length===2?'二维帕累托':'三维帕累托') : v.kind;
            cards.add(new Option(`${type} · ${v.name}`,i));
          }
          const initial=link?.get('front');
          const focus=initial && /^\d+$/.test(initial) && r.views[+initial]?.kind==='前沿';
          if (focus) cards.selectedIndex=+initial;
          dimensions(focus ? link : null);
          if (focus) requestAnimationFrame(()=>$('metricReport').scrollIntoView({block:'start'}));
          link=null;
        }
        $('metricReport').hidden = !r.views.length;
        if (r.views.length) draw();
      }
      if (res.running) retry = setTimeout(load, 500);
    } catch(e) {
      if (token === serial) { edit(true); feedback(e.message, true); }
    }
  }
  function dimensions(initial=null) {
    const select=$('metricProjection'), view=report.result.views[+$('metricCards').value];
    $('metricThreshold').value='';$('metricGate').hidden=true;
    select.replaceChildren();
    select.hidden=view?.kind!=='前沿' || view.axes.length!==3;
    if (select.hidden) return;
    select.add(new Option('三维原榜',''));
    for (const [a,b] of [[0,1],[0,2],[1,2]]) {
      select.add(new Option(`二维 · ${view.axes[a][0]} × ${view.axes[b][0]}`,`${a},${b}`));
    }
    if (initial && ['0,1','0,2','1,2'].includes(initial.get('axes'))) {
      select.value=initial.get('axes');
      $('metricThreshold').value=initial.get('threshold') ?? '';
    }
  }
  // 三维上已被支配的点不可能提供新的二维前沿坐标。但同值对象可能已被淘汰，不能还原其数量。
  function project(view,pair) {
    $('metricGate').hidden=!pair;
    if (!pair || view.kind!=='前沿' || view.axes.length!==3) return view;
    const axes=pair.split(',').map(i=>view.axes[+i]);
    const [[x,dx],[y,dy]]=axes;
    // 第三轴只允许沿原优化方向收紧。若被淘汰的点达标，支配它的点也必达标。
    const [z,dz]=view.axes.find(axis=>!axes.includes(axis));
    const limit=$('metricThreshold').valueAsNumber;
    const op=dz>0?'>=':'<=';
    $('metricGate').firstElementChild.textContent=z+(dz>0?' ≥':' ≤');
    const gate=Number.isFinite(limit)?`${z} ${op} ${limit}`:'';
    const sorted=view.rows.filter(r=>!gate || dz*r.values[z]>=dz*limit);
    sorted.sort((a,b)=>dx*(b.values[x]-a.values[x]) || dy*(b.values[y]-a.values[y]) || a.seq-b.seq || a.tile-b.tile);
    let best=-Infinity;
    const rows=sorted.filter(r=>{
      const value=dy*r.values[y];
      if (value<=best) return false;
      best=value;return true;
    });
    return {...view,axes,rows,projected:true,gate};
  }
  function frontier(view, host=$('metricPlot'), channels=view.axes) {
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
    const dims = channels.map(([name])=>{
      const values = view.rows.map(r=>r.values[name]);
      const low = Math.min(...values), high = Math.max(...values);
      return {name, low, high, at:r=>high === low ? .5 : (r.values[name]-low)/(high-low)};
    });
    const [x,y,z,color] = dims;
    for (const [v,px] of [[0,56],[.5,278],[1,500]]) {
      add('line',{x1:px,x2:px,y1:24,y2:145});
      if (x.low!==x.high || v===.5) add('text',{x:px,y:165,'text-anchor':'middle'},fmt(x.low+(x.high-x.low)*v));
      add('line',{x1:56,x2:500,y1:145-121*v,y2:145-121*v});
      if (y.low!==y.high || v===.5) add('text',{x:45,y:149-121*v,'text-anchor':'end'},fmt(y.low+(y.high-y.low)*v));
    }
    if (view.axes.length===2 && view.rows.length>1) {
      const points=view.rows.map(r=>`${56+444*x.at(r)},${145-121*y.at(r)}`).join(' ');
      add('polyline',{points,fill:'none',stroke:'currentColor','stroke-opacity':.4,'stroke-width':1.5,'pointer-events':'none'});
    }
    view.rows.forEach(r=>{
      const point = add('circle',{cx:56+444*x.at(r),cy:145-121*y.at(r),r:z?4+6*z.at(r):5,opacity:.78});
      if (color) {
        const t=color.at(r);
        const rgb=[8,127,130].map((v,i)=>Math.round(v+([220,92,46][i]-v)*t));
        point.setAttribute('fill',`rgb(${rgb.join(',')})`);
      }
      previewPoint(point,r,view);
    });
    host.append(svg);
    return dims;
  }
  function draw() {
    dismiss();
    const r = report.result, view = project(r.views[+$('metricCards').value],$('metricProjection').value);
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
    const caption=$('metricCaption');
    caption.replaceChildren();
    if (!total) { caption.textContent='暂无匹配对象，请检查指标覆盖范围或筛选条件。'; return; }
    if (front) {
      const legend=node('span',null,'axisKeys');
      axes.forEach((name,i)=>{
        const axis=node('span',['横轴 ','纵轴 ','点大小 '][i]);
        axis.append(help(node('b',name),name),view.axes[i][1]>0?' ↑':' ↓');
        legend.append(axis);
      });
      const filter=[rules.get('条件.'+view.name),view.gate].filter(Boolean).join(' && ');
      if (filter) {
        const test=r.denominator==='全部地图' && Object.keys(r.tests).find(name=>rules.get('概率.'+name)===filter);
        const hits=test ? `（${fmt(r.tests[test][0])} 张达标）` : '';
        legend.append(node('b','入围条件：'+filter.replaceAll('>=','≥').replaceAll('<=','≤')+hits));
      }
      const note=view.projected?'二维投影 · 只含原三维榜有效样本，无法还原同值总数':'同值展示一例';
      caption.append(legend,`${note} · ${filter?'筛选前':''}覆盖 ${fmt(view.coverage)} 张 · ${fmt(total)} 个前沿点 · 悬停预览，点击看大图`);
      frontier(view);
    } else {
      if (matched) caption.append(`命中 ${fmt(view.hitMaps)} 张地图 · 按地图序号保存全部位置`);
      else {
        if (view.kind==='分组榜') caption.append('按 ',help(node('b',axes[0]),axes[0]),' 分组 · ');
        caption.append('按 ',help(node('b',axes.at(-1)),axes.at(-1)),view.axes.at(-1)[1]>0?' 降序':' 升序');
      }
      caption.append(` · 覆盖 ${fmt(view.coverage)} 张 · ${fmt(total)} 条`);
    }
    $('metricScroll').hidden = false;
    fillTable(table,view,page);
    $('metricPager').hidden = pages<=1;
    $('metricPages').textContent = `第 ${page+1} / ${pages} 页`;
    $('metricPrev').disabled = !page;
    $('metricNext').disabled = page+1 >= pages;
  }
  function fillTable(table,view,index) {
    const axes=view.axes.map(([n])=>n), front=view.kind==='前沿', matched=view.kind==='命中';
    const header = table.createTHead().insertRow();
    const names = [...new Set([...axes,...report.result.names])];
    const ninths = names.find(k=>(rules.get(`指标.${k}`)||'').replace(/\s/g,'')===goldenRing);
    const capped = new Set(names.filter(k=>cappedWonder.test((rules.get(`指标.${k}`)||'').replace(/\s/g,''))));
    for (const col of ['序号','地图种子','位置']) header.append(node('th',col));
    for (const key of names) header.append(help(node('th',key),key));
    if (front && !view.projected) header.append(help(node('th','同值对象'),'同值对象','同值'));
    const body = table.createTBody();
    (matched ? view.rows : view.rows.slice(index*size,(index+1)*size)).forEach((row,i)=>{
      const tr = body.insertRow();
      tr.insertCell().textContent = String(index*size+i+1);
      const copy = node('button',String(row.seed),'copySeed');
      copy.dataset.seed = row.seed;
      tr.insertCell().append(copy);
      const cell = tr.insertCell(), item=mapItem(row,view);
      cell.textContent=item.location;
      minimap.attach(cell, task, item, -1, config);
      for (const key of names) {
        const td = tr.insertCell();
        const value = row.values[key];
        td.textContent = value == null ? '—' : key===ninths ? `${fmt(value)}/9` : value===13 && capped.has(key) ? '远或无' : fmt(value);
        if (key===ninths && value===9) td.style.fontWeight='bold';
        if (axes.includes(key)) td.dataset.axis = '1';
      }
      if (front && !view.projected) tr.insertCell().textContent = fmt(row.ties);
    });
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
        const message = info.storage === '指标矩阵' ? '保存筛选后的全部对象，可自由重排 2–8 维' : info.storage === '仅结果' ? '计算端按批汇总，不可重新排名' :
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
    document.addEventListener('keydown',e=>{if(e.key==='Escape') dismiss();});
    document.addEventListener('pointerdown',e=>{if(!activeTip?.anchor.contains(e.target)) dismiss();});
    document.addEventListener('scroll',dismiss,true);
    window.addEventListener('resize',dismiss);
    window.addEventListener('blur',dismiss);
    for (const key of Object.keys(config.metricExamples)) $('metricSamples').add(new Option(key,key));
    $('metricSamples').onchange = () => {
      if (!example()) return;
      $('metricText').value = example();
      $('metricSamples').value = '';
      $('metricText').oninput();
    };
    $('metricText').oninput = () => { dirty = true; $('metricFlag').textContent='草稿未应用'; feedback(''); buttons(); };
    $('metricVersions').onchange = e => {reset(); dirty=false; version=+e.target.value; load();};
    $('metricMatrix').onclick = () => {
      if (/^\s*附存\s*=/m.test(text())) return feedback('指标矩阵不保留原始事实，请先移除附存行或继续用完整明细。',true);
      $('metricText').value = /^[ \t]*存储\s*=/m.test(text()) ? text().replace(/^[ \t]*存储\s*=.*$/m,'存储 = 指标矩阵') : '存储 = 指标矩阵\n'+text();
      $('metricText').oninput();
      feedback('只修改了草稿，原任务不变。新建任务后将开始保存矩阵。');
    };
    $('metricMode').onchange = buttons;
    $('editMetrics').onclick = () => edit($('metricEditor').hidden);
    $('metricNew').onclick = start;
    $('checkMetrics').onclick = () => submit(false);
    $('metricApply').onclick = () => submit(true);
    $('metricCards').onchange = () => {page=0; dimensions(); draw();};
    $('metricProjection').onchange = () => {page=0; $('metricThreshold').value=''; draw();};
    $('metricThreshold').oninput = () => {page=0; draw();};
    $('metricPrev').onclick = () => {page--; draw();};
    $('metricNext').onclick = () => {page++; draw();};
    $('metricPause').onclick = pauseReplay;
    $('metricCopy').onclick = () => copy(sharedText());
    $('metricGuide').onclick = () => copy(`请按我的需求生成一份可直接粘贴的文明 VI 统计方案，只返回纯文本，不写 JS、Python 或 C++。不要添加无关榜单，至少声明一个结果、统计量或概率。请完整保留以下地图配置行（可按我的需求修改），种子范围和线程由我在网页选择。
${mapText(readSpec())}
地图类型可选：${config.scripts.join('、')}。每行 字段 = 值，指标名用无标点中文，最多 ${config.metricLimit || 16} 项原始指标，含派生列合计最多 ${config.metricLimit===32 ? 32 : 24} 项。
地图摘要支持陆地孤品数、可坐城数、奇观数、最近双奇观距离。奇观受益区只含有正加成的普通陆格。指定奇观与全部可坐城格需要实时采集。对象 = 地图 时可用 全图.孤品、全图.奢侈 等。
逐格函数支持存在、计数、求和、前N求和、最大值、最小值，内层用格.一环.计数(邻格.林丘)。可用格.有资源、格.陆地、格.湖泊、格.丘陵、格.淡水、格.沿海、格.可坐城、格.粮锤、格.总产出等。水上资源 = 计入（默认）或排除。
${config.openingGuide ? config.openingGuide+'\n领袖：随机文明、'+(config.leaders || []).join('、')+'\n' : ''}${config.freeFrontier?'存储 = 指标矩阵（保存全局筛选后的全部对象，至少两个指标，前端可任选2至8维重排，不要求预先写榜单）；或 ':''}存储 = 完整明细（可改榜补算；按需附存 = 地图摘要, 奇观受益区）或 仅结果（只存聚合、候选，不支持改榜）。结果.名称 = 排行榜(指标) / 分布(指标) / 汇总(指标) / 分组榜(分组列,排序列) / 前沿(指标1,指标2) / 命中。独立条件用 条件.名称 = 比较式，保留.名称 = 1到100 和 每图.名称 = 最佳或全部 仅用于榜单。命中可用于仅结果${config.freeFrontier?'或指标矩阵':''}，逐条保存，必须有条件或全局筛选。可选 停止 = 命中结果名, 地图数。
筛选作用于所有结果，概率不改变其他结果。自定义统计量用 累计.量名 = 对象公式 按筛选后对象相加，再用 计算.统计量名 = 累计量之间的公式。可以引用之前的统计量，不能直接引用原始列。所有累计量取共同有效的对象。
派生与筛选只用已命名的指标、四则运算、比较、&&、||、min、max、sqrt、abs、log10。分母可选全部地图/有对象地图/全部对象。每图=最佳或全部。每榜=1到100。汇总=指标名1,指标名2 计算各列均值、最小值、最大值。前沿用2或3列，↓取小。
奇观：${Object.values(config.wonders||{}).join('、')}
资源：${Object.values(config.resources||{}).join('、')}
示例（独立方案，不要混用对象或照抄门槛）：
${Object.values(config.metricExamples).join('\n\n')}`);
  }
  // 旧“仅结果”没有历史列。只在各榜的可见代表上试算，不能把同值次数或命中分页当作完整样本。
  function candidateFront(views,axes,bounds) {
    const seen=new Set(), rows=[];
    let missing=0, selected=0;
    for (const v of views) {
      if (!['前沿','排行榜','分组榜'].includes(v.kind)) continue;
      for (const row of v.rows) {
        const key=`${row.seq}:${row.tile}:${row.wonder}`;
        if (seen.has(key)) continue;
        seen.add(key);
        const a=row.values;
        const absent=([k])=>typeof a[k]!=='boolean' && !Number.isFinite(a[k]);
        if (axes.some(absent) || bounds.some(absent)) {missing++;continue;}
        if (bounds.some(([k,l,h])=>(l!==null && a[k]<l)||(h!==null && a[k]>h))) continue;
        selected++;
        let accept=true;
        for (let j=rows.length-1;j>=0;j--) {
          const old=rows[j], b=old.values;
          let better=false, worse=false;
          for (const [k,d] of axes) {
            better ||= d*a[k]>d*b[k]; worse ||= d*a[k]<d*b[k];
            if (better && worse) break;
          }
          if (!better) {
            if (!worse) {
              const earlier=row.seq<old.seq || (row.seq===old.seq && (row.tile<old.tile || (row.tile===old.tile && row.wonder<old.wonder)));
              rows[j]={...(earlier?row:old),ties:old.ties+1};
            }
            accept=false;break;
          }
          if (!worse) rows.splice(j,1);
        }
        if (accept) rows.push({...row,ties:1});
        if (rows.length>4096) throw new Error('候选前沿超过 4096 点，请先收紧范围。');
      }
    }
    rows.sort((a,b)=>{
      for (const [k,d] of axes) if (+a.values[k]!==+b.values[k]) return d*(b.values[k]-a.values[k]);
      return 0;
    });
    return {axes,bounds,rows,total:seen.size,missing,selected};
  }

  // 选轴、查询快照和显示通道独立于轮询中的原榜。旧响应不能覆盖新任务或已改动的选择。
  const free=(()=>{
    let identity,controls=[],sample=false, presets=[],generation=0, snapshot, index=0, channels=[],preferred=[];
    function message(text,error=false) {
      $('freeProgress').textContent=text;
      $('freeProgress').dataset.error=String(error);
    }
    function clearResult() {
      generation++; snapshot=null; dismiss();
      $('freeResults').hidden=true;
      for (const el of ['freePlot','freeTable','freeChannels']) $(el).replaceChildren();
      $('freeRun').disabled=false; message('');
    }
    function reset() {
      identity=null; controls=[]; clearResult();
      $('freePanel').hidden=true;
      $('freeAxes').replaceChildren();
    }
    function changed() {
      clearResult();
      const n=controls.filter(c=>c.check.checked).length;
      for (const c of controls) c.direction.disabled=!c.check.checked;
      $('freeRun').textContent=`${sample?'试算候选':'计算'} · ${n} 维前沿`;
      $('freeRun').disabled=n<2 || n>8;
      if (n<2 || n>8) message('请勾选 2–8 项指标。',n>8);
    }
    function selection() {
      const axes=[], bounds=[];
      for (const {key,check,direction,low,high} of controls) {
        if (check.checked) axes.push([key,Number(direction.value)]);
        if (low.validity.badInput || high.validity.badInput) throw new Error(key+' 需要有效数字');
        const l=low.value===''?null:low.valueAsNumber, h=high.value===''?null:high.valueAsNumber;
        if (l!==null && h!==null && l>h) throw new Error(key+' 的下限不能大于上限');
        if (l!==null || h!==null) bounds.push([key,l,h]);
      }
      if (axes.length<2 || axes.length>8) throw new Error('请勾选 2–8 项指标。');
      return {axes,bounds};
    }
    function apply({axes=[],bounds=[],name='',display=[]}) {
      preferred=Array.isArray(display)?display:[];
      for (const c of controls) {
        const a=axes.find(([k])=>k===c.key), b=bounds.find(([k])=>k===c.key);
        c.check.checked=!!a; c.direction.value=a?.[1]??1;
        c.low.value=b?.[1]??''; c.high.value=b?.[2]??'';
      }
      $('freeName').value=name; changed();
    }
    function menu(active='') {
      const el=$('freePresets');
      el.replaceChildren(new Option('常用视图…',''),...presets.map(p=>new Option(p.name,p.name)));
      el.value=active; $('freeDelete').disabled=!el.value;
    }
    function save(remove) {
      try {
        const name=remove?$('freePresets').value:$('freeName').value.trim();
        if (!name) throw new Error('请先填写视图名称。');
        const next=presets.filter(p=>p.name!==name);
        if (!remove) next.push({name,...selection(),display:preferred});
        localStorage.setItem(identity,JSON.stringify(next));
        presets=next; menu(remove?'':name); toast(remove?'已删除本机视图':'视图已保存在这个浏览器');
      } catch(e) {message(e.message,true);}
    }
    function update() {
      const {result:r,version:v}=report;
      const id=`seedlab:free:v1:${task}:${v}`;
      if (identity===id) {
        if (snapshot) status();
        return;
      }
      reset();
      identity=id;
      if (r.names.length<2) return;
      sample=current.storage==='仅结果';
      if (!sample && !config.freeFrontier) return;
      if (sample && !r.views.some(v=>['前沿','排行榜','分组榜'].includes(v.kind))) return;
      const panel=$('freePanel');
      panel.hidden=false; panel.dataset.sample=String(sample);
      panel.open=current.storage==='指标矩阵' && !r.views.length;
      $('freeLabel').textContent=sample?'仅保留候选 · 非全量':`${current.storage} · 2–8 维`;
      const scope=sample?'仅试算当前各前沿、排行榜和分组榜保留的代表，按同一地图和位置去重。不含分页命中、已淘汰对象及未保存的同值行，不能代表全部地图。':
        '从已提交数据重新计算，不改原榜、不重跑地图。沿用已保存版本的对象条件和全局筛选，不沿用各榜门槛。';
      $('freeScope').textContent=scope+(rules.has('筛选')?' 全局筛选：'+rules.get('筛选'):'');
      controls=r.names.map(key=>{
        const line=node('div'), label=node('label'), check=node('input'), direction=node('select');
        check.type='checkbox'; check.setAttribute('aria-label',key);
        label.append(check,help(node('span',key),key));
        direction.add(new Option('↑ 越大','1'));direction.add(new Option('↓ 越小','-1'));
        direction.setAttribute('aria-label',key+'方向');
        const limit=part=>{
          const x=node('input'); x.type='number'; x.step='any'; x.placeholder='不限'; x.setAttribute('aria-label',key+part);
          return x;
        };
        const low=limit('下限'),high=limit('上限');
        line.append(label,direction,low,high);$('freeAxes').append(line);
        return {key,check,direction,low,high};
      });
      $('freeAxes').oninput=changed;
      try {
        const saved=JSON.parse(localStorage.getItem(identity)||'[]');
        presets=saved.filter(p=>typeof p.name==='string' && Array.isArray(p.axes) && Array.isArray(p.bounds) &&
          [...p.axes,...p.bounds].every(x=>Array.isArray(x)&&r.names.includes(x[0])));
      } catch {presets=[];}
      menu();
      $('freePresets').onchange=e=>{
        const pick=presets.find(p=>p.name===e.target.value);
        $('freeDelete').disabled=!pick;
        if (pick) apply(pick);
      };
      $('freeClear').onclick=()=>{menu();apply({});};
      $('freeSave').onclick=()=>save(false);$('freeDelete').onclick=()=>save(true);
      $('freeRun').onclick=run;
      $('freePrev').onclick=()=>{index--;table();};$('freeNext').onclick=()=>{index++;table();};
      apply({axes:r.views.find(w=>w.kind==='前沿')?.axes || r.names.slice(0,2).map(k=>[k,1])});
    }
    function status() {
      const z=snapshot;
      const where=sample?`仅 ${fmt(z.total)} 个去重候选`:`已提交 ${fmt(z.end)} 张地图 · ${fmt(z.total)} 个对象`;
      const partial=z.covered<z.valid?` · ${fmt(z.valid-z.covered)} 张未集齐全部列`:'';
      const delta=report.processed-z.end;
      const fresh=delta>0?` · 已新增 ${fmt(delta)} 张，可重算`:'';
      const cost=z.seconds===undefined?'':` · ${z.seconds.toFixed(2)} 秒`;
      message(`${where}${partial} · 缺值 ${fmt(z.missing)} · 符合 ${fmt(z.selected)} · ${fmt(z.rows.length)} 个前沿点${cost}${fresh}`);
    }
    async function run() {
      clearResult();
      const ticket=generation;
      try {
        const args=selection();
        $('freeRun').disabled=true;message('正在计算…');
        const result=sample ? {...candidateFront(report.result.views,args.axes,args.bounds),end:report.processed} :
          await api('metrics/frontier',{id:task,version:report.version,...args});
        if (ticket!==generation) return;
        snapshot={...result,kind:'前沿',name:sample?'候选试算':'自由帕累托'};status();
        if (!result.rows.length) return;
        $('freeResults').hidden=false; index=0;
        const order=new Set([...preferred,...snapshot.axes.map(([key])=>key)]);
        channels=[...order].map(k=>snapshot.axes.find(([name])=>name===k)).filter(Boolean).slice(0,4);
        plot();table();
      } catch(e) {if (ticket===generation) message(e.message,true);}
      finally {if (ticket===generation) $('freeRun').disabled=false;}
    }
    function plot() {
      dismiss();
      const menu=$('freeChannels');menu.replaceChildren();
      channels.forEach((a,i)=>{
        const label=node('label',['横轴','纵轴','大小','颜色'][i]), select=node('select');
        snapshot.axes.forEach(([key,d])=>select.add(new Option(key+(d>0?' ↑':' ↓'),key)));
        select.value=a[0];
        select.onchange=()=>{
          const j=channels.findIndex(([k])=>k===select.value);
          if (j>=0) channels[j]=a;
          channels[i]=snapshot.axes.find(([k])=>k===select.value);
          preferred=channels.map(([k])=>k);plot();
        };
        label.append(select);menu.append(label);
      });
      const host=$('freePlot');host.replaceChildren();
      const [,,,color]=frontier(snapshot,host,channels), legend=$('freeLegend');
      legend.replaceChildren();
      if (color) legend.append(`${color.name} ${fmt(color.low)}`,node('i'),`${fmt(color.high)} · `);
      legend.append(`按全部 ${snapshot.axes.length} 维计算，换轴只改变显示；箭头表示偏好，图上按原值绘制。重叠点可从下表打开，同值只展示一个代表。`);
    }
    function table() {
      const el=$('freeTable'); el.replaceChildren();
      const pages=Math.ceil(snapshot.rows.length/size);
      fillTable(el,snapshot,index);
      $('freeScroll').scrollTop=0;$('freePager').hidden=pages<=1;
      $('freePages').textContent=`第 ${index+1} / ${pages} 页`;
      $('freePrev').disabled=index===0;$('freeNext').disabled=index+1>=pages;
    }
    return {reset,update};
  })();
  return {init, update, start, candidateFront};
})();
