// Executes the shipped viewer handlers with a small DOM/event harness.
// This verifies script behavior; it is not a browser rendering test.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const header = fs.readFileSync(path.join(__dirname, '../ui/preview_viewer_assets.hpp'), 'utf8');
const source = header.slice(header.indexOf('PreviewViewerScript[]')).match(/R"JS\(([\s\S]*?)\)JS";/)[1].replace(/\)JS" R"JS\(/g, '');
new vm.Script(source);
const neutral = () => ({stfEnabled:false,stf:[0,.5,1],enabled:false,channels:Array.from({length:4},()=>[[0,0],[255,255]])});
const context2d = {fillRect(){},beginPath(){},moveTo(){},lineTo(){},stroke(){},arc(){},fill(){},fillText(){},drawImage(){},getImageData(){
  const data=new Uint8ClampedArray(1024*4); for(let i=0;i<1024;i++) {const v=12+i%100;data.set([v,v,v,255],i*4);}return {data};
}};
class Element {
  constructor(id) {this.id=id;this.handlers={};this.style={};this.dataset={};this.classList={toggle(){}};this.options=[{}];this.width=512;this.height=360;this.clientWidth=800;this.clientHeight=600;this.naturalWidth=800;this.naturalHeight=600;this.checked=false;}
  addEventListener(name,callback){(this.handlers[name]??=[]).push(callback);}
  async fire(name,values={}){for(const callback of this.handlers[name]||[])await callback({button:0,pointerId:1,preventDefault(){},currentTarget:this,target:this,...values});}
  getContext(){return context2d;}
  getBoundingClientRect(){return {left:0,top:0,width:512,height:360};}
  setPointerCapture(){} focus(){} setAttribute(){}
}
function fixture(storage=new Map(),url='http://127.0.0.1:9999/') {
  const elements=new Map(),timers=new Map();let timerId=0;
  const get=id=>{if(!elements.has(id))elements.set(id,new Element(id));return elements.get(id);};
  const body=new Element('body');body.dataset={allowed:'16777215',selected:'16777215',explicit:'0',resolution:'source',text:'100',stroke:'100',maxWidth:'0',maxHeight:'0',tone:Buffer.from(JSON.stringify(neutral())).toString('base64url')};
  const sandbox={document:{body,getElementById:get,querySelectorAll:()=>[],addEventListener(){},createElement:()=>new Element('sample')},location:{href:url},history:{replaceState(_a,_b,url){sandbox.location.href=url.toString();}},localStorage:{getItem:key=>storage.get(key)??null,setItem:(key,value)=>storage.set(key,value)},URL,URLSearchParams,AbortSignal,Uint8ClampedArray,ResizeObserver:class{observe(){}},atob:v=>Buffer.from(v,'base64').toString('binary'),btoa:v=>Buffer.from(v,'binary').toString('base64'),setTimeout:callback=>{const id=++timerId;timers.set(id,callback);return id;},clearTimeout:id=>timers.delete(id),fetch:async url=>{assert.match(url,/layers=0/);return {ok:true,blob:async()=>({})};},createImageBitmap:async()=>({width:800,height:600,close(){}})};
  vm.createContext(sandbox);vm.runInContext(source,sandbox);
  return {get,storage,sandbox,flush(){for(const [id,callback] of timers){timers.delete(id);callback();}},tone(){return JSON.parse(Buffer.from(new URL(get('preview').src,'http://localhost').searchParams.get('tone'),'base64url').toString());}};
}
(async()=>{
  const first=fixture();assert.deepEqual(first.tone(),neutral());
  first.get('webStfMidtones').value='.2';await first.get('webStfMidtones').fire('change');assert.equal(first.tone().stfEnabled,true);assert.equal(first.tone().stf[1],.2);
  const previous=first.get('preview').src;first.get('webStfShadows').value='.9';first.get('webStfHighlights').value='.1';await first.get('webStfShadows').fire('change');assert.equal(first.get('preview').src,previous);assert.match(first.get('webToneStatus').textContent,/暗点/);
  await first.get('webToneReset').fire('click');assert.deepEqual(first.tone(),neutral());
  first.get('webCurveChannel').value='1';await first.get('webCurveChannel').fire('change');await first.get('webCurveS').fire('click');assert.equal(first.tone().channels[1].length,4);assert.equal(first.tone().channels[0].length,2);
  first.get('webCurveOutput').value='78';await first.get('webCurveOutput').fire('change');first.flush();assert.equal(first.tone().channels[1][1][1],78);
  await first.get('webCurveDelete').fire('click');assert.equal(first.tone().channels[1].length,3);
  await first.get('webCurveReset').fire('click');assert.equal(first.tone().channels[1].length,2);
  await first.get('webCurveCanvas').fire('pointerdown',{clientX:260,clientY:160});await first.get('webCurveCanvas').fire('pointermove',{clientX:280,clientY:150});await first.get('webCurveCanvas').fire('pointerup');assert.equal(first.tone().channels[1].length,3);
  assert.deepEqual(fixture(first.storage).tone(),first.tone());assert.deepEqual(fixture(new Map(),first.sandbox.location.href).tone(),first.tone());assert.deepEqual(fixture().tone(),neutral());
  await first.get('webAutoStf').fire('click');assert.equal(first.tone().stfEnabled,true);assert.ok(first.tone().stf[2]>first.tone().stf[0]);assert.match(first.get('webToneStatus').textContent,/估计 STF/);
  first.get('webCurvesEnabled').checked=false;await first.get('webCurvesEnabled').fire('change');assert.equal(first.tone().enabled,false);
  await first.get('webToneReset').fire('click');assert.deepEqual(first.tone(),neutral());
  console.log('PASS shipped viewer syntax, STF controls and invalid bounds, curve channels/points/drag/reset, persistence/share links, visitor isolation and automatic STF');
})().catch(error=>{console.error(error);process.exitCode=1;});
