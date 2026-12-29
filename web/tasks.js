'use strict';
// 三个工作区共用历史、暂停后操作及结果分页。任务编号始终由服务端生成。
const taskUI=(()=>{
  const pages={
    scan:{label:'手动筛选',api:'/api/',tab:'mapsTab',start:'startButton',table:'tableWrap',download:'download'},
    starts:{label:'查出生点',api:'/api/reverse/',tab:'startsTab',start:'runStarts',table:'openings',download:'saveReverse'},
    plan:{label:'规则筛选',api:'/api/plan/',tab:'planTab',start:'runPlan',table:'planScroll',download:'savePlan'}
  };
  const historyBox=$('taskHistory'),appendBox=$('appendDialog');
  const post=(page,route,params)=>request(page.api+route,{method:'POST',body:new URLSearchParams(params)});
  function button(label,fn,css='subtle') {
    const b=element('button',label,css);b.type='button';b.onclick=fn;return b;
  }
  function fail(error) { window.alert(error.message); }
  function setup(kind,refresh,paint) {
    const page=pages[kind];
    page.refresh=refresh;page.paint=paint;
    const controls=element('div',null,'task-controls');controls.hidden=true;
    const resume=button(kind==='starts'?'继续查询':'继续筛选',()=>resumeTask(page),'btn primary');
    resume.id=kind+'Resume';
    const append=button('追加扫描',()=>appendTask(page),'btn');append.id=kind+'Append';
    const caption=element('div',null,'note task-caption');
    const actions=element('div',null,'row');actions.append(resume,append);
    controls.append(caption,actions);
    // 续跑针对已保存的任务，放在结果区，不依赖当前设置草稿。
    $(page.table).closest('.results').querySelector('.heading').after(controls);
    const pager=element('div',null,'task-pager');pager.hidden=true;
    const prev=button('上一页',()=>changePage(page,page.index-1));
    const next=button('下一页',()=>changePage(page,page.index+1));
    const info=element('span');pager.append(prev,info,next);
    $(page.table).before(pager);
    Object.assign(page,{controls,resume,append,caption,pager,prev,next,info,kind});
  }
  function update(kind,job) {
    const page=pages[kind];
    page.job=job;page.index=0;page.pager.hidden=true;
    page.controls.hidden=!job?.jobId || job.running;
    if(!job?.jobId) return;
    $(page.download).href=page.api+'download?jobId='+encodeURIComponent(job.jobId)+(job.scheme?`&scheme=${job.scheme}`:'');
    page.resume.hidden=!job.canResume;page.append.hidden=!job.canAppend;
    page.append.classList.toggle('primary',!job.canResume);
    page.resume.disabled=page.append.disabled=false;
    const label=job.nextSeed===null && !job.canResume ? `共 ${number(job.total)} 张` : job.nextSeed===null ? `清单进度 ${number(job.checkpoint)} / ${number(job.total)}` : `下一张 ${job.nextSeed}`;
    const partial=job.rowTotal>job.safeRows || (job.cancelled && job.perMap && job.trials && !job.checkpoint);
    page.caption.textContent=job.title+' · '+(job.error?'出错':job.cancelled?'已暂停':'已保存')+' · '+label+
      (partial?'。继续时重算未完成的地图，替换临时结果。':'');
    page.caption.title=page.caption.textContent;
    if(!job.running && job.rowTotal>pageLimit) showPager(page);
  }
  function showPager(p) {
    const pages=Math.ceil(p.job.rowTotal/pageLimit);
    p.info.textContent=`第 ${number(p.index+1)} / ${number(pages)} 页 · 共 ${number(p.job.rowTotal)} 条`;
    p.prev.disabled=!p.index;p.next.disabled=p.index+1>=pages;p.pager.hidden=false;
  }
  function clearPager(kind) {
    const page=pages[kind];
    page.pager.hidden=true;
    page.index=0;
    // 让在途翻页请求失效，不让旧页重新填回已清空的列表。
    page.job={...page.job};
  }
  async function changePage(page,index) {
    const job=page.job;
    const ranked=page.kind!=='scan'||job.prefer==='cluster';
    const start=index*pageLimit;
    const limit=Math.min(pageLimit,job.rowTotal-start);
    const offset=ranked?start:job.rowTotal-start-limit;
    page.next.disabled=page.prev.disabled=true;
    try {
      const pane=job.scheme==null?'':`&scheme=${job.scheme}`;
      const data=await request(page.api+(ranked?'best':'results')+`?offset=${offset}&limit=${limit}${pane}`);
      if(page.job!==job) return;
      if(data.jobId!==job.jobId || data.revision!==job.revision) throw Error('任务已切换，请刷新页面。');
      page.paint(data.rows,data.sequences);page.index=index;$(page.table).scrollTop=0;
    } catch(e) {fail(e);}
    finally {if(page.job===job) showPager(page);}
  }
  async function resumeTask(page,append) {
    const job=page.job;
    if(page.dirty && !confirm('继续将沿用保存的条件，放弃尚未提交的修改。要继续吗？')) return;
    page.resume.disabled=page.append.disabled=true;
    try {
      const params={jobId:job.jobId,revision:job.revision};
      if(append) params.append=append;
      await post(page,'resume'+(page.kind==='scan'?computeUI.query():''),params);page.dirty=false;
      await page.refresh();
    } catch(e) {fail(e);}
    finally {page.resume.disabled=page.append.disabled=false;}
  }
  function appendTask(page) {
    const job=page.job,input=$('appendCount');
    const room=2**32-job.total;
    input.max=room;input.value=Math.min(100000,room);
    const summary=()=>{
      const extra=Number(input.value);
      $('appendSummary').textContent=`已保存 ${number(job.checkpoint)} 张 · 追加后累计 ${number(job.total+extra)} 张。`+
        (job.canResume?`先完成剩余 ${number(job.total-job.checkpoint)} 张，再扫描新增区间。`:'沿用本任务条件，从下一张开始。');
    };
    input.oninput=summary;summary();
    $('appendChoices').replaceChildren();
    for(const n of [10000,100000,200000,1000000,room]) {
      if(n>room) continue;
      const b=button(n===room?'扫完剩余种子':`${n/10000} 万`,()=>{input.value=n;summary();},'btn');
      $('appendChoices').append(b);
      if(n===room) break;
    }
    $('appendForm').onsubmit=e=>{e.preventDefault();appendBox.close();resumeTask(page,input.value);};
    appendBox.showModal();
  }
  let histOffset=0;
  async function historyList(offset=0) {
    try {
      const data=await request('/api/history?offset='+offset);
      if(!data.tasks.length && offset) return historyList(offset-30);
      histOffset=offset;
      $('historyBack').disabled=!offset;$('historyNext').disabled=!data.more;
      $('historyPage').textContent=`第 ${1+offset/30} 页`;
      const list=$('taskList');list.replaceChildren();
      if(!data.tasks.length) list.append(element('p','暂无历史任务。开始筛选后会自动保存在本机。','note'));
      for(const t of data.tasks) {
        const page=pages[t.kind], params={jobId:t.jobId};
        const card=element('article',null,'task-entry');
        const title=element('strong',t.title);
        const state=t.running?'运行中':t.error?'出错':t.completed<t.total?'已暂停':'已完成';
        const date=new Date(t.updated).toLocaleString('zh-CN',{month:'numeric',day:'numeric',hour:'2-digit',minute:'2-digit'});
        const line=element('div',null,'row spread');line.append(element('span',`${page.label} · ${state}`),element('time',date));
        const counts=element('p',`${number(t.completed)} / ${number(t.total)} 张 · ${number(t.rowTotal)} 条结果`,'note');
        const actions=element('div',null,'row');
        const open=button(t.busy&&!t.active?'请先暂停当前任务':'打开',async()=>{
          if(page.dirty&&!confirm('切换任务将放弃当前工作区未提交的修改，是否继续？'))return;
          try {
            await post(page,'open',params);historyBox.close();page.dirty=false;
            if(!t.running) await page.refresh();
            $(page.tab).click();
          } catch(e){fail(e);}
        },'btn primary');open.disabled=t.busy&&!t.active;
        const download=element('a','导出 CSV','subtle');download.href=page.api+'download?jobId='+encodeURIComponent(t.jobId);
        const rename=button('重命名',async()=>{
          const title=prompt('任务名称',t.title)?.trim();if(!title)return;
          try {await post(page,'rename',{...params,title});await historyList(offset);
            if(page.job?.jobId===t.jobId){page.caption.textContent=title+page.caption.textContent.slice(page.job.title.length);page.job.title=title;}
          } catch(e) {fail(e);}
        });
        const remove=button('删除',async()=>{
          if(!confirm(`删除「${t.title}」及其全部本地结果？此操作无法撤销，已导出的文件会保留。`)) return;
          try {await post(page,'delete',params);if(t.active) await page.refresh();await historyList(offset);} catch(e) {fail(e);}
        });remove.disabled=t.running;
        actions.append(open,download,rename,remove);card.append(line,title,counts,actions);list.append(card);
      }
      if(!historyBox.open) historyBox.showModal();list.scrollTop=0;
    } catch(e){fail(e);}
  }
  $('taskHistoryButton').onclick=()=>historyList();
  $('historyBack').onclick=()=>historyList(histOffset-30);$('historyNext').onclick=()=>historyList(histOffset+30);
  $('dismissHistory').onclick=()=>historyBox.close();$('cancelAppend').onclick=()=>appendBox.close();
  for(const [kind,id] of Object.entries({scan:'scanForm',starts:'startsForm',plan:'planText'})) {
    for(const type of ['input','change']) $(id).addEventListener(type,e=>{
      if(e.target.id!=='computeBackend') pages[kind].dirty=true;
    });
  }
  function focus(kind) {
    request('/api/focus',{method:'POST',body:new URLSearchParams({kind})}).catch(()=>{});
  }
  function confirmNew(kind) {
    const {job,dirty}=pages[kind];
    if(!job?.jobId || dirty || (!job.canResume && !job.canAppend))return true;
    return confirm(`新任务将从开头重新计算，原结果保留在历史任务中。${job.canResume?'若要接着上次计算，请取消并点「继续」。':'若要扫描下一个区间，请取消并点「追加扫描」。'}确定新建吗？`);
  }
  return {setup,update,clearPager,focus,confirmNew,started(kind){pages[kind].dirty=false;},revision(kind){return pages[kind].job?.revision||0;}};
})();
