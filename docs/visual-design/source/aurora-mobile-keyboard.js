// Local demo. Only count text from an explicit paste event. No host connection.
function createKeyboard(dock, onResize) {
  const panel = dock.querySelector('.kbd-panel');
  const tabs = [...dock.querySelectorAll('[role=tab]')];
  const feedback = dock.querySelector('output');
  const presses = new Map();
  const mods = new Map();
  const combine = document.createElement('button');
  combine.type='button';
  combine.className='kbd-combine';
  combine.setAttribute('role','switch');
  combine.setAttribute('aria-checked','false');
  combine.textContent='组合';
  combine.title='开启后可依次选择修饰键，再按一个普通键';
  const combining = () => combine.getAttribute('aria-checked') === 'true';
  function setCombine(enabled) {
    for(const {b} of presses.values())delete b.dataset.state;
    presses.clear();
    mods.clear();
    combine.setAttribute('aria-checked',String(enabled));
    feedback.hidden = true;
    refresh();
  }
  combine.addEventListener('click',()=>setCombine(!combining()));
  let host = 'windows', mode = 'ime', lang = '中', symbols = false, caps = false, buffer = '', feedbackTimer;
  const candidates = {ni:'你 尼 呢',hao:'好 号 浩',nihao:'你好 你号',ji:'极 即 机',guang:'光 广',jiguang:'极光 激光',zhongwen:'中文',shuru:'输入',wo:'我 握',de:'的 得',shi:'是 时 事'};
  function echo(text) {
    clearTimeout(feedbackTimer);
    feedback.textContent = text;
    feedback.hidden = false;
    feedbackTimer = setTimeout(() => feedback.hidden = true, 1100);
  }
  const fnKeys = {'←':'Home','→':'End','↑':'PgUp','↓':'PgDn',Backspace:'Del'};
  const shortcuts = shortcutBoard(dock,panel,echo,layout,fnKeys);
  function refresh() {
    if (host==='mac' && mode==='pc') {
      for (const b of panel.querySelectorAll('[data-code]')) {
        const code=b.dataset.code;
        if (fnKeys[code]) b.textContent=mods.has('Fn')?fnKeys[code]:(code==='Backspace'?'Delete':code);
      }
    }
    for (const b of panel.querySelectorAll('[data-mod]')) {
      const state = mods.get(b.dataset.mod)?.state || 'off';
      b.dataset.state = state;
      b.setAttribute('aria-pressed', String(state !== 'off'));
      b.setAttribute('aria-label', b.textContent + ({selected:' 待组合',held:' 按住中'}[state] || ''));
    }
    const shift = mods.has('Shift');
    for (const b of panel.querySelectorAll('[data-letter]')) {
      const upper = mode === 'pc' ? caps !== shift : shift;
      b.textContent = upper ? b.dataset.letter : b.dataset.letter.toLowerCase();
    }
    for (const b of panel.querySelectorAll('[data-upper]')) b.textContent = shift ? b.dataset.upper : b.dataset.code;
    for (const b of panel.querySelectorAll('[data-code="Caps"]')) b.setAttribute('aria-pressed', String(caps));
    const strip = panel.querySelector('.ime-options');
    if (strip) {
      strip.replaceChildren();
      if (buffer) {
        const phonetic = document.createElement('strong');
        phonetic.textContent = buffer;
        strip.append(phonetic);
        for (const word of (candidates[buffer] || buffer).split(' ')) strip.append(key(word,'candidate'));
      } else {
        strip.append(key('粘贴','paste'),key('你好','candidate'),key('极光','candidate'),key('远程桌面','candidate'));
      }
    }
  }
  function release() {
    shortcuts.close();
    combine.setAttribute('aria-checked','false');
    presses.clear(); mods.clear(); buffer = ''; symbols = false; caps = false;
    feedback.hidden = true; clearTimeout(feedbackTimer);
    refresh();
  }
  function key(label, kind='key', code=label, weight=1) {
    const b = document.createElement('button');
    b.type = 'button'; b.className = 'keycap'; b.dataset.kind = kind;
    b.dataset.code = code; b.style.flexGrow = weight;
    if (kind === 'mod') b.dataset.mod = code;
    if (/^[A-Z]$/.test(label) && kind === 'key') b.dataset.letter = label;
    b.textContent = label;
    if (kind==='mod') b.title = '按住可多指组合，打开「组合」可单手依次选择';
    if (code==='Backspace' && mode==='ime') {
      b.setAttribute('aria-label','退格');
      const icon = document.createElement('img');
      icon.src='assets/icons/lucide/delete.svg';
      icon.alt='';
      icon.draggable=false;
      b.replaceChildren(icon);
    }
    if(code==='Fn') b.title='配合方向键翻页或定位，配合 Delete 向前删除';
    return b;
  }
  const mod = t=>key(t,'mod');
  const fn = (t,w=1,code=t)=>key(t,'fn',code,w);
  function row(keys, cls='') {
    const line=document.createElement('div');
    line.className='key-line '+cls;
    for (const item of keys) line.append(typeof item==='string'?key(item):item);
    panel.append(line);
  }
  function layout(editControl = null) {
    const mac = host==='mac', win = host==='windows';
    const meta=mac?'Cmd':win?'Win':'Meta', alt=mac?'Opt':'Alt';
    const letters=s=>[...s];
    const del=()=>mode==='pc'||editControl ? fn(mac?'Delete':'Backspace',mac?1.7:2.25,'Backspace') : fn('退格',1.4,'Backspace');
    const enter=()=>fn(mac?'Return':'Enter',1.55,'Enter');
    panel.replaceChildren();
    if (mode==='ime') {
      row([], 'ime-options');
      if (symbols) {
        row(letters('1234567890'));
        row(letters('@#$%&-+()/'));
        row([...letters('!?.,:;_='),del()]);
      } else {
        row(letters('QWERTYUIOP'));
        row(letters('ASDFGHJKL'),'middle-letters');
        row([mod('Shift'),...letters('ZXCVBNM'),del()]);
      }
      row([fn(symbols?'ABC':'123',1.3,'symbols'),fn(lang,1,'lang'),',',key('空格','key','Space',5),'.',fn('换行',1.55,'Enter')]);
    } else if (mode==='shortcuts' && !editControl) {
      shortcuts.render(host);
    } else {
      const pairs=(normal,upper)=>letters(normal).map((ch,i)=>{
        const b=key(ch); b.dataset.upper=upper[i]; return b;
      });
      const extraKeys = mac ? [] : ['PrtSc','ScrLk','Pause'];
      const extra = extraKeys.map(label=>{
        const button=fn(label);
        button.title=({PrtSc:'Print Screen',ScrLk:'Scroll Lock'})[label] || label;
        button.setAttribute('aria-label',button.title);
        return button;
      });
      row([fn('Esc'),...Array.from({length:12},(_,i)=>'F'+(i+1)),...extra],'pc-functions');
      row([...pairs('`1234567890-=','~!@#$%^&*()_+'),del()]);
      row([fn('Tab',1.4),...letters('QWERTYUIOP'),...pairs('[]\\','{}|')]);
      row([fn('Caps',1.55),...letters('ASDFGHJKL'),...pairs(";' ",':" ').slice(0,2),enter()]);
      row([mod('Shift'),...letters('ZXCVBNM'),...pairs(',./','<>?'),fn('↑')],'pc-shift');
      const modifiers = mac ? ['Fn','Ctrl',alt,meta] : ['Ctrl',meta,alt];
      const bottom = document.createElement('div');
      bottom.className='pc-bottom';
      bottom.append(...modifiers.map(mod),key('Space','key','Space',5),editControl || combine);
      row([bottom,...['←','↓','→'].map(t=>fn(t))],'pc-navigation');
      if (!mac) {
        const side = document.createElement('div');
        side.className='pc-aux';
        side.setAttribute('role','group');
        side.setAttribute('aria-label','导航与编辑键');
        for (const label of ['Ins','Del','Home','End','PgUp','PgDn']) {
          const button=fn(label);
          button.title=({PgUp:'Page Up',PgDn:'Page Down',Ins:'Insert',Del:'Delete'})[label] || label;
          button.setAttribute('aria-label',button.title);
          side.append(button);
        }
        panel.append(side);
      }
    }
    refresh(); onResize();
  }
  function select(next) {
    release();
    mode = next==='edit'?'shortcuts':['ime','shortcuts','pc'].includes(next)?next:'ime';
    dock.dataset.mode=mode;
    for (const tab of tabs) {
      const selected=tab.dataset.kbdTab===mode;
      tab.setAttribute('aria-selected',String(selected));
      tab.tabIndex=selected?0:-1;
      if(selected)panel.setAttribute('aria-labelledby',tab.id);
    }
    layout();
    if(next==='edit')shortcuts.edit();
  }
  function tapMod(code,prior) {
    mods.delete(code);
    if (!combining() && code!=='Fn') echo(code);
    else if (!prior) mods.set(code,{state:'selected'});
    refresh();
  }
  function consumeSelected() {
    for (const press of presses.values()) if (press.mod) press.used=true;
    for (const [m,v] of mods) if (v.state==='selected') mods.delete(m);
  }
  function activate(b) {
    const {kind,code}=b.dataset;
    if (kind==='mod') return tapMod(code,mods.get(code));
    if (code==='Caps') {caps=!caps;consumeSelected();refresh();return;}
    if (kind==='paste') {buffer='';echo('粘贴示例 · Aurora');refresh();return;}
    if (kind==='candidate') {buffer='';echo(b.textContent);refresh();return;}
    if (code==='symbols'||code==='lang') {
      if (code==='symbols') symbols=!symbols; else lang=lang==='中'?'英':'中';
      buffer='';mods.clear();layout();return;
    }
    if (mode==='ime' && lang==='中' && !symbols && !mods.size && b.dataset.letter) {
      buffer=(buffer+code.toLowerCase()).slice(0,16);refresh();return;
    }
    if (buffer && code==='Backspace') {buffer=buffer.slice(0,-1);refresh();return;}
    const mapped = mods.has('Fn') && fnKeys[code];
    const held = [...mods.keys()].filter(k=>!mapped || k!=='Fn');
    const down=mode==='pc'?[...presses.values()].filter(p=>!p.mod && p.b!==b).map(p=>p.b.dataset.code):[];
    const combo=[...new Set([...held,...down,mapped||code])].join('+');
    echo(buffer?(candidates[buffer]||buffer).split(' ')[0]:mode==='ime'&&b.dataset.letter?b.textContent:combo);
    buffer='';
    consumeSelected();
    refresh();
  }
  panel.addEventListener('pointerdown',e=>{
    if(shortcuts.active)return;
    const b=e.target.closest('.keycap');
    if(!b || e.button!==0)return;
    const mod=b.dataset.mod;
    if(mod && mods.get(mod)?.state==='held')return;
    b.setPointerCapture(e.pointerId);
    presses.set(e.pointerId,{b,mod,prev:mods.get(mod),start:performance.now()});
    if(mod) {mods.set(mod,{state:'held'});refresh();}
    else {if(mode==='pc') b.dataset.state='held';activate(b);}
  });
  function finish(e) {
    const press=presses.get(e.pointerId);
    if(!press)return;
    presses.delete(e.pointerId);
    if(!press.mod){delete press.b.dataset.state;return;}
    if(e.type==='pointerup'&&!press.used&&(!combining()||performance.now()-press.start<420)) tapMod(press.mod,press.prev);
    else {mods.delete(press.mod);refresh();}
  }
  for(const event of ['pointerup','pointercancel','lostpointercapture'])panel.addEventListener(event,finish);
  panel.addEventListener('click',e=>{
    if(shortcuts.active)return;
    const b=e.target.closest('.keycap');
    if(b && e.detail===0)activate(b);
  });
  for (const tab of tabs) {
    tab.addEventListener('click',()=>select(tab.dataset.kbdTab));
    tab.addEventListener('keydown',e=>{
      if(!['ArrowLeft','ArrowRight'].includes(e.key))return;
      e.preventDefault();
      const other=tabs[(tabs.indexOf(tab)+(e.key==='ArrowRight'?1:2))%3];
      other.focus();other.click();
    });
  }
  document.addEventListener('paste',e=>{
    if(dock.hidden || mode!=='ime' || dock.inert)return;
    e.preventDefault();buffer='';refresh();
    echo('已粘贴 · '+Array.from(e.clipboardData.getData('text/plain')).length+' 字符');
  });
  function deactivate() {
    if(dock.hidden||shortcuts.active)return;
    release();
    layout();
  }
  window.addEventListener('blur',deactivate);
  document.addEventListener('visibilitychange',()=>{if(document.hidden)deactivate();});
  return {select,release,setHost(value) {
    host=['mac','macos','darwin'].includes(value)?'mac':value;
    dock.dataset.host = host;
    if(!dock.hidden)select(mode);
  }};
}

// Shortcut slots are local to the controlled OS. Edits never dispatch key events.
function shortcutBoard(dock, panel, echo, drawKeyboard, fnKeys) {
  const bar = dock.querySelector('.kbd-bar');
  const toolbar = document.createElement('div');
  toolbar.className = 'shortcut-tools';
  toolbar.hidden = true;
  bar.after(toolbar);
  let host, slots, draft, moving, editing;
  const memory = new Map();
  const trash=document.createElement('div');
  trash.className='shortcut-trash';
  trash.hidden=true;
  panel.after(trash);
  trash.innerHTML='<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" > <path d="M10 11v6" /> <path d="M14 11v6" /> <path d="M19 6v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V6" /> <path d="M3 6h18" /> <path d="M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2" /> </svg><span>拖到此处移除</span>';
  function overTrash(e){
    if(trash.hidden||!drag?.floating)return false;
    const area=trash.getBoundingClientRect();
    const key=drag.floating.getBoundingClientRect();
    const frame=dock.getBoundingClientRect();
    const inside=(r)=>e.clientX>=r.left&&e.clientX<=r.right&&e.clientY>=r.top&&e.clientY<=r.bottom;
    if(!inside(frame))return false;
    if(inside(area))return true;
    // A lifted key can reach the bin before the pointer. Ignore glancing edges
    // and never arm over another row or beyond the bottom of the bin.
    const center=drag.rotated?(key.top+key.bottom)/2:(key.left+key.right)/2;
    if(drag.rotated)return e.clientX>=area.left && center>=area.top && center<=area.bottom &&
      key.left<=area.right-key.width/4;
    return e.clientY<=area.bottom && center>=area.left && center<=area.right &&
      key.bottom>=area.top+key.height/4;
  }
  function showTrashState(e){
    const armed=overTrash(e);
    trash.classList.toggle('armed',armed);
    trash.lastChild.textContent=armed?'松手移除':'拖到此处移除';
    return armed;
  }
  const slotButtons=panel.getElementsByClassName('shortcut-slot');
  function addSlot(){
    form(draft.length);
  }
  const storageKey = () => 'aurora.preview.shortcuts.v2.' + host;
  const mac = () => host === 'mac';
  function defaults() {
    const cmd = mac() ? 'Cmd' : 'Ctrl';
    const edit = [['复制','C'],['粘贴','V'],['剪切','X'],['撤销','Z'],['重做',mac()?'Shift+Z':'Y'],['全选','A'],['保存','S'],['查找','F']];
    const actions = mac()
      ? [['切换应用','Cmd+Tab'],['截屏','Cmd+Shift+3'],['区域截屏','Cmd+Shift+4'],['聚焦搜索','Cmd+Space'],['强制退出','Cmd+Opt+Esc'],['锁屏','Ctrl+Cmd+Q']]
      : [['切换窗口','Alt+Tab'],['截屏','PrtSc'],['区域截屏','Win+Shift+S'],['任务视图','Win+Tab'],['显示桌面','Win+D'],['安全选项','Ctrl+Alt+Del']];
    if (!mac()) actions.push(['锁屏','Win+L']);
    else actions.push(['隐藏应用','Cmd+H']);
    return [...edit.map(([name,k])=>[name,cmd+'+'+k]),...actions];
  }
  function button(label,handler,cls='') {
    const b=document.createElement('button');
    b.type='button';b.className=cls;b.textContent=label;b.onclick=handler;
    return b;
  }
  function render(os) {
    host=os;
    if(!memory.has(host)){
      try {
        const stored=localStorage.getItem(storageKey());
        const data=JSON.parse(stored ??
          localStorage.getItem('aurora.preview.shortcuts.v1.'+host));
        if(Array.isArray(data)&&data.every(v=>v===null||
            (Array.isArray(v)&&v.length===2&&v.every(x=>typeof x==='string')))) memory.set(host,(stored?data:data.slice(0,15)).filter(Boolean));
      } catch {}
    }
    slots=memory.get(host)||defaults();
    grid();
  }
  function close(){
    trash.hidden=true;
    draft=null;moving=null;editing=null;
    bar.hidden=false;toolbar.hidden=true;
    toolbar.classList.remove('shortcut-fields');
    resetDrag();
  }
  function header(title,back,accept,acceptLabel) {
    trash.hidden=true;
    bar.hidden=true;toolbar.hidden=false;
    const heading=document.createElement('strong');heading.textContent=title;
    toolbar.replaceChildren(button('取消',back),heading,button(acceptLabel,accept,'save-action'));
  }
  function finish(save){
    if(save){
      memory.set(host,draft);
      slots=draft;
      try { localStorage.setItem(storageKey(),JSON.stringify(slots)); }
      catch { echo('仅保留到本次预览结束'); }
    }
    close();grid();panel.scrollTop=0;
  }
  function grid(){
    dock.dataset.mode="shortcuts";
    trash.hidden=!draft;
    editing=null;moving=null;
    toolbar.classList.remove('shortcut-fields');
    resetDrag();
    panel.replaceChildren();
    if(draft){
      bar.hidden=true;toolbar.hidden=false;
      toolbar.replaceChildren(button('取消',()=>finish(false)),
        button('恢复默认',()=>{draft=defaults();grid();},'reset-shortcuts'),
        button('完成',()=>finish(true),'save-action'));
    }
    const items=draft||slots;
    items.forEach(([label,code])=>{
      const b=button(label||code,()=>{
        const i=Array.prototype.indexOf.call(slotButtons,b);
        if(!draft){echo(code);return;}
        if(moving!==null){
          [draft[i],draft[moving]]=[draft[moving],draft[i]];
          grid();return;
        }
        form(i);
      },'shortcut-slot');
      b.dataset.code=code;
      if(label){
        const small=document.createElement('small');
        small.textContent=code;
        b.append(small);
      }
      b.title=[label,code].join(' ').trim();
      if(draft)b.classList.add('editable');
      panel.append(b);
    });
    const manage=draft ? button('添加',addSlot,'shortcut-manage shortcut-add')
      : button('编辑',()=>{draft=slots.slice();grid();panel.scrollTop=0;},'shortcut-manage');
    const icon=document.createElement('i');
    icon.className=draft?'icon plus':'icon pencil';
    icon.setAttribute('aria-hidden','true');
    manage.prepend(icon);
    panel.prepend(manage);

  }
  // Capture on the panel so the dragged slot can follow the pointer even in rotated previews.
  let drag;
  function resetDrag(){
    if(!drag)return;
    trash.classList.remove('armed');
    trash.lastChild.textContent='拖到此处移除';
    // End residual swap animations before the next pointer can hit a moving key.
    if(drag.active)for(const node of drag.nodes)node.getAnimations().forEach(animation=>animation.cancel());
    drag.source.classList.remove('dragging');
    drag.floating?.remove();
    drag=null;
  }
  panel.addEventListener('pointerdown',e=>{
    const source=e.target.closest('.shortcut-slot');
    if(!draft||moving!==null||!source||!source.dataset.code||e.button!==0||!e.isPrimary)return;
    const nodes=[...panel.querySelectorAll('.shortcut-slot')];
    const from=nodes.indexOf(source);
    drag={started:performance.now(),scrollTop:panel.scrollTop,source,id:e.pointerId,x:e.clientX,y:e.clientY,from,to:from,nodes,
      before:draft.slice(),cells:nodes.map(b=>b.getBoundingClientRect()),
      rotated:getComputedStyle(dock).getPropertyValue('--rotated').trim()==='1'};
  });
  function translate(x,y){
    return drag.rotated?'translate('+y+'px,'+(-x)+'px)':'translate('+x+'px,'+y+'px)';
  }
  function swapPreview(to){
    const {from,nodes,cells,before}=drag;
    if(to===drag.to)return;
    const previous=drag.to;
    const order=nodes.slice();
    draft=before.slice();
    [draft[from],draft[to]]=[draft[to],draft[from]];
    [order[from],order[to]]=[order[to],order[from]];
    for(const [i,b] of order.entries()){
      if(slotButtons[i]!==b)panel.insertBefore(b,slotButtons[i]);
    }
    drag.to=to;
    if(matchMedia('(prefers-reduced-motion: reduce)').matches)return;
    for(const index of [previous,to]){
      if(index===from)continue;
      const b=nodes[index];
      const start=cells[index===previous?from:index];
      const end=cells[index===previous?index:from];
      b.getAnimations().forEach(a=>a.cancel());
      b.animate([{transform:translate(start.left-end.left,start.top-end.top)},{transform:'none'}],{duration:125,easing:'ease-out'});
    }
  }
  panel.addEventListener('pointermove',e=>{
    if(!drag||drag.id!==e.pointerId)return;
    const dx=e.clientX-drag.x,dy=e.clientY-drag.y;
    const along=drag.rotated?-dx:dy;
    const across=drag.rotated?dy:dx;
    if(!drag.active && !drag.scroll && Math.hypot(dx,dy)<7)return;
    if(drag.scroll || (!drag.active && e.pointerType==='touch' && panel.scrollHeight>panel.clientHeight &&
        performance.now()-drag.started<180 && Math.abs(along)>Math.abs(across))){
      if(!drag.scroll)panel.setPointerCapture(e.pointerId);
      drag.scroll=true;
      panel.scrollTop=drag.scrollTop-along;
      return;
    }
    if(!drag.active){
      drag.active=true;
      panel.setPointerCapture(e.pointerId);
      // The scrollable grid clips its children. Draw the lifted key in the dock.
      const floating=drag.source.cloneNode(true);
      floating.className='shortcut-floating';
      floating.tabIndex=-1;
      floating.setAttribute('aria-hidden','true');
      floating.removeAttribute('data-code');
      floating.removeAttribute('title');
      dock.append(floating);
      drag.floating=floating;
      drag.source.classList.add('dragging');
    }
    const {cells,from,floating,rotated}=drag;
    const bounds=panel.getBoundingClientRect();
    const outside=e.clientX<bounds.left||e.clientX>bounds.right||e.clientY<bounds.top||e.clientY>bounds.bottom;
    const to=cells.findIndex(r=>e.clientX>=r.left&&e.clientX<r.right&&e.clientY>=r.top&&e.clientY<r.bottom);


    // Work in the keyboard's landscape coordinates, including simulated rotation.
    const frame=dock.getBoundingClientRect();
    const start=cells[from];
    const w=rotated?start.height:start.width;
    const h=rotated?start.width:start.height;
    const left=rotated?start.top-frame.top+dy:start.left-frame.left+dx;
    const top=rotated?frame.right-start.right-dx:start.top-frame.top+dy;
    const first=panel.firstElementChild.getBoundingClientRect();
    const minX=rotated?first.top-frame.top:first.left-frame.left;
    const minY=rotated?frame.right-bounds.right:bounds.top-frame.top;
    const maxX=dock.clientWidth-minX-w;
    const maxY=trash.offsetTop+trash.offsetHeight-h;
    const x=Math.max(minX,Math.min(maxX,left));
    // Ease out the lift near the bin so the key can reach its lower edge.
    const lift=Math.min(6,Math.max(0,(maxY-top)*0.2));
    const y=Math.max(minY,Math.min(maxY,top-lift));
    floating.style.width=w+'px';
    floating.style.height=h+'px';
    floating.style.transform='translate('+x+'px,'+y+'px)';
    const armed=showTrashState(e);
    if(armed||outside||to>=0)swapPreview(armed||outside?from:to);
  });
  panel.addEventListener('pointerup',e=>{
    if(drag?.id!==e.pointerId)return;
    if(drag.active && trash.classList.contains('armed') && overTrash(e)){
      draft=drag.before;
      draft.splice(drag.from,1);
      grid();
      return;
    }
    const bounds=panel.getBoundingClientRect();
    if(drag.active && (e.clientX<bounds.left||e.clientX>bounds.right||e.clientY<bounds.top||e.clientY>bounds.bottom)){
      draft=drag.before;grid();return;
    }
    resetDrag();
  });
  for (const event of ['lostpointercapture','pointercancel']) panel.addEventListener(event,e=>{
    if(event==='lostpointercapture' && e.target!==panel)return;
    if(drag?.id!==e.pointerId)return;
    if(drag.active){draft=drag.before;grid();}
    else resetDrag();
  });
  function form(index) {
    trash.hidden=true;
    editing=index;
    const [name,code]=draft[index]||['',''];
    const modifiers = new Set(mac()?['Ctrl','Opt','Shift','Cmd']:['Ctrl','Alt','Shift','Win']);
    const selected=new Set(code?code.split('+'):[]);
    let fnActive=false;
    const input=document.createElement('input');
    input.placeholder='名称（可选）';input.maxLength=6;input.value=name;input.setAttribute('aria-label','快捷键名称');
    const preview=document.createElement('strong');
    preview.setAttribute('aria-live','polite');
    function binding(){
      const keys=[...selected];
      return [...keys.filter(k=>modifiers.has(k)),...keys.filter(k=>!modifiers.has(k))].join('+');
    }
    function save(){
      if(!selected.size)return;
      draft[index]=[input.value.trim(),binding()];
      grid();
      const added=slotButtons[index];
      if(added)panel.scrollTop=Math.max(0,added.offsetTop-panel.offsetTop+added.offsetHeight-panel.clientHeight);
    }
    const accept=button('确定',save,'save-action');
    const clear=button('清空',()=>{selected.clear();fnActive=false;update();},'kbd-combine');
    const move=button('移动',()=>{
      draft[index]=[input.value.trim(),binding()];
      grid();moving=index;
      slotButtons[index].setAttribute('aria-pressed','true');
      header('点按目标位置交换',grid,grid,'返回');
      panel.firstElementChild.disabled=true;
    },'move-action');
    toolbar.classList.add('shortcut-fields');
    toolbar.replaceChildren(button('取消',grid),input,preview);
    if(code)toolbar.append(move,button('移除',()=>{draft.splice(index,1);grid();},'remove-action'));
    toolbar.append(accept);
    dock.dataset.mode='pc';
    drawKeyboard(clear);
    const caps=[...panel.querySelectorAll('.keycap')];
    function codeOf(b){
      const key=b.dataset.code;
      if(!mac())return key;
      if(key==='Enter')return 'Return';
      return fnActive && fnKeys[key] || key;
    }
    function update(){
      const text=binding();
      preview.textContent=text||'点按键位组合';
      preview.title=text;
      accept.disabled=move.disabled=!selected.size;
      for(const b of caps){
        const key=b.dataset.code;
        if(mac()&&fnKeys[key]) b.textContent=fnActive?fnKeys[key]:key==='Backspace'?'Delete':key;
        const active=key==='Fn'?fnActive:selected.has(codeOf(b));
        b.dataset.state=active?'selected':'off';
        b.setAttribute('aria-pressed',String(active));
        b.setAttribute('aria-label',b.textContent);
        if(b.dataset.mod)b.title='点按选中或取消';
      }
    }
    function toggle(b){
      if(b.dataset.code==='Fn'){fnActive=!fnActive;update();return;}
      const key=codeOf(b);
      if(selected.has(key))selected.delete(key);
      else selected.add(key);
      update();
    }
    for(const b of caps){
      b.onpointerdown=e=>{if(e.button===0)toggle(b);};
      b.onclick=e=>{if(e.detail===0)toggle(b);};
    }
    update();
  }
  dock.addEventListener('keydown',event=>{
    if(!draft||event.key!=='Escape')return;
    event.stopPropagation();
    if(editing!==null||moving!==null)grid();else finish(false);
  });
  return {render,close,edit(){draft=slots.slice();grid();form(0);}, get active(){return !!draft;}};
}
