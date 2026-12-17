'use strict';
// 出生点工作区只接收候选地图及其生成设置，领袖、开局过滤和任务状态独立维护。
const startPanel = (() => {
  const panel = $('startsForm');
  const keys = {size:'尺寸',temperature:'气温',age:'世界年龄',rainfall:'降雨',sea:'海平面',resources:'资源量',start:'开局',ley:'地脉'};
  const field = key => panel.elements.namedItem(key);
  const scriptName = () => field('map').selectedOptions[0].text;
  const mapInput = () => ({地图类型:scriptName(),...Object.fromEntries(Object.entries(keys).map(([k,v]) => [v,field(k).value]))});
  let entered = false, running = false, stopRequested = false, mapVersion = 0, timer;
  let terrain = null, csv = [], best = [], total = 0, done = 0, lastPaint = 0;
  const limitRows = 120;
  const automatic = () => $('startMode').value==='auto';
  let seeds = [], seedWarning = '', ranked = null;
  const previewSeed = () => $('previewSeed').value;
  const choiceText = (key,value) => [...field(key).options].find(o=>o.value===value)?.text || '';

  function selectPage(single) {
    $('mapsPage').hidden = single;
    $('startsPage').hidden = !single;
    $('mapsTab').setAttribute('aria-pressed',String(!single));
    $('startsTab').setAttribute('aria-pressed',String(single));
    window.scrollTo(0,0);
  }
  function message(text='') {
    $('startError').textContent = text;
    $('startError').hidden = !text;
  }
  function updateOptions(changed) {
    const luxury=syncLuxury(panel), auto=automatic();
    const size = +field('size').value, players = 2 * size + 1, minors = 3 * (size + 1);
    $('startAI').options[0].text = `默认（${players} 个）`;
    $('startMinors').options[0].text = `默认（${minors} 个）`;
    if ($('gamePreset').value) $('gameCount').value = $('gamePreset').value;
    if (+field('from').value > +field('radius').value) {
      if (changed==='startRadius') field('from').value=field('radius').value;
      else field('radius').value=field('from').value;
    }
    const target=field('wonder').value, second=field('second');
    if (!target || second.value===target) second.value='';
    for (const op of second.options) op.disabled=!!target && op.value===target;
    $('startDistance').disabled=!target;showField('startSecond',!!target);
    showField('startSecondDistance',!!target);
    $('startSecondDistance').disabled=!second.value;
    if (!target) field('around').value='start';
    showField('startAround',!!target);
    showField('startMin',!!field('resource').value);
    $('startResource').parentElement.classList.toggle('wide',!field('resource').value);
    const plan = reversePanel.sync(seeds.length,changed);
    showField('startGap',!!target && plan.cities.some(n=>n>0));
    $('startGoods').textContent = `${choice('startAround')} ${field('from').value}–${field('radius').value} 环 · ` + ($('startWater').checked ? '含水上资源' : '仅陆地');
    $('fixedLabel').textContent = auto ? '地图种子清单' : '地图种子';
    $('fixedNote').textContent = seedWarning || (auto ? `固定 ${number(seeds.length)} 张地图，已去重。整份清单共用下方地图设置。` : '固定一张地图和一位领袖，逐个尝试游戏种子。');
    const warning = seedWarning || (!auto && seeds.length!==1 ? '单图查询只接受一张地图，请保留一个种子或选择批量自动反查。' : '') ||
      plan.warning || luxury.warning || (seaOnly(panel) && !$('startWater').checked ? '所选资源仅出现在水上，请勾选「计入水上资源」。' : '');
    $('startWarning').textContent = warning;
    $('startWarning').hidden = !warning || running;
    $('runStarts').disabled = !terrain || running || !!warning;
    $('runStarts').textContent = running ? '正在查询…' : auto ? '开始反查' : '开始查询';
    $('viewFixed').disabled = $('viewMini').disabled = !terrain;
    if (!ranked && !done && !running) $('queryCount').textContent = `0 / ${number(auto?plan.total:$('gameCount').value)} 组`;
    if (terrain) {
      const present = new Set(terrain.tiles.map(t=>t[5]).filter(Boolean));
      $('startHint').textContent = seeds.length>1 ? '多图可选全部奇观。缺少所选奇观的地图会跳过。' :
        `本图共 ${present.size} 座奇观` + (target ? '，金色标记为主奇观。' : '，可选择一座来比较距离。');
    }
  }
  // 缩略图直接读取预览接口的图层。世界坐标从南向北递增，屏幕行号则相反。
  function drawTerrain() {
    const canvas = $('miniMap'), context = canvas.getContext('2d');
    context.clearRect(0,0,canvas.width,canvas.height);
    if (!terrain) return;
    const {width:w,height:h,tiles} = terrain, r = Math.min(716/((w+1)*point),382/(h*stepY+1));
    const pos = i => {
      const y = Math.floor(i/w);
      return [370+(i%w+.5*(y&1)-w/2+.25)*point*r,205+((h-1)/2-y)*stepY*r];
    };
    const marked = new Map();
    tiles.forEach(([b,e,f,lake,,wonder],i) => {
      const [x,y] = pos(i);
      let fill = terrainColors[lake?7:b];
      if (e === 2) fill = '#87887a';
      else if (f === 5 || f === 6) fill = e === 1 ? '#337253' : '#4c865d';
      else if (f === 3) fill = '#daedef';
      else if (b >= 2 && e === 1) fill = ['#8eaf72','#bba972','#d1b67e','#91a58d','#dce3ec'][b-2];
      context.beginPath();
      for (const [dx,dy] of vertices) context.lineTo(x+dx*(r+.34),y+dy*(r+.34));
      context.closePath();context.fillStyle=fill;context.fill();
      if (wonder && !marked.has(wonder)) marked.set(wonder,i);
    });
    const target = +field('wonder').value;
    for (const [id,i] of [...marked].sort(([a],[b]) => (a===target)-(b===target))) {
      const [x,y] = pos(i), main = id===target;
      context.beginPath();context.arc(x,y,main?13:6,0,Math.PI*2);
      context.fillStyle=main?'#ffd266':'#fffdeb';context.fill();
      context.strokeStyle=main?'#744300':'#355349';context.lineWidth=main?4:2;context.stroke();
      if (main) {
        context.beginPath();context.arc(x,y,20,0,Math.PI*2);
        context.strokeStyle='#fffbd7';context.lineWidth=3;context.stroke();
      }
    }
  }
  function fixedPreview() {
    if (!terrain) return;
    openPreview({...mapInput(),地图种子:previewSeed(),主奇观编号:field('wonder').value,计水上:$('startWater').checked?'1':'0'});
  }
  function readSeeds() {
    const parsed = parseSeedList($('fixedMap').value);
    seeds = parsed.seeds;seedWarning = parsed.warning;
    const previous = previewSeed();
    $('previewPicker').hidden = seeds.length<2;
    $('previewSeed').replaceChildren(...seeds.map((seed,i)=>new Option(`${i+1} / ${seeds.length} · ${seed}`,seed)));
    if (previous && seeds.includes(+previous)) $('previewSeed').value=previous;
  }
  function refreshMap(delay=0) {
    const version = ++mapVersion;
    clearTimeout(timer);
    terrain = null;
    updateOptions();drawTerrain();
    const seed = previewSeed();
    const labels = Object.keys(keys).map(k => field(k).selectedOptions[0].textContent);
    $('fixedSummary').textContent = `${labels[0]} · ${labels[1]} · 资源${labels[5]}`;
    const meta = [...labels.slice(0,4),`${labels[4]}海平面`,`资源${labels[5]}`,`${labels[6]}开局`,`地脉${labels[7]}`];
    $('fixedMeta').replaceChildren(...meta.map(text=>element('span',text)));
    $('fixedType').textContent = `${scriptName()} · 地图种子`;
    $('fixedSeed').replaceChildren(seed ? seedButton(seed,'地图种子') : '—');
    $('startHint').textContent = seed ? '正在读取本图奇观…' : '请填写有效的地图种子。';
    $('startWonder').disabled=$('startSecond').disabled=true;
    if (!seed) return;
    const body = new URLSearchParams({map:field('map').value,first:seed,count:'1'});
    for (const k in keys) body.set(k,field(k).value);
    timer = setTimeout(async () => {
      try {
        const data = await request('/api/preview',{method:'POST',body});
        if (version !== mapVersion) return;
        terrain = data;
        const present = new Set(data.tiles.map(tile=>String(tile[5])));
        // 多图清单不能根据预览中的某一张图删掉其他地图的目标奇观。
        const missing = [];
        for (const [select,label] of [[$('startWonder'),'不限奇观'],[$('startSecond'),'不指定']]) {
          const target = select.value;
          select.replaceChildren(new Option(label,''));
          for (const [id,name] of names) if (seeds.length>1 || present.has(id)) select.add(new Option(name,id));
          if (seeds.length>1 || present.has(target)) select.value = target;
          else if (target) missing.push(names.get(target));
        }
        $('startWonder').disabled=false;
        updateOptions();drawTerrain();
        if (missing.length) $('startHint').textContent = `本图没有${missing.join('、')}，请改选其他奇观或核对设置。`;
      } catch (err) {
        if (version !== mapVersion) return;
        $('startHint').textContent = '地图载入失败';message(err.message);
      }
    }, delay);
  }
  function setTargets(main='',second='') {
    for (const [select,value] of [[$('startWonder'),main],[$('startSecond'),second]]) {
      select.replaceChildren(new Option('不限',''));
      if (value) {select.add(new Option(names.get(value),value));select.value=value;}
    }
  }
  function open(item,selection) {
    selectPage(true);
    if (running) {
      if (item) message('当前查询还在进行，请等待完成或停止后再换图。');
      return;
    }
    if (entered && !item) return;
    entered=true;message();
    if (item) $('startMode').value='auto';
    // 使用结果行的设置，不继承找图时的资源及垄断门槛。保留用户在本页设置的反查条件。
    for (const [key,name] of Object.entries(keys)) field(key).value = item?.[name] ?? form.elements.namedItem(key).value;
    field('map').value = item ? mapKey(item) : $('mapType').value;
    $('fixedMap').value = selection ? selection.join('\n') : item?.地图种子 ?? '';
    setTargets(item?.主奇观编号,item?.第二奇观编号);
    if (ranked || done) $('queryState').textContent='地图已切换 · 下方为上次结果';
    else resetOutput();
    readSeeds();refreshMap();
  }
  async function setup(data) {
    for (const key in keys) {
      const label = form.elements.namedItem(key).parentElement.cloneNode(true);
      label.querySelector('select').removeAttribute('id');
      $('fixedSettings').append(label);
    }
    $('startCiv').add(new Option('随机文明','RANDOM'));
    for (const name of [...civilizations.keys()].sort(compare)) $('startCiv').add(new Option(name,name));
    updateLeaders();
    options('startAI',1,19,' 个','默认');options('startMinors',0,24,' 个','默认');
    for (const id of ['startDistance','startSecondDistance','startGap']) options(id,0,128,' 格','不限');
    for (const id of ['startLux','startHorses','startMinRes','startMin']) options(id,1,60,' 份',id==='startMin'?null:'不限');
    options('startFrom',1,128,' 环',null,1);options('startRadius',1,128,' 环',null,3);
    for (const child of $('resource').children) $('startResource').append(child.cloneNode(true));
    reversePanel.setup(data);
    $('knownMap').onclick = $('startsTab').onclick = () => open();
    $('mapsTab').onclick = $('toMaps').onclick = () => selectPage(false);
    $('viewMini').onclick = $('viewFixed').onclick = fixedPreview;
    $('previewSeed').onchange = () => refreshMap();
    $('startSort').onchange = () => {rebuildBest();render();};
    $('stopStarts').onclick = async () => {
      stopRequested = true;
      $('stopStarts').disabled = true;
      $('stopStarts').textContent = '正在停止…';
      if (automatic()) {
        try {await reversePanel.stop();}
        catch (err) {
          message(err.message);stopRequested=false;
          $('stopStarts').disabled=false;$('stopStarts').textContent='停止查询';
        }
      }
    };
    $('saveStarts').onclick = download;
    panel.addEventListener('input', e => {
      if (e.target.id==='fixedMap') {readSeeds();refreshMap(180);}
      if (['gameCount','games'].includes(e.target.id)) updateOptions();
    });
    panel.addEventListener('change', e => {
      updateWater(panel,e.target.name);
      if (e.target.id==='startCiv') updateLeaders();
      if (e.target.name==='wonder') drawTerrain();
      if (done || ranked) $('queryState').textContent = '条件已修改 · 下方为上次结果';
      if (e.target.name==='map' || Object.hasOwn(keys,e.target.name)) refreshMap(120);
      else updateOptions(e.target.id);
    });
    panel.addEventListener('invalid',e=>{const d=e.target.closest('details');if (d) d.open=true;},true);
    panel.addEventListener('submit',run);
    await pollReverse(true);
    $('knownMap').disabled = $('startsTab').disabled = false;
  }
  // 保存全部原始 CSV 行，仅对排名靠前的方案建立表格。切换排序时再遍历全量结果。
  function order(a,b) {
    const mode = $('startSort').value;
    if (mode==='order') return a.index-b.index;
    const resource = +b.资源总数 - +a.资源总数, distance = +a.距主奇观 - +b.距主奇观;
    const luxury = +b.奢侈数 - +a.奢侈数;
    if (mode==='singletons' || mode==='monopolies') {
      const single=+b.孤品种数 - +a.孤品种数, mono=+b.可垄断种数 - +a.可垄断种数;
      return (mode==='singletons' ? single || mono : mono || single) || distance || resource || a.index-b.index;
    }
    if (mode==='goods') return resource || distance || luxury || a.index-b.index;
    if (mode==='luxury') return luxury || distance || resource || a.index-b.index;
    return distance || resource || luxury || a.index-b.index;
  }
  function collect(start) {
    if (!csv.length) return;
    const columns = parseCSV(csv[0]);
    for (let i = start; i < csv.length; i++) {
      const values = parseCSV(csv[i]);
      const item = Object.fromEntries(columns.map((key,j)=>[key,values[j]]));
      item.index = i;
      if (best.length >= limitRows && order(best.at(-1),item)<=0) continue;
      let left = 0, right = best.length;
      while (left < right) {
        const mid = (left+right)>>1;
        if (order(item,best[mid])<0) right = mid;
        else left = mid+1;
      }
      best.splice(left,0,item);
      if (best.length > limitRows) best.pop();
    }
  }
  function rebuildBest() {best=[];collect(1);}
  function download() {
    const data = new Blob(['\uFEFF',csv.join('\r\n'),'\r\n'],{type:'text/csv;charset=utf-8'});
    const a = document.createElement('a');
    a.href = URL.createObjectURL(data);
    a.download = `${best[0].地图类型}出生点-${best[0].地图种子}.csv`;
    a.click();setTimeout(()=>URL.revokeObjectURL(a.href),3000);
  }
  function settings(item) {
    const labels = Object.entries(keys).map(([key,keyCN]) => choiceText(key,item[keyCN]));
    const player = item.领袖键==='RANDOM' ? `随机（抽到${item.领袖}）` : item.领袖;
    return [`地图种子 ${item.地图种子}`,`游戏种子 ${item.游戏种子}`,`玩家 ${player}`,
      `${labels[0]}${item.地图类型} · 气温${labels[1]} · ${labels[2]} · ${labels[3]} · ${labels[4]}海平面`,
      `资源${labels[5]} · ${labels[6]}开局 · 秘密结社（地脉）${labels[7]}`,`随机 AI ${item.随机AI} 个 · 城邦 ${item.城邦数} 个`,
      ...(item.垄断明细 ? ['开启垄断与公司',`${item.资源中心} ${item.起始环}–${item.结束环} 环候选（范围内/全图） ${item.垄断明细}`] : [])].join('\n');
  }
  function render() {
    lastPaint = performance.now();
    const hits = ranked ? ranked.rowTotal : Math.max(0,csv.length-1);
    $('openingTotal').textContent = number(hits);
    $('saveReverse').hidden = !ranked?.file || !!ranked.error;
    $('startSort').hidden = $('saveStarts').hidden = !!ranked;
    $('openingTools').hidden = !hits && $('saveReverse').hidden;
    $('openings').hidden = !hits;
    $('noStarts').hidden = !!hits;
    const target = best[0]?.主奇观 || '不限奇观';
    $('openingSummary').textContent = !hits ? '固定地图，按设置尝试不同开局' : ranked ?
      `${target} · ${choiceTextForRank(ranked.prefer,!!best[0]?.主奇观)} · 显示前 ${best.length} 组，CSV 含全部保留方案` :
      `${target} · 显示前 ${best.length} 组，CSV 可下载全部命中`;
    const out = document.createDocumentFragment();
    const headings = Array.from($('openings').querySelectorAll('th'),th=>th.textContent);
    for (const item of best) {
      const tr = element('tr');
      function cell(text,sub,cls) {
        const td = element('td',text,cls);
        td.dataset.label = headings[tr.children.length];
        if (sub) td.append(element('small',sub));
        tr.append(td);return td;
      }
      const seed = cell();
      for (const kind of ['地图','游戏']) {
        const btn=seedButton(item[kind+'种子'],kind+'种子');
        btn.dataset.kind=kind;seed.append(btn);
      }
      if (ranked) seed.append(element('small',`图内第 ${item.图内排名} · ${number(item.本图达标)} 组达标`));
      if (item.反查完整==='0') seed.append(element('small','未查完，仅比较已查组合','warn'));
      const player = cell(item.文明+(item.领袖键==='RANDOM'?' · 随机':''),item.领袖);
      player.append(element('small',`(${item.出生X}, ${item.出生Y})${item.玩家回退==='1'?' · 回退':''}`));
      const dist = item.距主奇观;
      const distances=cell(dist ? `${dist} 格`:'—',item.主奇观距最近城邦 ? `城邦 ${item.主奇观距最近城邦} 格`:'',dist && +dist<=4?'close-start':'');
      if (item.距第二奇观) distances.append(element('small',`${names.get(item.第二奇观编号)} ${item.距第二奇观} 格`));
      const goods = cell(`${item.资源总数} 份 · 奢侈 ${item.奢侈数} · 马 ${item.马数}`,`${item.资源中心} ${item.起始环}–${item.结束环} 环 · ${item.资源明细 || '无'}`,'details');
      showLuxury(goods,item);
      goods.title = [item.资源明细,item.垄断明细].filter(Boolean).join('\n');
      const config = cell(`${item.随机AI} AI · ${item.城邦数} 城邦`,`资源${choiceText('resources',item.资源量)} · ${choiceText('start',item.开局)}开局`);
      config.append(element('small',`地脉${choiceText('ley',item.地脉)}`));
      const view = element('button','预览','btn preview'), copy = element('button','复制设置','btn check-start');
      view.onclick = () => openPreview(item);
      copy.title = settings(item);
      copy.onclick = () => copyText(settings(item),'双种子与游戏设置');
      const actions = element('div',null,'row');actions.append(view,copy);cell().append(actions);
      out.append(tr);
    }
    $('openingRows').replaceChildren(out);
  }
  function resetOutput() {
    csv=[];best=[];done=0;ranked=null;
    $('reverseProgress').hidden=true;
    $('queryState').textContent = '等待查询';
    $('queryBar').style.width='0';
    $('noStartsTitle').textContent = '谁能在奇观附近开局？';
    $('noStartsText').textContent = '填入地图种子，选择要尝试的设置，比较每张图的最佳方案。';
    render();
  }
  function setRunning(value) {
    running = value;
    $('startsFields').disabled = value;
    $('stopStarts').hidden = $('startsLive').hidden = !value;
    $('stopStarts').disabled = false;
    $('stopStarts').textContent = '停止查询';
    updateOptions();
  }
  function choiceTextForRank(key,hasTarget) {
    if (key==='distance') return hasTarget?'离奇观最近':'综合排序';
    return [...$('prefer').options].find(o=>o.value===key)?.text || '';
  }
  // 恢复同一标签页的输入时核对任务编号。其他标签页发起的任务仍可看榜单和停止。
  function remember(jobId) {
    const values=[...panel.querySelectorAll('input,select,textarea')].map(el=>el.type==='checkbox'?el.checked:el.value);
    try {sessionStorage.setItem('startsInput',JSON.stringify({jobId,values}));} catch {}
  }
  function restore(jobId) {
    let saved;
    try {saved=JSON.parse(sessionStorage.getItem('startsInput'));} catch {}
    const controls=[...panel.querySelectorAll('input,select,textarea')];
    const values=saved?.jobId===jobId && saved.values?.length===controls.length ? saved.values : null;
    if (values) {
      const value=id=>values[controls.indexOf($(id))];
      setTargets(value('startWonder'),value('startSecond'));
      controls.forEach((el,i)=>{
        if (el.type==='checkbox') el.checked=values[i];
        else el.value=values[i];
        if (el.id==='startCiv') updateLeaders();
      });
    } else setTargets();
    entered=true;readSeeds();refreshMap();
  }
  async function pollReverse(initial=false) {
    try {
      const data=await reversePanel.poll();
      if (!data) {
        if (!initial) {setRunning(false);message('当前反查任务已结束，请检查本机服务。');}
        return;
      }
      const {status:s}=data;
      if (initial) restore(s.jobId);
      const repaint = best!==data.best || !s.running || !ranked;
      best=data.best;ranked=s;
      if (running!==s.running) setRunning(s.running);
      $('stopStarts').disabled=stopRequested || s.stopping;
      $('stopStarts').textContent=s.stopping || stopRequested?'正在停止…':'停止查询';
      $('queryState').textContent = s.error?'反查出错':s.running?'正在反查':s.cancelled?'已停止反查':'反查完成';
      $('queryCount').textContent = `${number(s.completed)} / ${number(s.total)} 张 · ${number(s.hits)} 张命中`;
      const max=s.perMap*s.total;
      const progress = s.finished && !s.cancelled && !s.error ? 1 : Math.max(s.completed/s.total,s.trials/max);
      $('queryBar').style.width=`${100*progress}%`;
      $('reverseProgress').hidden=false;
      $('trialSummary').textContent = `已尝试 ${number(s.trials)} 组 · 达标 ${number(s.passed)} 组 · 保留 ${number(s.rowTotal)} 组`;
      $('trialNote').textContent = `每图最多 ${number(s.perMap)} 组 · 平均 ${number(Math.round(s.trials/(s.elapsed||1)))} 组/秒` +
        (s.cancelled?' · 已保留中断时的最佳结果。':s.running?' · 每张图处理完后更新榜单。':'');
      $('noStartsTitle').textContent = s.running?'正在分配文明和城邦':s.error?'反查出错':s.cancelled?'已停止，当前无命中':'这批没有符合条件的开局';
      $('noStartsText').textContent = s.running?'切换到批量找图后，反查会继续进行。':s.error || '可以放宽距离、资源或城邦限制，或增加游戏种子数。';
      if (s.error) message(s.error);
      if (repaint) render();
      if (s.running) setTimeout(()=>pollReverse(),450);
    } catch (err) {
      message(`反查进度获取失败。${err.message}`);
      if (running) setTimeout(()=>pollReverse(),1500);
    }
  }
  async function run(e) {
    e.preventDefault();
    if (!terrain || running || $('runStarts').disabled) return;
    const body = new URLSearchParams();
    for (const [k,v] of new FormData(panel)) if (v!=='') body.append(k,v);
    if (automatic()) {
      stopRequested=false;message();setRunning(true);
      $('stopStarts').disabled=true;
      try {
        const job = await reversePanel.start(body,seeds);
        remember(job.jobId);resetOutput();
        if (matchMedia('(max-width:790px)').matches) $('startsWorkspace').scrollIntoView();
        await pollReverse();
      } catch (err) {
        setRunning(false);message(err.message);
      }
      return;
    }
    body.set('first',seeds[0]);
    const first = +body.get('game'), batchSize = body.has('flex') ? 4 : 16;
    total = +$('gameCount').value;
    stopRequested = false;
    resetOutput();message();setRunning(true);
    $('queryState').textContent = '正在查询';
    $('queryCount').textContent = `0 / ${number(total)} 组`;
    $('noStartsTitle').textContent = '正在分配文明和城邦';
    $('noStartsText').textContent = '切换到批量找图后，查询会继续进行。';
    if (matchMedia('(max-width:790px)').matches) panel.querySelector('.submit').scrollIntoView();
    try {
      while (done<total && !stopRequested) {
        const count = Math.min(batchSize,total-done);
        body.set('game',String((first+done)|0));body.set('count',String(count));
        const res = await fetch('/api/starts',{method:'POST',body});
        if (!res.ok) throw new Error((await res.json()).error || '查询请求失败');
        const [header,...lines] = (await res.text()).trimEnd().split(/\r?\n/);
        if (!csv.length) csv.push(header);
        if (csv[0] !== header) throw new Error('服务版本已变化，请重新查询');
        const offset = csv.length;
        csv.push(...lines);collect(offset);
        done += count;
        $('queryBar').style.width = `${done*100/total}%`;
        $('queryCount').textContent = `${number(done)} / ${number(total)} 组`;
        if (performance.now()-lastPaint>350) render();
      }
      $('queryState').textContent = done===total ? '查询完成' : '已停止查询';
      $('noStartsTitle').textContent = done===total ? '这批没有符合条件的开局' : '已停止，当前无命中';
      $('noStartsText').textContent = '可以放宽距离、资源或城邦限制，再查下一批游戏种子。';
    } catch (err) {
      $('queryState').textContent = '查询中断';message(err.message);
      $('noStartsTitle').textContent = '查询未完成';$('noStartsText').textContent = err.message;
    } finally {
      setRunning(false);render();
    }
  }
  return {open,setup,settings};
})();
