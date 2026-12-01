#pragma once

namespace planetcapture::ui {
inline constexpr char PreviewViewerHtml[] = R"HTML(<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>PlanetCapture 实时观测</title><style>
*{box-sizing:border-box}html,body{margin:0;width:100%;height:100%;background:#070c11;color:#dce7ef;font:14px system-ui,sans-serif}body{display:flex;flex-direction:column}header{display:flex;align-items:center;flex-wrap:wrap;gap:8px;padding:8px 12px;border-bottom:1px solid #29323b}header strong{color:#7ab8ff;letter-spacing:1px}header .subtitle{color:#93a4b4;flex:1}a,button{color:#a9d3ff}button,select{background:#172331;color:#dce7ef;border:1px solid #36495c;border-radius:5px;padding:6px 9px}button{cursor:pointer}button:focus-visible,select:focus-visible,input:focus-visible{outline:2px solid #77b5ff;outline-offset:2px}main{display:flex;flex:1;min-height:0;position:relative}.picture{flex:1;min-width:0;min-height:0;position:relative;overflow:hidden;background:black;touch-action:none;cursor:grab;outline:none}.picture.dragging{cursor:grabbing}.picture:fullscreen{width:100vw;height:100vh}.picture img{position:absolute;max-width:none;max-height:none;user-select:none;-webkit-user-drag:none}aside{width:300px;overflow:auto;padding:12px 14px;border-left:1px solid #29323b;background:#101820}h2{font-size:15px;margin:0 0 8px}h2:not(:first-child){margin-top:18px;padding-top:14px;border-top:1px solid #29323b}p{color:#93a4b4;line-height:1.6;margin:8px 0}label{display:flex;gap:8px;align-items:center;padding:5px 0;cursor:pointer}input{accent-color:#77b5ff}.setting{display:grid;grid-template-columns:1fr auto;margin:6px 0}.setting select,.setting input{grid-column:1/-1;width:100%;min-width:0}.setting output{color:#8dc8ff}.buttons{display:flex;flex-wrap:wrap;gap:8px;margin:10px 0}label:has(input:disabled){opacity:.4;cursor:default}aside[hidden]{display:none}body.embed header,body.embed aside{display:none}form{margin:0}noscript{color:#efc477}#zoomValue{min-width:48px;text-align:center;color:#bcd1e3;font-variant-numeric:tabular-nums}#streamStatus{font-size:12px;color:#93a4b4}@media(max-width:650px){header{gap:6px;padding:7px;font-size:12px}header .subtitle{display:none}header strong{flex:1}aside{width:min(86vw,300px);position:absolute;z-index:2;right:0;top:0;bottom:0;background:#101820f5}button{padding:6px 8px}}
.toneNumbers{display:flex;gap:6px;margin:6px 0}.toneNumbers label{display:flex;flex-direction:column;align-items:stretch;flex:1;min-width:0;font-size:12px}.toneNumbers input{width:100%;min-width:0;padding:5px;background:#172331;color:#dce7ef;border:1px solid #36495c;border-radius:4px}#webCurveCanvas{width:100%;height:190px;background:#09131c;border:1px solid #294052;touch-action:none;cursor:crosshair}
@media(max-width:900px),(max-height:600px) and (pointer:coarse){html,body{height:auto;min-height:100%}body{min-height:100dvh}main{flex:none;flex-direction:column;min-height:0}.picture{flex:none;width:100%;height:min(60svh,100vw);min-height:200px;max-height:560px}aside{position:static;inset:auto;width:100%;overflow:visible;border-left:0;border-top:1px solid #29323b;padding:14px;background:#101820}aside button,aside select,aside input{font-size:16px}button,select{min-height:40px}aside label{min-height:40px}body.embed{height:100dvh;min-height:0;overflow:hidden}body.embed main{flex:1;min-height:0}body.embed .picture{flex:1;height:100%;min-height:0;max-height:none}.picture:fullscreen{height:100dvh;min-height:0;max-height:none}}
</style><script src="/viewer.js" defer></script></head><body%1 data-allowed="%2" data-selected="%3" data-explicit="%4" data-resolution="%8" data-text="%9" data-stroke="%10" data-max-width="%11" data-max-height="%12" data-tone="%13"><header><strong>PLANETCAPTURE</strong><span class="subtitle">实时观测 · 只读展示</span><button id="zoomOut" type="button" aria-label="缩小">−</button><output id="zoomValue">100%</output><button id="zoomIn" type="button" aria-label="放大">＋</button><button id="fitView" type="button">适应</button><button id="nativeView" type="button">1:1</button><button id="fullscreen" type="button">全屏</button><a id="embedLink" href="/?embed=1">纯画面 / OBS</a><button id="toggleLayers" type="button" aria-controls="layersPanel" aria-expanded="true">画面设置</button>%5</header><main><section id="viewport" class="picture" tabindex="0" aria-label="实时画面，滚轮或双指缩放，拖动查看"><img id="preview" src='%6' draggable="false" alt="等待观测画面…"></section><aside id="layersPanel"><h2>画面与标注</h2><label class="setting" for="resolution">传输分辨率<select id="resolution"><option value="source">最高允许 / 原始分辨率</option><option value="640">最大 640 × 480</option><option value="1280">最大 1280 × 720</option><option value="1920">最大 1920 × 1080</option><option value="2560">最大 2560 × 1440</option><option value="3840">最大 3840 × 2160</option></select></label><div id="streamStatus" role="status">等待画面…</div><label class="setting" for="textScale">标注字号<output id="textValue" for="textScale">100%</output><input id="textScale" type="range" min="50" max="250" step="25" value="100"></label><label class="setting" for="strokeScale">标注线条粗细<output id="strokeValue" for="strokeScale">100%</output><input id="strokeScale" type="range" min="50" max="300" step="25" value="100"></label><button id="resetAppearance" type="button">恢复默认画面设置</button><p>滚轮 / 双指缩放，拖动查看；缩放百分比相对适应窗口。分辨率不超过观测端上限，不会放大小尺寸源图。</p><h2>网页 STF 与曲线</h2><p>在当前外显画面上独立调整，仅影响此访客；设备参数和录像保持原样。</p><label><input id="webStfEnabled" type="checkbox">启用网页 STF</label><div class="toneNumbers"><label>暗点<input id="webStfShadows" type="number" min="0" max="0.999" step="0.001"></label><label>中间调<input id="webStfMidtones" type="number" min="0.0001" max="0.9999" step="0.001"></label><label>亮点<input id="webStfHighlights" type="number" min="0.001" max="1" step="0.001"></label></div><button id="webAutoStf" type="button">自动 STF</button><label><input id="webCurvesEnabled" type="checkbox">启用曲线</label><label class="setting" for="webCurveChannel">曲线通道<select id="webCurveChannel"><option value="0">RGB 总通道</option><option value="1">红 R</option><option value="2">绿 G</option><option value="3">蓝 B</option></select></label><canvas id="webCurveCanvas" width="512" height="360" tabindex="0" aria-label="曲线编辑器，点击添加，拖动调整，Delete 删除选中点"></canvas><div class="toneNumbers"><label>输入<input id="webCurveInput" type="number" min="0" max="255" step="1"></label><label>输出<input id="webCurveOutput" type="number" min="0" max="255" step="1"></label></div><div class="buttons"><button id="webCurveS" type="button">S 形对比</button><button id="webCurveDelete" type="button">删除控制点</button><button id="webCurveReset" type="button">重置当前通道</button><button id="webToneReset" type="button">重置全部色调</button></div><p id="webToneStatus" role="status">点击添加控制点，右键或 Delete 删除中间点；参数保存在此浏览器并随分享链接传递。</p><h2>选择显示的标记</h2><p>只影响你正在看的画面，不会改变设备、主预览或其他访客。</p><div class="buttons"><button id="allLayers" type="button">全部显示</button><button id="noLayers" type="button">全部隐藏</button></div>%7<p>灰色项未开放外显；仅绘制观测端当前已启用的标注。画面设置和标记选择保存在此浏览器，也可通过网址分享。</p><noscript>启用 JavaScript 后可以调整画面；当前显示默认画面。</noscript></aside></main></body></html>)HTML";

inline constexpr char PreviewViewerScript[] = R"JS('use strict';
(() => {
  const body = document.body, image = document.getElementById('preview'), viewport = document.getElementById('viewport');
  const byId = id => document.getElementById(id), allowed = Number(body.dataset.allowed), all = 0xffffff;
  const checks = [...document.querySelectorAll('[data-layer]')], params = new URL(location.href).searchParams;
  const layerKey = 'planetcapture.viewer.layers.v1', viewKey = 'planetcapture.viewer.view.v1';
  let saved = {}; try { saved = JSON.parse(localStorage.getItem(viewKey) || '{}') || {}; } catch (_) {}
  const integer = (value, fallback, lo, hi) => { const n = Number(value); return value !== null && value !== '' && Number.isInteger(n) && n >= lo && n <= hi && n % 25 === 0 ? n : fallback; };
  const resolutions = ['source','640','1280','1920','2560','3840'];
  const storedOrQuery = (key, fallback) => params.has(key) ? params.get(key) : saved[key] ?? fallback;
  const blankTone = () => ({stfEnabled:false,stf:[0,.5,1],enabled:false,channels:Array.from({length:4},()=>[[0,0],[255,255]])});
  const validTone = t => t && typeof t.stfEnabled==='boolean' && typeof t.enabled==='boolean' &&
    Array.isArray(t.stf) && t.stf.length===3 && t.stf.every(Number.isFinite) && t.stf[0]>=0 && t.stf[2]<=1 && t.stf[2]-t.stf[0]>=.001 && t.stf[1]>=.0001 && t.stf[1]<=.9999 &&
    Array.isArray(t.channels) && t.channels.length===4 && t.channels.every(points => Array.isArray(points) && points.length>=2 && points.length<=16 && points[0][0]===0 && points.at(-1)[0]===255 && points.every((p,i)=>Array.isArray(p) && p.length===2 && p.every(v=>Number.isInteger(v)&&v>=0&&v<=255) && (!i || p[0]>points[i-1][0])));
  const decodeTone = value => JSON.parse(atob(value.replace(/-/g,'+').replace(/_/g,'/')));
  const encodeTone = t => btoa(JSON.stringify(t)).replace(/\+/g,'-').replace(/\//g,'_').replace(/=+$/,'');
  let tone=blankTone(); try { const candidate=params.has('tone')?decodeTone(params.get('tone')):saved.tone||decodeTone(body.dataset.tone); if(validTone(candidate))tone=candidate; } catch (_) {}
  const number = (value, fallback, lo, hi) => { const n = Number(value); return value !== null && value !== '' && Number.isFinite(n) ? Math.max(lo, Math.min(hi, n)) : fallback; };
  let selected = Number(body.dataset.selected), reconnect, streamQuery = '';
  let resolution = storedOrQuery('res', body.dataset.resolution); if (!resolutions.includes(resolution)) resolution = 'source';
  let text = integer(storedOrQuery('text', body.dataset.text), 100, 50, 250), stroke = integer(storedOrQuery('stroke', body.dataset.stroke), 100, 50, 300);
  let zoom = number(storedOrQuery('zoom', 1), 1, .05, 32), panX = number(storedOrQuery('panx', 0), 0, -.5, .5), panY = number(storedOrQuery('pany', 0), 0, -.5, .5);
  if (body.dataset.explicit !== '1') {
    try { const value = localStorage.getItem(layerKey); if (value !== null && /^[0-9a-f]{1,6}$/i.test(value)) selected = parseInt(value, 16); } catch (_) {}
  }
  const maxWidth = Number(body.dataset.maxWidth), maxHeight = Number(body.dataset.maxHeight);
  if (maxWidth > 0 && maxHeight > 0) byId('resolution').options[0].textContent = '最高允许（上限 ' + maxWidth + ' × ' + maxHeight + '）';
  const layout = () => {
    const fit = Math.min(viewport.clientWidth / (image.naturalWidth || 1), viewport.clientHeight / (image.naturalHeight || 1));
    return { fit, width: (image.naturalWidth || 1) * fit * zoom, height: (image.naturalHeight || 1) * fit * zoom };
  };
  const render = () => {
    if (!image.naturalWidth || !viewport.clientWidth || !viewport.clientHeight) return;
    const box = layout(), maxX = Math.max(0, (box.width - viewport.clientWidth) / 2), maxY = Math.max(0, (box.height - viewport.clientHeight) / 2);
    panX = Math.max(-maxX, Math.min(maxX, panX * box.width)) / box.width;
    panY = Math.max(-maxY, Math.min(maxY, panY * box.height)) / box.height;
    image.style.width = box.width + 'px'; image.style.height = box.height + 'px';
    image.style.left = (viewport.clientWidth - box.width) / 2 + panX * box.width + 'px';
    image.style.top = (viewport.clientHeight - box.height) / 2 + panY * box.height + 'px';
    byId('zoomValue').textContent = Math.round(zoom * 100) + '%';
    byId('streamStatus').textContent = '当前接收：' + image.naturalWidth + ' × ' + image.naturalHeight;
  };
  const viewQuery = () => '&zoom=' + zoom.toFixed(4) + '&panx=' + panX.toFixed(5) + '&pany=' + panY.toFixed(5);
  const remember = () => {
    try { localStorage.setItem(layerKey, selected.toString(16)); localStorage.setItem(viewKey, JSON.stringify({res:resolution,text,stroke,zoom,panx:panX,pany:panY,tone})); } catch (_) {}
    const query = 'layers=' + selected.toString(16) + '&res=' + resolution + '&text=' + text + '&stroke=' + stroke + '&tone=' + encodeTone(tone);
    byId('embedLink').href = '/?embed=1&' + query + viewQuery();
    const url = new URL(location.href);
    for (const [key, value] of new URLSearchParams(query + viewQuery())) url.searchParams.set(key, value);
    try { history.replaceState(null, '', url); } catch (_) {}
  };
  const update = save => {
    selected = (selected & all) >>> 0;
    for (const check of checks) check.checked = Boolean(selected & allowed & Number(check.dataset.layer));
    byId('resolution').value = resolution; byId('textScale').value = text; byId('strokeScale').value = stroke;
    byId('textValue').textContent = text + '%'; byId('strokeValue').textContent = stroke + '%';
    const query = 'layers=' + selected.toString(16) + '&res=' + resolution + '&text=' + text + '&stroke=' + stroke + '&tone=' + encodeTone(tone);
    if (query !== streamQuery) { streamQuery = query; clearTimeout(reconnect); image.src = '/stream.mjpg?' + query; }
    byId('embedLink').href = '/?embed=1&' + query + viewQuery();
    render(); if (save) remember();
  };
  const setZoom = (value, x = viewport.clientWidth / 2, y = viewport.clientHeight / 2) => {
    const old = layout(), next = Math.max(.05, Math.min(32, value)), ratio = next / zoom;
    panX = (x - viewport.clientWidth / 2 - (x - viewport.clientWidth / 2 - panX * old.width) * ratio) / (old.width * ratio);
    panY = (y - viewport.clientHeight / 2 - (y - viewport.clientHeight / 2 - panY * old.height) * ratio) / (old.height * ratio);
    zoom = next; render(); remember();
  };
  const curveCanvas=byId('webCurveCanvas'), curveContext=curveCanvas.getContext('2d');
  let curveChannel=0, curveSelected=0, curveDragging=false, toneTimer;
  const curveValue=(points,x)=>{
    const n=points.length,d=[],m=[];
    for(let i=0;i<n-1;i++)d[i]=(points[i+1][1]-points[i][1])/(points[i+1][0]-points[i][0]);
    m[0]=d[0];m[n-1]=d[n-2];
    for(let i=1;i<n-1;i++){const a=points[i][0]-points[i-1][0],b=points[i+1][0]-points[i][0];m[i]=d[i-1]*d[i]<=0?0:3*(a+b)/((a+2*b)/d[i-1]+(2*a+b)/d[i]);}
    let i=0;while(i<n-2&&x>points[i+1][0])i++;const h=points[i+1][0]-points[i][0],t=Math.max(0,Math.min(1,(x-points[i][0])/h));
    return Math.max(0,Math.min(255,(2*t*t*t-3*t*t+1)*points[i][1]+(t*t*t-2*t*t+t)*h*m[i]+(-2*t*t*t+3*t*t)*points[i+1][1]+(t*t*t-t*t)*h*m[i+1]));
  };
  const drawTone=()=>{
    byId('webStfEnabled').checked=tone.stfEnabled;byId('webCurvesEnabled').checked=tone.enabled;
    for(const [i,id] of ['webStfShadows','webStfMidtones','webStfHighlights'].entries())byId(id).value=Number(tone.stf[i].toFixed(4));
    const points=tone.channels[curveChannel],point=points[curveSelected]||points[0];
    byId('webCurveInput').value=point[0];byId('webCurveOutput').value=point[1];byId('webCurveInput').disabled=curveSelected===0||curveSelected===points.length-1;
    byId('webCurveDelete').disabled=curveSelected===0||curveSelected===points.length-1;
    const c=curveContext,w=curveCanvas.width,h=curveCanvas.height,left=28,top=18,pw=w-46,ph=h-48;
    c.fillStyle='#09131c';c.fillRect(0,0,w,h);c.strokeStyle='#294052';c.lineWidth=1;
    for(let i=0;i<=4;i++){c.beginPath();c.moveTo(left+i/4*pw,top);c.lineTo(left+i/4*pw,top+ph);c.moveTo(left,top+i/4*ph);c.lineTo(left+pw,top+i/4*ph);c.stroke();}
    c.strokeStyle='#536878';c.beginPath();c.moveTo(left,top+ph);c.lineTo(left+pw,top);c.stroke();
    const colors=['#dce7ef','#ff7979','#6ce09a','#73baff'];c.strokeStyle=colors[curveChannel];c.lineWidth=3;c.beginPath();
    for(let x=0;x<256;x++){const px=left+x/255*pw,py=top+ph-curveValue(points,x)/255*ph;if(!x)c.moveTo(px,py);else c.lineTo(px,py);}c.stroke();
    points.forEach((p,i)=>{c.fillStyle=i===curveSelected?'#ffca62':colors[curveChannel];c.beginPath();c.arc(left+p[0]/255*pw,top+ph-p[1]/255*ph,6,0,Math.PI*2);c.fill();});
    c.fillStyle='#93a4b4';c.font='18px sans-serif';c.fillText('0',left, h-6);c.fillText('输入 → 255',w-122,h-6);
  };
  const commitTone=(now=false)=>{drawTone();clearTimeout(toneTimer);if(now)update(true);else toneTimer=setTimeout(()=>update(true),180);};
  const editCurve=(x,y)=>{
    const points=tone.channels[curveChannel],i=curveSelected;
    x=Math.round(Math.max(0,Math.min(255,x)));y=Math.round(Math.max(0,Math.min(255,y)));
    if(i===0)x=0;else if(i===points.length-1)x=255;else x=Math.max(points[i-1][0]+1,Math.min(points[i+1][0]-1,x));
    points[i]=[x,y];tone.enabled=true;commitTone();
  };
  const removeCurvePoint=()=>{const points=tone.channels[curveChannel];if(curveSelected>0&&curveSelected<points.length-1){points.splice(curveSelected,1);curveSelected=Math.min(curveSelected,points.length-1);commitTone(true);}};
  const canvasPosition=e=>{const r=curveCanvas.getBoundingClientRect();return {x:(e.clientX-r.left)*curveCanvas.width/r.width,y:(e.clientY-r.top)*curveCanvas.height/r.height};};
  curveCanvas.addEventListener('pointerdown',e=>{
    if(e.button!==0)return;const p=canvasPosition(e),pw=curveCanvas.width-46,ph=curveCanvas.height-48;
    if(p.x<28||p.x>28+pw||p.y<18||p.y>18+ph)return;
    const points=tone.channels[curveChannel];let nearest=-1,distance=18;
    points.forEach((v,i)=>{const d=Math.hypot(28+v[0]/255*pw-p.x,18+ph-v[1]/255*ph-p.y);if(d<distance){nearest=i;distance=d;}});
    const x=Math.round((p.x-28)/pw*255),y=Math.round((18+ph-p.y)/ph*255);
    if(nearest<0){nearest=points.findIndex(v=>v[0]===x);if(nearest<0){if(points.length>=16)return;nearest=points.findIndex(v=>v[0]>x);points.splice(nearest,0,[x,y]);}}
    curveSelected=nearest;curveDragging=true;curveCanvas.focus();curveCanvas.setPointerCapture(e.pointerId);editCurve(x,y);
  });
  curveCanvas.addEventListener('pointermove',e=>{if(!curveDragging)return;const p=canvasPosition(e);editCurve((p.x-28)/(curveCanvas.width-46)*255,(curveCanvas.height-30-p.y)/(curveCanvas.height-48)*255);});
  for(const event of ['pointerup','pointercancel','lostpointercapture'])curveCanvas.addEventListener(event,()=>{if(curveDragging){curveDragging=false;commitTone(true);}});
  curveCanvas.addEventListener('contextmenu',e=>{e.preventDefault();removeCurvePoint();});
  curveCanvas.addEventListener('keydown',e=>{if(e.key==='Delete'||e.key==='Backspace'){e.preventDefault();removeCurvePoint();}});
  byId('webCurveChannel').addEventListener('change',e=>{curveChannel=Number(e.target.value);curveSelected=0;drawTone();});
  byId('webCurveInput').addEventListener('change',e=>editCurve(Number(e.target.value),Number(byId('webCurveOutput').value)));
  byId('webCurveOutput').addEventListener('change',e=>editCurve(Number(byId('webCurveInput').value),Number(e.target.value)));
  byId('webCurveDelete').addEventListener('click',removeCurvePoint);
  byId('webCurvesEnabled').addEventListener('change',e=>{tone.enabled=e.target.checked;commitTone(true);});
  byId('webStfEnabled').addEventListener('change',e=>{tone.stfEnabled=e.target.checked;commitTone(true);});
  for(const id of ['webStfShadows','webStfMidtones','webStfHighlights'])byId(id).addEventListener('change',()=>{
    const next={...tone,stf:['webStfShadows','webStfMidtones','webStfHighlights'].map(id=>Number(byId(id).value)),stfEnabled:true};
    if(validTone(next)){tone=next;byId('webToneStatus').textContent='色调设置已保存。';commitTone(true);}else{byId('webToneStatus').textContent='STF 暗点必须小于亮点；中间调须在 0 与 1 之间。';}
  });
  byId('webCurveS').addEventListener('click',()=>{tone.channels[curveChannel]=[[0,0],[64,44],[192,212],[255,255]];curveSelected=1;tone.enabled=true;commitTone(true);});
  byId('webCurveReset').addEventListener('click',()=>{tone.channels[curveChannel]=[[0,0],[255,255]];curveSelected=0;commitTone(true);});
  byId('webToneReset').addEventListener('click',()=>{tone=blankTone();curveSelected=0;commitTone(true);});
)JS" R"JS(  byId('webAutoStf').addEventListener('click',async e=>{
    e.currentTarget.disabled=true;byId('webToneStatus').textContent='正在从当前外显源图计算 STF…';
    try{
      const response=await fetch('/frame.jpg?layers=0&res=640&text=100&stroke=100&tone='+encodeTone(blankTone()),{cache:'no-store',signal:AbortSignal.timeout(8000)});
      if(!response.ok)throw new Error('当前无可用预览帧');const bitmap=await createImageBitmap(await response.blob());
      const sample=document.createElement('canvas'),scale=Math.min(256/bitmap.width,256/bitmap.height);sample.width=Math.max(1,Math.round(bitmap.width*scale));sample.height=Math.max(1,Math.round(bitmap.height*scale));const ctx=sample.getContext('2d',{willReadFrequently:true});ctx.drawImage(bitmap,0,0,sample.width,sample.height);bitmap.close();
      const pixels=ctx.getImageData(0,0,sample.width,sample.height).data,hist=Array(256).fill(0);for(let i=0;i<pixels.length;i+=4)hist[Math.round(.2126*pixels[i]+.7152*pixels[i+1]+.0722*pixels[i+2])]++;
      const percentile=f=>{let n=0;for(let i=0;i<256;i++){n+=hist[i];if(n>=pixels.length/4*f)return i;}return 255;};
      const s=percentile(.001)/255,h=percentile(.999)/255;if(h-s<.01)throw new Error('画面动态范围太小，请手动调整');
      const x=Math.max(.001,Math.min(.999,(percentile(.5)/255-s)/(h-s))),target=.25,m=(target*x-x)/(2*target*x-target-x);
      tone.stf=[s,Math.max(.0001,Math.min(.9999,m)),h];tone.stfEnabled=true;commitTone(true);byId('webToneStatus').textContent='已根据当前源图估计 STF；可继续手动微调。';
    }catch(error){byId('webToneStatus').textContent='自动 STF 失败：'+error.message;}finally{byId('webAutoStf').disabled=false;}
  });
  drawTone();
  byId('zoomIn').addEventListener('click', () => setZoom(zoom * 1.25));
  byId('zoomOut').addEventListener('click', () => setZoom(zoom / 1.25));
  byId('fitView').addEventListener('click', () => { zoom = 1; panX = panY = 0; render(); remember(); });
  byId('nativeView').addEventListener('click', () => { if (image.naturalWidth) setZoom(1 / layout().fit); });
  byId('fullscreen').addEventListener('click', () => { if (document.fullscreenElement) document.exitFullscreen?.().catch(() => {}); else viewport.requestFullscreen?.().catch(() => {}); });
  byId('resolution').addEventListener('change', event => { resolution = event.target.value; update(true); });
  for (const [control, output, name] of [['textScale','textValue','text'],['strokeScale','strokeValue','stroke']]) {
    byId(control).addEventListener('input', event => { byId(output).textContent = event.target.value + '%'; });
    byId(control).addEventListener('change', event => { if (name === 'text') text = Number(event.target.value); else stroke = Number(event.target.value); update(true); });
  }
  byId('resetAppearance').addEventListener('click', () => { resolution = 'source'; text = stroke = 100; zoom = 1; panX = panY = 0; update(true); });
  for (const check of checks) check.addEventListener('change', () => { const bit = Number(check.dataset.layer); selected = check.checked ? selected | bit : selected & ~bit; update(true); });
  byId('allLayers').addEventListener('click', () => { selected = all; update(true); });
  byId('noLayers').addEventListener('click', () => { selected = 0; update(true); });
  byId('toggleLayers').addEventListener('click', event => { const panel = byId('layersPanel'); panel.hidden = !panel.hidden; event.currentTarget.setAttribute('aria-expanded', String(!panel.hidden)); render(); });
  viewport.addEventListener('wheel', event => { event.preventDefault(); const rect = viewport.getBoundingClientRect(); setZoom(zoom * Math.pow(1.0015, -Math.max(-500, Math.min(500, event.deltaY))), event.clientX - rect.left, event.clientY - rect.top); }, {passive:false});
  viewport.addEventListener('dblclick', () => { zoom = 1; panX = panY = 0; render(); remember(); });
  const pointers = new Map(); let gesture;
  const startGesture = () => {
    const points = [...pointers.values()], box = layout();
    gesture = points.length >= 2 ? {distance:Math.hypot(points[0].x-points[1].x,points[0].y-points[1].y),zoom}
      : points.length ? {x:points[0].x,y:points[0].y,panX:panX*box.width,panY:panY*box.height} : null;
    viewport.classList.toggle('dragging', points.length > 0);
  };
  viewport.addEventListener('pointerdown', event => { if (event.button !== 0) return; viewport.setPointerCapture(event.pointerId); pointers.set(event.pointerId,{x:event.clientX,y:event.clientY}); startGesture(); });
  viewport.addEventListener('pointermove', event => {
    if (!pointers.has(event.pointerId) || !gesture) return;
    pointers.set(event.pointerId,{x:event.clientX,y:event.clientY}); const points = [...pointers.values()];
    if (points.length >= 2 && gesture.distance > 0) {
      const rect = viewport.getBoundingClientRect(); setZoom(gesture.zoom * Math.hypot(points[0].x-points[1].x,points[0].y-points[1].y)/gesture.distance,(points[0].x+points[1].x)/2-rect.left,(points[0].y+points[1].y)/2-rect.top);
    } else if (points.length === 1 && gesture.x !== undefined) {
      const box = layout(); panX = (gesture.panX + event.clientX - gesture.x) / box.width; panY = (gesture.panY + event.clientY - gesture.y) / box.height; render();
    }
  });
  for (const eventName of ['pointerup','pointercancel','lostpointercapture']) viewport.addEventListener(eventName, event => { if (pointers.delete(event.pointerId)) { startGesture(); remember(); } });
  new ResizeObserver(render).observe(viewport); image.addEventListener('load', render); document.addEventListener('fullscreenchange', render);
  image.addEventListener('error', () => { clearTimeout(reconnect); reconnect = setTimeout(() => { streamQuery = ''; update(false); }, 3000); });
  update(false);
})();
)JS";
} // namespace planetcapture::ui
