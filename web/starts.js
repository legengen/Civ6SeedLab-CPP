'use strict';
// 本页持有单图任务。切换标签不停止任何任务，不修改批量扫描的游标或 CSV。
const startPanel = (() => {
  const panel = $('startsForm');
  const keys = {size:'尺寸',temperature:'气温',age:'世界年龄',rainfall:'降雨',sea:'海平面',resources:'资源量',start:'开局',ley:'地脉'};
  const field = key => panel.elements.namedItem(key);
  const scriptName = () => field('map').selectedOptions[0].text;
  const mapInput = () => ({地图类型:scriptName(),...Object.fromEntries(Object.entries(keys).map(([k,v]) => [v,field(k).value]))});
  let entered = false, running = false, stopRequested = false, mapVersion = 0, timer;
  let terrain = null, csv = [], best = [], total = 0, done = 0, lastPaint = 0;
  const limitRows = 120;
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
  function updateOptions() {
    const luxury=syncLuxury(panel);
    const size = +field('size').value, players = 2 * size + 1, minors = 3 * (size + 1);
    $('startAI').options[0].text = `默认（${players} 个）`;
    $('startMinors').options[0].text = `默认（${minors} 个）`;
    $('startPlayers').textContent = `${field('ai').value || players} 个 AI · ${field('minors').value || minors} 个城邦`;
    $('startGoods').textContent = '1–3 环 · ' + ($('startWater').checked ? '含水上资源' : '仅陆地');
    const preset = $('gamePreset').value;
    $('gameCountField').hidden = !!preset;
    if (preset) $('gameCount').value = preset;
    if (!done && !running) $('queryCount').textContent = `0 / ${number($('gameCount').value)} 组`;
    const target = field('wonder').value;
    $('startDistance').disabled = !target;
    $('startGap').disabled = !target || field('minors').value === '0';
    if (terrain) {
      const count = field('wonder').options.length - 1;
      $('startHint').textContent = `本图共 ${count} 座奇观` + (target ? '，金色标记为所选奇观。' : '，可选择其中一座来比较距离。');
    }
    $('runStarts').disabled = !terrain || running || !!luxury.warning;
    $('runStarts').title = luxury.warning;
    $('viewFixed').disabled = $('viewMini').disabled = !terrain;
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
    openPreview({...mapInput(),地图种子:field('first').value,主奇观编号:field('wonder').value,计水上:$('startWater').checked?'1':'0'});
  }
  function refreshMap(target, delay=0) {
    const version = ++mapVersion;
    clearTimeout(timer);
    terrain = null;
    message(); updateOptions(); drawTerrain();
    const seed = field('first');
    const labels = Object.keys(keys).map(k => field(k).selectedOptions[0].textContent);
    $('fixedSummary').textContent = `${labels[0]} · ${labels[1]} · 资源${labels[5]}`;
    const meta = [...labels.slice(0,4),`${labels[4]}海平面`,`资源${labels[5]}`,`${labels[6]}开局`,`地脉${labels[7]}`];
    $('fixedMeta').replaceChildren(...meta.map(text=>element('span',text)));
    $('fixedType').textContent = `${scriptName()} · 地图种子`;
    $('fixedSeed').replaceChildren(seed.validity.valid ? seedButton(seed.value,'地图种子') : '—');
    $('startHint').textContent = seed.validity.valid ? '正在读取本图奇观…' : '请填写有效的地图种子。';
    $('startWonder').disabled = true;
    if (!seed.validity.valid) return;
    const body = new URLSearchParams({map:field('map').value,first:seed.value,count:'1'});
    for (const k in keys) body.set(k,field(k).value);
    timer = setTimeout(async () => {
      try {
        const data = await request('/api/preview',{method:'POST',body});
        if (version !== mapVersion) return;
        terrain = data;
        const present = new Set(data.tiles.map(tile=>String(tile[5])));
        const select = $('startWonder');
        select.replaceChildren(new Option('不限奇观',''));
        for (const [id,name] of names) if (present.has(id)) select.add(new Option(name,id));
        select.value = present.has(target) ? target : '';
        select.disabled = false;
        updateOptions(); drawTerrain();
        if (target && !present.has(target)) $('startHint').textContent = `本图没有${names.get(target)}，请改选其他奇观或核对设置。`;
      } catch (err) {
        if (version !== mapVersion) return;
        $('startHint').textContent = '地图载入失败';
        message(err.message);
      }
    }, delay);
  }
  function open(item) {
    selectPage(true);
    if (running) {
      if (item) message('当前单图查询还在进行，请先停止或等待完成后再换图。');
      return;
    }
    if (entered && !item) return;
    entered = true;
    resetOutput();
    for (const [key,name] of Object.entries(keys)) field(key).value = item?.[name] ?? form.elements.namedItem(key).value;
    field('map').value = item ? mapKey(item) : $('mapType').value;
    field('first').value = item?.地图种子 ?? $('first').value;
    field('game').value = item?.游戏种子 ?? $('game').value;
    field('ai').value = item?.随机AI ?? $('ai').value;
    field('minors').value = item?.城邦数 ?? $('minors').value;
    autoWater.delete(panel);
    $('startWater').checked = item ? item.计水上==='1' : $('water').checked;
    $('startNatural').checked = item ? item.仅天然==='1' : $('natural').checked;
    const player = item?.领袖键 || $('leader').value;
    $('startCiv').value = !player || player==='RANDOM' ? 'RANDOM' : (item?.文明 || $('civilization').value);
    updateLeaders('startCiv','startLeader');
    if (player) field('leader').value = player;
    $('startDistance').value = $('startGap').value = $('startHorses').value = $('startLux').value = '';
    for (const [key,label] of Object.entries({'singletons':'孤品下限','monopolies':'垄断下限','max-improvements':'每种改良上限','monopoly-resource':'限定奢侈编号'})) {
      const value=item?.[label] ?? form.elements.namedItem(key).value;
      field(key).value = value==='0' && key!=='max-improvements' ? '' : value;
    }
    $('startFlex').checked = false;
    refreshMap(item?.主奇观编号 ?? $('wonder').value);
  }
  function setup() {
    for (const key in keys) {
      const label = form.elements.namedItem(key).parentElement.cloneNode(true);
      label.querySelector('select').removeAttribute('id');
      $('fixedSettings').append(label);
    }
    for (const option of $('civilization').options) if (option.value) $('startCiv').add(option.cloneNode(true));
    options('startAI',1,19,' 个','默认'); options('startMinors',0,24,' 个','默认');
    for (const id of ['startDistance','startGap']) options(id,0,128,' 格','不限');
    for (const id of ['startLux','startHorses']) options(id,1,30,' 份','不限');
    $('knownMap').disabled = $('startsTab').disabled = false;
    $('knownMap').onclick = $('startsTab').onclick = () => open();
    $('mapsTab').onclick = $('toMaps').onclick = () => selectPage(false);
    $('viewMini').onclick = $('viewFixed').onclick = fixedPreview;
    $('startSort').onchange = () => {rebuildBest();render();};
    $('stopStarts').onclick = () => {
      stopRequested = true;
      $('stopStarts').disabled = true;
      $('stopStarts').textContent = '正在停止…';
    };
    $('saveStarts').onclick = download;
    panel.addEventListener('input', e => {
      if (e.target.name === 'first' || e.target.name === 'map' || Object.hasOwn(keys,e.target.name)) {
        if (done) resetOutput();
        refreshMap(field('wonder').value,180);
      }
    });
    panel.addEventListener('change', e => {
      updateWater(panel,e.target.name);
      if (e.target.id==='startCiv') updateLeaders('startCiv','startLeader');
      if (e.target.name==='wonder') drawTerrain();
      if (done) $('queryState').textContent = '条件已修改 · 下方为上次结果';
      updateOptions();
    });
    panel.addEventListener('submit',run);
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
    const labels = Object.entries(keys).map(([key,keyCN]) => [...field(key).options].find(o=>o.value===item[keyCN]).text);
    const player = item.领袖键==='RANDOM' ? `随机（抽到${item.领袖}）` : item.领袖;
    return [`地图种子 ${item.地图种子}`,`游戏种子 ${item.游戏种子}`,`玩家 ${player}`,
      `${labels[0]}${item.地图类型} · 气温${labels[1]} · ${labels[2]} · ${labels[3]} · ${labels[4]}海平面`,
      `资源${labels[5]} · ${labels[6]}开局 · 秘密结社（地脉）${labels[7]}`,`随机 AI ${item.随机AI} 个 · 城邦 ${item.城邦数} 个`,
      ...(item.垄断明细 ? ['开启垄断与公司',`${item.资源中心} ${item.起始环}–${item.结束环} 环候选（范围内/全图） ${item.垄断明细}`] : [])].join('\n');
  }
  function render() {
    lastPaint = performance.now();
    const hits = Math.max(0,csv.length-1);
    $('openingTotal').textContent = number(hits);
    $('openingTools').hidden = $('openings').hidden = !hits;
    $('noStarts').hidden = !!hits;
    const target = best[0]?.主奇观 || '不限奇观';
    $('openingSummary').textContent = hits ? `${target} · 显示前 ${best.length} 组，CSV 可下载全部命中` : '固定地图，逐个测试游戏种子';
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
      seed.append(seedButton(item.游戏种子,'游戏种子'),element('small',`(${item.出生X}, ${item.出生Y})${item.玩家回退==='1'?' · 回退':''}`));
      cell(item.文明+(item.领袖键==='RANDOM'?' · 随机':''),item.领袖);
      const dist = item.距主奇观;
      cell(dist ? `${dist} 格`:'—',item.主奇观距最近城邦 ? `城邦 ${item.主奇观距最近城邦} 格`:'',dist && +dist<=4?'close-start':'');
      const goods = cell(`${item.资源总数} 份 · 奢侈 ${item.奢侈数} · 马 ${item.马数}`,item.资源明细,'details');
      showLuxury(goods,item);
      goods.title = [item.资源明细,item.垄断明细].filter(Boolean).join('\n');
      cell(`${item.随机AI} 个 AI`,`${item.城邦数} 个城邦`);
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
    csv=[];best=[];done=0;
    $('queryState').textContent = '等待查询';
    $('queryBar').style.width='0';
    $('noStartsTitle').textContent = '这张图上，谁离奇观最近？';
    $('noStartsText').textContent = '选择文明和目标奇观，查询后可按距离或资源排序。';
    render();
  }
  function setRunning(value) {
    running = value;
    $('startsFields').disabled = value;
    $('stopStarts').hidden = $('startsLive').hidden = !value;
    $('stopStarts').disabled = false;
    $('stopStarts').textContent = '停止查询';
    $('runStarts').textContent = value ? '正在查询…' : '开始查询';
    updateOptions();
  }
  async function run(e) {
    e.preventDefault();
    if (!terrain || running || $('runStarts').disabled) return;
    const body = new URLSearchParams();
    for (const [k,v] of new FormData(panel)) if (v!=='') body.append(k,v);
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
