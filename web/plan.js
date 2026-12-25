'use strict';
// 生成给外部 Agent 的协议和实时名录。网页从不自行调用模型，也不拼接执行命令。
const planPanel = (() => {
  const api = '/api/plan/';
  let example = '', catalog, checked = '', error = '', activeText = '', job = null, version = 0;
  let checkTimer, pollTimer, submitting = false, requestId = 0;
  function brief() {
    const names = list => list.map(v => v.name).join('、');
    return `请把玩家需求转换为一份 SeedLab/1 方案。默认只找天然地图，除非明确要求计算出生点，否则不添加开局搜索参数。只输出完整纯文本，首行 SeedLab/1，每行一个字段 = 值，不要代码围栏、命令、注释或额外文字。示例中的所有通用项都要给出，未指定的由你合理选择，写在说明里。绝不能把示例种子或筛选条件当玩家要求。明确要求写进条件，偏好写进评分，不擅自加门槛。不能实现的条件如走几回合、可通行路径，先说明限制，不能假装已模拟。
完整开局示例
${example}
参数约定
- 规则集只支持风云变幻。对手写随机。奇观池默认写随机；只有用户明确要求更改生成池时才写「奇观池 = 排除:名称,名称」。开局方案可选「城邦池 = 排除:名称,名称」，不改变城邦数量，启用数不得少于最大城邦数，身份为预测。主奇观和第二奇观是硬性筛选目标，不改变生成池。没有目标写无，指定第二必须有主。要满足多个奇观中的任意一个，两个目标都填无并在条件里用全名和 ||。
- 地图 ${names(catalog.maps)}。尺寸（默认AI/城邦，最大AI/城邦）${catalog.sizes.map(s=>`${s.name}（${s.ai}/${s.minors}，${s.maxAI}/${s.maxMinors}）`).join('、')}。AI 不含玩家。气温 炎热/标准/寒冷，世界年龄 新世界/标准/古老，降雨量 干旱/标准/潮湿/随机，海平面 低/标准/高。各选一项。高地忽略世界年龄和海平面，七大汪洋忽略海平面，内海忽略降雨量和海平面，倾斜轴线忽略气温，随机地图自行决定四项；方案中这些字段仍须填写。
- 资源 稀少/标准/丰富，起始位置 平衡/标准/传奇，秘密结社 关闭/开启（仅模拟地脉）。垄断与公司 关闭/开启（实机设置，统计可垄断须开启）。水上资源 排除/计入，每种改良上限 0到6996 或 不限。难度、速度等只作提示，另写一行 实机备注 = 内容，不参与模拟。不要编造其他字段。
- 地图种子用单个有符号32位整数、英文逗号分隔清单或 起始种子+张数，后者表示含起点的连续区间。游戏种子用单个数或 起始种子+数量，数量1到100000。未指定时选较小的试跑规模，避免组合爆炸。
- 只找图写 玩家 = 不计算，删除游戏种子、随机AI、城邦、每图保留四行，不引用出生字段。生成开局时玩家填领袖全名列表或 随机 或 全部固定领袖，随机AI和城邦写具体数字，城邦可以为0。资源、起始位置、秘密结社、随机AI、城邦、指定领袖允许英文逗号多选，耗时按组合数相乘。每图保留填1至10或每位领袖或全部。所有设置独立于网页。
公式约定
- 条件是布尔式（不限填 true），评分是数值式（不限填 0），分高优先。只用 + - *、比较 == != < <= > >=、逻辑 && || !、括号、min(a,b)、max(a,b)、abs(x)、if(条件,值,值)。每式最多2048字节、128条指令。布尔值用 if 转为数字。缺失不等于零，缺席的奇观要用 if(帕依提提.存在,帕依提提.三环.原始奢侈,0) 保护。
- 中心为主奇观、第二奇观、奇观全名或出生点。支持 奇观名.存在、奇观间距、距离（出生到主）、第二距离、奇观名.出生距离、中心.最近城邦距离、中心.最近AI距离、出生点.淡水、AI、城邦数、出生点.X、出生点.Y、地图宽度、地图高度。0城邦时最近城邦距离缺失。
- 中心.范围.指标，如 主奇观.一环.林丘、出生点.三环.开局马。三环含1到3，第3环仅第三圈，也可2至5环，不含中心。地形指标 陆地、丘陵、森林、雨林、森林或雨林、林丘（森林或雨林丘陵）、草原森林丘陵、草原、平原、沙漠、冻土、雪地。资源指标 资源、奢侈、战略资源、加成资源、具体资源名、孤品、可垄断，也支持 全图.原始孤品。可算粮食、生产力、总产出（仅粮食加生产力）。指标前写原始（天然资源生成结束）、天然（开局后保留）、开局（含补放），如 百内国家公园.三环.原始蜂蜜。查开局的资源默认含补放，查图默认原始。可在层名前加陆地或含水覆盖水上开关。
逐格查询（下面均为表达式片段，不是额外的设置行）
- 在“中心.范围”后可接 .计数(条件)、.存在(条件)、.最大值(数值)、.最小值(数值)、.求和(数值)、.前N求和(3,数值)。后四者可追加一个布尔条件，仅在合格格中统计。N 是 1 到 64 的整数常量，函数名始终是“前N求和”。无合格格时最大最小缺失，计数、求和及前N求和为0。排除奇观、山脉、火山、冰，是否含水由水上资源开关决定。每行公式勿换行。
- “格.”代表当前格，多个限制要在同一个存在或计数内用 && 连接。布尔字段：淡水、沿河、沿海、临湖、可坐城（仅静态地形，不查已有城市或其他玩家）、陆地、湖泊、海洋、海岸、草原、平原、冻土、沙漠、雪地、丘陵、森林、雨林、森林或雨林、林丘、绿洲、沼泽、泛滥平原、地热裂缝、礁石、无地貌、有资源、奢侈、战略资源、加成资源、具体资源名（格.马 或 格.资源 == 马）。简写 主奇观.一环.淡水格、主奇观.一环.可坐城淡水格、主奇观.一环.可坐城格 均为数量。
- 单格数值：格.X、格.Y、格.主奇观邻接数、格.第二奇观邻接数、格.奇观邻接数、格.出生距离（需玩家）、格.粮食、格.生产力、格.金币、格.科技、格.文化、格.信仰、格.粮锤、格.总产出（六项之和）。格.可见总产出、格.可见生产力 等排除未揭示的战略资源收益。产出按未改良基础值，不含文明能力和灾害。单格资源和产出可加原始/天然/开局前缀，如 格.原始可见粮食。
- 找最高产的淡水格用 主奇观.一环.最大值(格.总产出,格.淡水)。只要求附近有淡水时，把 主奇观.一环.可坐城淡水格 >= 1 单独写入条件。可再以当前格为中心查一次邻域（最多三环），内层用“邻格.”。例如 主奇观.二环.最大值(格.一环.前N求和(2,邻格.可见总产出),格.可坐城 && 格.淡水)。
奇观名录 ${names(catalog.wonders)}
城邦名录 ${names(catalog.cityStates)}
资源名录 ${names(catalog.resources)}
领袖名录 ${catalog.leaders.map(l=>l.civilization+'·'+l.name).join('、')}（填玩家只取领袖全名，不含文明前缀）
玩家需求\n${$('planWish').value.trim() || '我将在下一条说明我的需求，请先等我补充。'}`;
  }
  function sync() {
    $('runPlan').disabled = submitting || !!job?.running || !checked || checked!==$('planText').value;
    $('stopPlan').disabled = !job?.running || !!job?.stopping;
    $('stopPlan').textContent = job?.stopping ? '暂停中' : '暂停';
    $('runPlan').textContent=job && !job.running ? '按当前方案新建' : '运行方案';
    $('planLive').hidden = !job?.running;
    $('restorePlan').hidden = !activeText || activeText===$('planText').value;
    $('copyPlan').disabled = !$('planText').value;
    $('copyPlanError').hidden = !error;
  }
  function validate() {
    const id = ++version, text = $('planText').value;
    checked = error = '';clearTimeout(checkTimer);sync();
    const box = $('planCheck'), title = $('planCheckTitle'), summary = $('planSummary');
    box.classList.remove('invalid');title.textContent='方案预览';
    summary.textContent = text.trim() ? '正在检查参数和公式…' : '粘贴完整方案后，这里会显示实际参数、筛选条件和预计计算量。';
    if (!text.trim()) return;
    checkTimer = setTimeout(async () => {
      try {
        const plan = await request(api+'check',{method:'POST',body:text});
        if (id!==version) return;
        checked=text;
        const lines=plan.summary.split('\n');
        title.textContent = lines.shift();
        const cost=element('strong',lines.pop());
        summary.replaceChildren(cost,document.createTextNode(lines.join('\n')));
      } catch (err) {
        if (id!==version) return;
        box.classList.add('invalid');title.textContent='方案需要修改';
        error=err.message;summary.textContent=error;
      }
      sync();
    },180);
  }
  function load(text) {
    $('planText').value=text.trim().replace(/^```[^\n]*\n([\s\S]*)\n```$/,'$1');
    closePreview();validate();
  }
  function message(text='') {
    studio.error('plan',text);
    $('planError').textContent=text;$('planError').hidden=!text;
  }
  // 只为纯找图的方案保留选择。动态排名和跨页均不依赖表格行号。
  const selected=new Map();
  function syncPicked() {
    $('planSelection').hidden=!selected.size;
    $('planCount').textContent=`已选 ${selected.size} 张`;
  }
  function clearPicked() {
    selected.clear();syncPicked();
    for(const box of $('planRows').querySelectorAll('input')) box.checked=false;
  }
  $('clearPlans').onclick=clearPicked;
  $('batchPlans').onclick=()=>{
    try {startPanel.receive([...selected.values()].flatMap(item=>candidates.fromRow(item)));}
    catch(e) {window.alert(e.message);}
  };
  function render(lines) {
    const columns=parseCSV(job.header), rows=$('planRows');
    const settings = new Map(activeText.trim().split('\n').map(s=>[s.split('=')[0].trim(),s.slice(s.indexOf('=')+1).trim()]));
    const manual = settings.get('实机备注');
    const company = settings.get('垄断与公司');
    const labels=[...$('planScroll').querySelectorAll('th')].map(el=>el.textContent);
    rows.replaceChildren();
    for (const line of lines) {
      const values=parseCSV(line),item=Object.fromEntries(columns.map((k,i)=>[k,values[i]]));
      const tr=element('tr');let col=0;
      function cell(text,css) {
        const td=element('td',text,css);td.dataset.label=labels[col++];tr.append(td);return td;
      }
      const score=cell(item.方案评分);
      if (item.命中地块) {
        const tiles=item.命中地块.split('|');
        score.append(element('small',`(${tiles[0].replace(':',', ')})${tiles.length>1?' 等 '+tiles.length+' 格':''}`));
      }
      const seeds=cell();seeds.append(seedButton(item.地图种子,'地图种子'));
      if (item.领袖键) seeds.append(seedButton(item.游戏种子,'游戏种子'));
      const info=cell(item.领袖 || item.主奇观 || item.地图类型);
      info.append(element('small',item.领袖键 ? `${item.随机AI} AI · ${item.城邦数} 城邦${item.距主奇观 ? ' · 距 '+item.距主奇观+' 格':''}` : '仅地图'));
      cell(`${item.资源中心 || item.主奇观 || '全图'}${item.起始环==='0'?'':' 1–3 环'} · ${item.资源明细 || '无资源'}`,'details');
      const view=element('button','预览','btn preview');bindPreviewRow(tr,view,item);
      const action=element('button',item.领袖键?'复制设置':'查出生点','btn check-start');
      if (item.领袖键) {
        action.title=[startPanel.settings(item,false),'风云变幻 · 随机对手 · 垄断与公司'+company,manual ? '实机备注（未模拟） '+manual : ''].filter(Boolean).join('\n');
        action.onclick=()=>copyText(action.title,'本局设置');
      } else action.onclick=()=>startPanel.open(item);
      const buttons=element('div',null,'row');
      if(!item.领袖键) {
        const box=document.createElement('input');box.type='checkbox';box.checked=selected.has(item.地图种子);
        box.setAttribute('aria-label','选择地图 '+item.地图种子);
        box.onchange=()=>{
          if(box.checked) selected.set(item.地图种子,item);else selected.delete(item.地图种子);
          syncPicked();
        };
        buttons.append(box);
      }
      buttons.append(view,action);cell().append(buttons);rows.append(tr);
    }
    $('planScroll').hidden=!lines.length;$('planEmpty').hidden=!!lines.length;
    $('planEmpty').querySelector('h3').textContent=job.running?'正在搜索符合条件的地图':job.cancelled?'已暂停，暂无命中':'没有找到符合条件的结果';
    $('planEmpty').querySelector('p').textContent=job.running?'命中后会按评分更新列表。':'可以增加搜索范围，或请 Agent 放宽硬性条件。';
  }
  async function poll() {
    clearTimeout(pollTimer);const id=++requestId;
    try {
      const next=await request(api+'status');
      if (id!==requestId || !next.jobId) return;
      const changed=job?.jobId!==next.jobId || job.revision!==next.revision;
      const redraw=changed || next.rowTotal!==job.rowTotal || !next.running;
      const data=changed ? await request(api+'conditions') : null;
      const best=redraw ? await request(api+'best') : null;
      if (id!==requestId) return;
      if ((data && data.jobId!==next.jobId) || (best && best.jobId!==next.jobId)) return poll();
      if (changed) {
        if (job?.jobId!==next.jobId) clearPicked();
        activeText=data.form;
        if (!$('planText').value) load(activeText);
      }
      job=next;taskUI.update('plan',job);sync();message(job.error);
      $('planResultTitle').textContent=`${activeText.match(/^名称\s*=\s*(.+)/m)?.[1] || '本批'} · 评分排行`;
      $('planProgress').textContent=`${job.running?'计算中':job.error?'运行失败':job.cancelled?'已暂停':'已完成'} · ${number(job.completed)} / ${number(job.total)} 张，命中 ${number(job.hits)} 张`+
        (job.perMap?` · 已尝试 ${number(job.trials)} 组，达标 ${number(job.passed)} 组`:'') + (job.rowTotal>250?(job.running?' · 显示前 250 条':' · 可分页查看'):'');
      $('planMeter').hidden=false;$('planMeter').max=job.total;$('planMeter').value=job.completed;
      $('savePlan').hidden=!job.file || !!job.error;
      if (redraw) render(best.rows);
      if (job.running) pollTimer=setTimeout(poll,500);
    } catch (err) {
      if (id!==requestId) return;
      message(err.message);if (job?.running) pollTimer=setTimeout(poll,1500);
    }
  }
  function show() {
    workspaceUI.show('plan');
    poll();
  }
  function setup(data) {
    taskUI.setup('plan',async()=>{
      clearPicked();job=null;activeText='';load('');$('planRows').replaceChildren();
      $('planEmpty').hidden=false;$('planScroll').hidden=$('savePlan').hidden=$('planMeter').hidden=true;
      $('planResultTitle').textContent='评分排行';$('planProgress').textContent='暂无运行记录';
      taskUI.update('plan',null);await poll();
    },render);
    catalog=data;
    $('planTab').disabled=false;$('planTab').onclick=show;
    $('planText').oninput=()=>{if(dialog.open)closePreview();validate();};
    $('planText').onpaste=e=>{
      const text=e.clipboardData.getData('text');
      if (text.trim().startsWith('```') || text.trim().startsWith('SeedLab/1')) {e.preventDefault();load(text);}
    };
    $('openPlanFile').onclick=()=>$('planFile').click();
    $('planFile').onchange=async e=>{
      const file=e.target.files[0];e.target.value='';if(!file)return;
      try {if(file.size>131072) throw Error('方案不能超过 128 KiB');load(await file.text());message();}
      catch(err){message(err.message);}
    };
    const withExample = fn=>async()=>{
      try {
        if (!example) {const res=await fetch('/plan-example.txt');if(!res.ok)throw Error('示例载入失败');example=(await res.text()).trim();}
        fn();
      } catch(err) {message(err.message);}
    };
    $('loadExample').onclick=withExample(()=>load(example));
    $('loadTileExample').onclick=async()=>{
      try {
        const res=await fetch('/tile-example.txt');
        if(!res.ok)throw Error('地块示例载入失败');
        load((await res.text()).trim());
      } catch(err) {message(err.message);}
    };
    $('copyBrief').onclick=withExample(()=>copyText(brief(),'需求和规则说明'));
    $('copyPlan').onclick=()=>copyText($('planText').value,'完整方案');
    $('copyPlanError').onclick=()=>copyText(`请根据错误修正下列方案，重新输出完整的 SeedLab/1 纯文本。\n${error}\n${$('planText').value}`,'错误信息和方案');
    $('restorePlan').onclick=()=>{load(activeText);studio.open('plan');};
    $('runPlan').onclick=async()=>{
      if (!checked || checked!==$('planText').value || submitting || job?.running) return;
      if(!taskUI.confirmNew('plan'))return;
      submitting=true;sync();message();closePreview();
      try {await request(api+'scan',{method:'POST',body:checked});taskUI.started('plan');studio.close('plan');await poll();}
      catch(err) {await poll();message(err.message);}
      finally {submitting=false;sync();}
    };
    $('stopPlan').onclick=async()=>{
      if(!job?.running)return;
      try {await request(api+'stop',{method:'POST',body:new URLSearchParams({jobId:job.jobId,revision:job.revision})});await poll();}
      catch(err){message(err.message);}
    };
    if(location.hash==='#plan')show();else poll();
  }
  return {setup};
})();
