(() => {
const picker = document.createElement('dialog');
picker.className = 'save-preview';
picker.setAttribute('aria-label','保存日志 · 系统界面示意');
document.body.append(picker);
const os = new URLSearchParams(location.search).get('platform');
const mobile = !!document.querySelector('.more-card');
const platform = mobile ? (os === 'ios' ? 'ios' : 'android') : (os === 'macos' ? 'macos' : 'windows');
picker.dataset.os = platform;
const icons = {"arrow-left": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <path d=\"m12 19-7-7 7-7\" />\n  <path d=\"M19 12H5\" />\n</svg>", "arrow-right": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <path d=\"M5 12h14\" />\n  <path d=\"m12 5 7 7-7 7\" />\n</svg>", "chevron-right": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <path d=\"m9 18 6-6-6-6\" />\n</svg>", "ellipsis": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <circle cx=\"12\" cy=\"12\" r=\"1\" />\n  <circle cx=\"19\" cy=\"12\" r=\"1\" />\n  <circle cx=\"5\" cy=\"12\" r=\"1\" />\n</svg>", "file-down": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <path d=\"M6 22a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h8a2.4 2.4 0 0 1 1.704.706l3.588 3.588A2.4 2.4 0 0 1 20 8v12a2 2 0 0 1-2 2z\" />\n  <path d=\"M14 2v5a1 1 0 0 0 1 1h5\" />\n  <path d=\"M12 18v-6\" />\n  <path d=\"m9 15 3 3 3-3\" />\n</svg>", "file-text": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <path d=\"M6 22a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h8a2.4 2.4 0 0 1 1.704.706l3.588 3.588A2.4 2.4 0 0 1 20 8v12a2 2 0 0 1-2 2z\" />\n  <path d=\"M14 2v5a1 1 0 0 0 1 1h5\" />\n  <path d=\"M10 9H8\" />\n  <path d=\"M16 13H8\" />\n  <path d=\"M16 17H8\" />\n</svg>", "download": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <path d=\"M12 15V3\" />\n  <path d=\"M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4\" />\n  <path d=\"m7 10 5 5 5-5\" />\n</svg>", "search": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <path d=\"m21 21-4.34-4.34\" />\n  <circle cx=\"11\" cy=\"11\" r=\"8\" />\n</svg>", "folder": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <path d=\"M20 20a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.9a2 2 0 0 1-1.69-.9L9.6 3.9A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13a2 2 0 0 0 2 2Z\" />\n</svg>", "monitor": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <rect width=\"20\" height=\"14\" x=\"2\" y=\"3\" rx=\"2\" />\n  <line x1=\"8\" x2=\"16\" y1=\"21\" y2=\"21\" />\n  <line x1=\"12\" x2=\"12\" y1=\"17\" y2=\"21\" />\n</svg>", "x": "<svg\n  xmlns=\"http://www.w3.org/2000/svg\"\n  width=\"24\"\n  height=\"24\"\n  viewBox=\"0 0 24 24\"\n  fill=\"none\"\n  stroke=\"currentColor\"\n  stroke-width=\"2\"\n  stroke-linecap=\"round\"\n  stroke-linejoin=\"round\"\n>\n  <path d=\"M18 6 6 18\" />\n  <path d=\"m6 6 12 12\" />\n</svg>"};
const icon = name => icons[name];
const folder = (name, mark='folder') => '<span class="sp-folder">'+icon(mark)+name+'</span>';
const filename = '<input aria-label="文件名" required maxlength="150" autocomplete="off">';
const cancel = '<button type="button" data-cancel>取消</button>';
const save = '<button class="sp-save" type="submit">保存</button>';
const places = '<select aria-label="位置"><option>下载</option><option>文稿</option><option>桌面</option></select>';
const panels = {
  windows: '<header>'+icon('file-down')+'另存为<button type="button" data-cancel aria-label="关闭">'+icon('x')+'</button></header>'+
    '<div class="sp-path">'+icon('arrow-left')+icon('arrow-right')+'<div>'+icon('download')+' 此电脑　〉　下载</div><span>搜索下载　 '+icon('search')+'</span></div>'+
    '<div class="sp-tools">组织 ﹀　　新建文件夹</div><main><aside>'+folder('桌面','monitor')+folder('下载','download')+folder('文档','file-text')+'</aside>'+
    '<section><div class="sp-cols">名称<span>修改日期</span><span>类型</span></div>'+folder('Aurora')+folder('图片')+'</section></main>'+
    '<footer><label>文件名(N)'+filename+'</label><label>保存类型(T)<select><option>文本文档 (*.txt)</option></select></label><div>'+save+cancel+'</div></footer>',
  macos: '<section><label>存储为：'+filename+'</label><label>标签：<input aria-label="标签"></label><label>位置：'+places+'</label></section><footer>'+cancel+save+'</footer>',
  android: '<header><button type="button" data-cancel aria-label="返回">'+icon('arrow-left')+'</button>下载'+icon('ellipsis')+'</header>'+
    '<div class="sp-tools">内部存储空间　›　下载</div><section><strong>下载中的文件</strong>'+folder('Aurora')+folder('图片')+'</section><footer>'+icon('file-text')+filename+save+'</footer>',
  ios: '<header>'+cancel+'<strong>下载项</strong>'+save+'</header><div class="sp-tools">'+icon('chevron-right')+' iCloud 云盘'+icon('ellipsis')+'</div>'+
    '<section>'+folder('Aurora')+folder('图片')+'</section><footer>'+icon('file-text')+filename+'</footer>'
};
picker.innerHTML = '<form>'+panels[platform]+'</form>';
const input = picker.querySelector('input');
picker.querySelectorAll('[data-cancel]').forEach(b=>b.onclick=()=>picker.close());
window.openExportPreview = function(){
  const now=new Date();
  const pad=n=>String(n).padStart(2,'0');
  input.value='Aurora-'+now.getFullYear()+pad(now.getMonth()+1)+pad(now.getDate())+'-'+pad(now.getHours())+pad(now.getMinutes())+pad(now.getSeconds())+'.txt';
  picker.showModal();
  input.focus();
  input.setSelectionRange(0,input.value.length-4);
}
picker.querySelector('form').onsubmit=e=>{
  e.preventDefault();
  const name=input.value.trim();
  if(!name)return;
  const sample = {windows:'Windows 11 / x64',macos:'macOS / arm64',android:'Android / arm64',ios:'iOS / arm64'};
  const file = new Blob(['Aurora · 设计原型示例日志\n导出时间：'+new Date().toISOString()+'\n版本：0.8.0\n设备：示例设备\n系统 / 架构：'+sample[platform]+'\n\n[INFO] app.start\n'],{type:'text/plain;charset=utf-8'});
  const link=document.createElement('a');
  link.href=URL.createObjectURL(file);
  link.download=/\.txt$/i.test(name)?name:name+'.txt';
  link.click();
  picker.close();
  setTimeout(()=>URL.revokeObjectURL(link.href),1000);
};

})();
