'use strict';
// 生成给外部 Agent 的协议和实时名录。网页从不自行调用模型，也不拼接执行命令。
const planPanel = (() => {
  const api = '/api/plan/';
  let catalog, checked = '', error = '', activeText = '', job = null, version = 0;
  let checkTimer, pollTimer, submitting = false, requestId = 0;
  // 提示词与仓库文档同源。示例读取实际可运行的方案，名录按当前引擎动态附加。
  async function guideText(path) {
    const res=await fetch('/'+path+'.txt');
    if(!res.ok)throw Error('规则说明或示例载入失败');
    return (await res.text()).trim();
  }
  function brief(guide,sites,opening) {
    const names = list => list.map(v => v.name).join('、');
    return `${guide}

完整示例一：先扫描全图，后续再查出生点
${sites}

完整示例二：直接找开局
${opening}

本版本的可用名录（只从相应名录中取全名）
地图 ${names(catalog.maps)}
尺寸（默认AI/城邦，最大AI/城邦）${catalog.sizes.map(s=>`${s.name}（${s.ai}/${s.minors}，${s.maxAI}/${s.maxMinors}）`).join('、')}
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
  function render(lines,sequences=[]) {
    const columns=parseCSV(job.header), rows=$('planRows');
    const settings = new Map(activeText.trim().split('\n').map(s=>[s.split('=')[0].trim(),s.slice(s.indexOf('=')+1).trim()]));
    const manual = settings.get('实机备注');
    const company = settings.get('垄断与公司');
    const labels=[...$('planScroll').querySelectorAll('th')].map(el=>el.textContent);
    rows.replaceChildren();
    for (const [index,line] of lines.entries()) {
      const values=parseCSV(line),item=Object.fromEntries(columns.map((k,i)=>[k,values[i]]));
      if (+item.本图保留>1 && sequences[index]!=null) {
        item.centerGroup={jobId:job.jobId,revision:job.revision,offset:sequences[index]-Number(item.图内排名)+1,limit:item.本图保留};
      }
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
      info.append(element('small',item.领袖键 ? `${item.随机AI} AI · ${item.城邦数} 城邦${item.距主奇观 ? ' · 距 '+item.距主奇观+' 格':''}`
        : item.本图保留 ? `中心 ${item.图内排名} / ${item.本图保留}` : '仅地图'));
      const detail=cell(`${item.资源中心 || item.主奇观 || '全图'}${item.起始环==='0'?'':' 1–3 环'} · ${item.资源明细 || '无资源'}`,'details');
      if (item.本图保留 && +item.同种份数>1)
        detail.append(element('small',`同种最多：${item.最多同种资源} × ${item.同种份数}`));
      const view=element('button','预览','btn preview');bindPreviewRow(tr,view,item);
      const action=element('button',item.领袖键?'复制设置':'查出生点','btn check-start');
      if (item.领袖键) {
        action.title=[startPanel.settings(item,false),'风云变幻 · 随机对手 · 垄断与公司'+company,manual ? '实机备注（未模拟） '+manual : ''].filter(Boolean).join('\n');
        action.onclick=()=>copyText(action.title,'本局设置');
      } else action.onclick=()=>startPanel.open(item);
      const buttons=element('div',null,'row');
      if(!item.领袖键) {
        const box=document.createElement('input');box.type='checkbox';box.dataset.seed=item.地图种子;
        const prev=selected.get(item.地图种子);
        box.checked=!!prev && prev.资源中心坐标===item.资源中心坐标;
        box.setAttribute('aria-label','选择地图 '+item.地图种子+(item.资源中心坐标?' 中心 '+item.资源中心坐标:''));
        if (item.本图保留) box.title='批量反查每张图选一个中心；勾选同图其他位置会替换原选择。';
        box.onchange=()=>{
          if(box.checked) {
            for(const other of rows.querySelectorAll('input:checked'))
              if(other!==box && other.dataset.seed===item.地图种子)other.checked=false;
            selected.set(item.地图种子,item);
          } else selected.delete(item.地图种子);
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
      if ((data && data.jobId!==next.jobId) || (best && (best.jobId!==next.jobId || best.revision!==next.revision))) return poll();
      if (changed) {
        if (job?.jobId!==next.jobId) clearPicked();
        activeText=data.form;
        if (!$('planText').value) load(activeText);
      }
      job=next;taskUI.update('plan',job);sync();message(job.error);
      $('planResultTitle').textContent=`${activeText.match(/^名称\s*=\s*(.+)/m)?.[1] || '本批'} · 评分排行`;
      $('planProgress').textContent=`${job.running?'计算中':job.error?'运行失败':job.cancelled?'已暂停':'已完成'} · ${number(job.completed)} / ${number(job.total)} 张，命中 ${number(job.hits)} 张`+
        (job.perMap?` · 已尝试 ${number(job.trials)} 组，达标 ${number(job.passed)} 组`:job.header.includes('本图保留')?` · 保留 ${number(job.rowTotal)} 个中心`:'') + (job.rowTotal>250?(job.running?' · 显示前 250 条':' · 可分页查看'):'');
      $('planMeter').hidden=false;$('planMeter').max=job.total;$('planMeter').value=job.completed;
      $('savePlan').hidden=!job.file || !!job.error;
      if (redraw) render(best.rows,best.sequences);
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
    for(const [id,path] of [['loadExample','plan-example'],['loadTileExample','tile-example'],['loadSiteExample','site-example']]) {
      $(id).onclick=async()=>{
        try {load(await guideText(path));} catch(err) {message(err.message);}
      };
    }
    $('copyBrief').onclick=async()=>{
      try {
        const texts=await Promise.all(['plan-guide','site-example','plan-example'].map(guideText));
        await copyText(brief(...texts),'需求和规则说明');
      } catch(err) {message(err.message);}
    };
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
