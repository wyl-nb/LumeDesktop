import test from "node:test";
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {createBridge, validHostMessage} from "../bridge.js";
import {initialState, reduce} from "../state.js";
import {library, search, wallpaperDetail} from "../pages.js";
import * as model from "../wallpapers.js";

const localUrl = "https://lume-wallpaper.local/library-1.mp4";
test("buffering video keeps the poster and can start after the image timeout",async()=>{
  const {video,visible}=previewFixture();video.dataset={};let finish;
  video.play=()=>new Promise(resolve=>{finish=resolve;});
  const changes=[],errors=[];
  const controller=model.createWallpaperPreviewController({getVideo:()=>video,timeoutMs:15,
    onChange:v=>changes.push(v),onError:v=>errors.push(v)});
  const pending=controller.play(local(),visible);
  assert.equal(controller.playing,false);assert.equal(video.dataset.ready,undefined);
  await new Promise(resolve=>setTimeout(resolve,40));
  assert.equal(controller.playing,false);assert.equal(video.src,localUrl);assert.equal(errors.length,0);
  assert.ok(!changes.includes(true));finish();
  assert.equal(await pending,true);assert.equal(video.dataset.ready,"true");
  controller.dispose();assert.equal(video.dataset.ready,undefined);
});
test("leaving a hung preview settles immediately and ignores late play",async()=>{
  const {video,visible}=previewFixture();let finish;video.play=()=>new Promise(resolve=>{finish=resolve;});
  const changes=[];const controller=model.createWallpaperPreviewController({getVideo:()=>video,onChange:v=>changes.push(v)});
  const pending=controller.play(local(),visible);controller.stop();assert.equal(await pending,false);
  finish();await Promise.resolve();assert.equal(controller.playing,false);assert.ok(!changes.includes(true));
});
const local = (fields = {}) => ({
  id:"library-1",title:"My video",kind:"video",width:1920,height:1080,url:localUrl,bytes:1024,missing:false,...fields,
});
const display = (fields = {}) => ({
  id:"18446744073709551615",name:"主显示器",width:1920,height:1080,primary:true,wallpaperId:"",
  state:"stopped",autoPaused:false,fit:"cover",volume:0,error:"",...fields,
});
const message = (fields = {}) => ({
  version:1,type:"wallpaper-state",revision:0,status:"idle",error:"",loadStatus:"fresh",playerAvailable:true,
  library:[local()],displays:[display()],pauseFullscreen:false,...fields,
});
const ready = fields => reduce(initialState(),{type:"host",message:message(fields)});
test("sidebar artwork is absolute centered cover and small metadata wraps without horizontal scrolling", async () => {
  const css=await readFile(new URL("../app.css",import.meta.url),"utf8");
  assert.match(css,/\.wallpaper-info-thumbnail img\s*\{[^}]*position:\s*absolute[^}]*inset:\s*0[^}]*width:\s*100%[^}]*height:\s*100%[^}]*object-fit:\s*cover[^}]*object-position:\s*center/s);
  assert.match(css,/\.wallpaper-info-meta\s*\{[^}]*flex-wrap:\s*wrap/s);
  assert.doesNotMatch(css,/\.wallpaper-info-meta\s*\{[^}]*overflow-x:\s*auto/s);
  assert.match(css,/\.wallpaper-info-meta strong\s*\{[^}]*font-size:\s*11px/s);
});

test("wallpaper and desktop beauty scroll containers use the original per-surface scrollbars", async () => {
  const css=await readFile(new URL("../app.css",import.meta.url),"utf8");
  assert.match(css,/:where\([^)]*\.CardGrid[^)]*\)\s*\{[^}]*scrollbar-width:\s*thin[^}]*scrollbar-color:\s*rgba\(96,\s*108,\s*124,\s*0\.72\)\s+rgba\(8,\s*10,\s*14,\s*0\.55\)/s);
  assert.match(css,/:where\([^)]*\.CardGrid[^)]*\)::?-webkit-scrollbar\s*\{[^}]*width:\s*10px[^}]*height:\s*10px/s);
  assert.match(css,/:where\([^)]*\.CardGrid[^)]*\)::?-webkit-scrollbar-track\s*\{[^}]*background:\s*rgba\(8,\s*10,\s*14,\s*0\.55\)/s);
  assert.match(css,/:where\([^)]*\.CardGrid[^)]*\)::?-webkit-scrollbar-thumb\s*\{[^}]*min-height:\s*36px[^}]*border:\s*2px\s+solid\s+rgba\(8,\s*10,\s*14,\s*0\.55\)[^}]*background:\s*rgba\(96,\s*108,\s*124,\s*0\.72\)/s);
  assert.match(css,/:is\([^)]*\.wallpaper-grid[^)]*\)\s*\{[^}]*scrollbar-width:\s*thin[^}]*scrollbar-color:\s*rgba\(255,\s*255,\s*255,\s*0\.14\)\s+transparent/s);
  assert.match(css,/:is\([^)]*\.wallpaper-grid[^)]*\)::-webkit-scrollbar\s*\{[^}]*width:\s*4px/s);
  assert.match(css,/:is\([^)]*\.wallpaper-grid[^)]*\)::-webkit-scrollbar-thumb\s*\{[^}]*background:\s*rgba\(255,\s*255,\s*255,\s*0\.14\)/s);
  assert.match(css,/:where\([^)]*\.CardGrid[^)]*\)/s);
});

test("wallpaper commands are structured objects with only the defined action fields", () => {
  const sent=[],bridge=createBridge({postMessage:value=>sent.push(value)});
  assert.equal(typeof bridge.wallpaper,"function");
  const commands=[
    ["snapshot"],["import"],["stopAll"],["cancel"],
    ["remove",{id:"library-1"}],["apply",{id:"library-1",display:"18446744073709551615"}],
    ["pause",{display:"1"}],["resume",{display:"1"}],["stop",{display:"1"}],
    ["fit",{display:"1",value:"cover"}],["fit",{display:"1",value:"contain"}],
    ["volume",{display:"1",value:0}],["volume",{display:"1",value:100}],
    ["pauseFullscreen",{value:false}],["pauseFullscreen",{value:true}],["preview",{id:"library-1"}],["endPreview"],
    ["applyAll",{id:"library-1"}],
  ];
  for(const args of commands) assert.equal(bridge.wallpaper(...args),true,JSON.stringify(args));
  assert.deepEqual(sent,commands.map(([action,fields={}])=>({version:1,scope:"wallpaper",action,...fields})));
});

test("wallpaper commands reject paths, URLs, extra fields and non-uint64 display identities", () => {
  let sends=0;const bridge=createBridge({postMessage(){sends++;}});
  assert.equal(typeof bridge.wallpaper,"function");
  const invalid=[
    ["preview",{id:"../outside"}],["remove",{id:"x".repeat(97)}],["preview",{id:""}],
    ["preview",{id:"x",url:localUrl}],["import",{path:"C:\\private.mp4"}],
    ["apply",{id:"x",display:1}],["apply",{id:"x",display:"18446744073709551616"}],
    ["apply",{id:"x",display:"01"}],["apply",{id:"x",display:"0"}],["apply",{id:"x",display:"-1"}],
    ["pause",{display:"1",args:"--script=x"}],["cancel",{id:"x"}],
    ["fit",{display:"1",value:"stretch"}],["volume",{display:"1",value:0.5}],
    ["volume",{display:"1",value:-1}],["volume",{display:"1",value:101}],
    ["pauseFullscreen",{value:1}],["preview",{id:"../media"}],["endPreview",{id:"x"}],
    ["applyAll",{id:"library-1",display:"1"}],
    ["snapshot",{extra:true}],["unknown"],["import",null],
  ];
  for(const args of invalid) assert.equal(bridge.wallpaper(...args),false,JSON.stringify(args));
  assert.equal(sends,0);
  assert.equal(createBridge().wallpaper("snapshot"),false);
  assert.equal(createBridge({postMessage(){throw Error("offline");}}).wallpaper("snapshot"),false);
});

test("only local media records are valid and partial updates retain the library", () => {
  assert.equal(validHostMessage(message()),true);
  for(const url of ["https://example.org/video.mp4","file:///private.mp4","https://lume-wallpaper.local/x?bad"]) {
    assert.equal(validHostMessage(message({library:[local({url})]})),false);
  }
  assert.equal(validHostMessage(message({library:[local(),local()]})),false);
  const update=message({revision:2});
  delete update.library;
  assert.equal(validHostMessage(update),true);
  const state=reduce(ready(),{type:"host",message:update});
  assert.deepEqual(state.wallpaper.library,[local()]);
  assert.equal(reduce(state,{type:"host",message:message({revision:1,library:[]})}),state);
});
test("local browsing paginates without loading a video decoder and filters by title or type", () => {
  const entries=Array.from({length:44},(_,i)=>local({id:"local-"+i,title:"Mountain "+i}));
  const state=ready({library:entries});
  assert.equal(state.view,"wallpaperLocal");
  assert.equal(model.wallpaperCollection(state).pages,2);
  assert.doesNotMatch(library(state),/<video/);
  const filtered=reduce(state,{type:"wallpaper-filter",kind:"image"});
  assert.equal(model.wallpaperCollection(filtered).total,0);
  const query=reduce(state,{type:"wallpaper-filter",query:"mountain 22"});
  assert.equal(model.wallpaperCollection(query).items[0].id,"local-22");
  const results=search({...state,query:"Mountain 22"});
  assert.match(results,/data-wallpaper-id="local-22"/);
  assert.match(results,/我的壁纸和桌面美化模块/);
});
test("cancellation requires confirmed playback and remains independently available per screen", () => {
  let state=reduce(ready({
    displays:[display({wallpaperId:"library-1",state:"playing"})]}),
    {type:"wallpaper-select",source:"local",id:"library-1"});
  assert.match(wallpaperDetail(state),/class="wallpaper-apply[^"]*is-cancel[^"]*" data-wallpaper-action="stop" data-wallpaper-display="18446744073709551615"/);
  assert.match(wallpaperDetail(state),/>取消应用<\/span>/);
  state=reduce(state,{type:"host",message:message({revision:1,
    displays:[display({wallpaperId:"library-1",state:"failed",error:"WALLPAPER_PLAYER_EXITED"})]})});
  assert.doesNotMatch(wallpaperDetail(state),/>取消应用<\/span>/);
  state=reduce(state,{type:"wallpaper-panel",panel:"targets"});
  assert.equal(state.wallpaperPanel,"targets");
  state=reduce(state,{type:"wallpaper-panel",panel:"settings"});
  assert.equal(state.wallpaperPanel,"settings");
  state=reduce(state,{type:"wallpaper-apply-target",target:"all"});
  state=reduce(state,{type:"host",message:message({revision:2,
    displays:[display({wallpaperId:"library-1",state:"playing"}),display({id:"2",primary:false,state:"failed"})]})});
  assert.match(wallpaperDetail(state),/>取消应用<\/span>/);
  assert.match(wallpaperDetail(state),/data-wallpaper-action="stop" data-wallpaper-display="18446744073709551615"/);
  assert.match(wallpaperDetail(state),/data-wallpaper-action="apply" data-wallpaper-id="library-1" data-wallpaper-display="2"/);
  state=reduce(state,{type:"host",message:message({revision:3,
    displays:[display({wallpaperId:"library-1",state:"playing"}),display({id:"2",primary:false,wallpaperId:"library-1",state:"paused"})]})});
  assert.match(wallpaperDetail(state),/>取消应用<\/span>/);
  const html=wallpaperDetail(state);
  assert.doesNotMatch(html,/全部显示器|主显示器|applyAll/);
  assert.match(html,/>取消屏幕1<\/button>/);
  assert.match(html,/>取消屏幕2<\/button>/);
});

test("screen target menu matches connected screens and never cancels another wallpaper", () => {
  const state=reduce(ready({
    displays:[display({name:"\\\\.\\DISPLAY2",wallpaperId:"another-wallpaper",state:"playing"}),
      display({id:"2",name:"\\\\.\\DISPLAY1",primary:false})]}),
    {type:"wallpaper-select",source:"local",id:"library-1"});
  const html=wallpaperDetail(state);
  assert.equal((html.match(/role="menuitem"/g)||[]).length,2);
  assert.doesNotMatch(html,/DISPLAY|全部显示器|data-wallpaper-action="stop"/);
  assert.match(html,/>屏幕1<\/button>/);
  assert.match(html,/>屏幕2<\/button>/);
});

test("the custom wallpaper entry is a centered plus card without source-only copy", async () => {
  const state=reduce(ready({library:[]}),{type:"navigate",view:"wallpaperLocal"});
  const html=library(state);
  assert.match(html,/class="wallpaper-card wallpaper-import-card"/);
  assert.match(html,/class="wallpaper-import-plus"[^>]*><svg data-icon="Plus"/);
  assert.match(html,/data-wallpaper-drop-zone="local"/);
  assert.doesNotMatch(html,/从本地导入视频或图片/);
  const attribution=await readFile(new URL("../assets/sources/wallpaper-detail-icons.md",import.meta.url),"utf8");
  assert.match(attribution,/ISC License/);
  assert.match(attribution,/The MIT License \(MIT\)/);
  assert.match(attribution,/Copyright \(c\) 2013-present Cole Bemis/);
});

test("the local library exposes the drop zone", () => {
  assert.match(library(ready()),/data-wallpaper-drop-zone="local"/);
});
test("wallpaper import affordance is vertically centered in its card", async () => {
  const css=await readFile(new URL("../app.css",import.meta.url),"utf8");
  assert.match(css,/\.wallpaper-import-plus\s*\{[^}]*top:\s*50%[^}]*transform:\s*translate\(-50%,\s*-50%\)/s);
});

test("page drag wiring delegates only blank content surfaces to the native window", async () => {
  const source=await readFile(new URL("../app.js",import.meta.url),"utf8");
  const interaction=await readFile(new URL("../window-interaction.js",import.meta.url),"utf8");
  assert.match(source,/content\.addEventListener\(\s*"pointerdown"/);
  assert.match(source,/isWindowDragTarget/);
  assert.match(interaction,/button|textarea|select|label/);
  assert.match(interaction,/wallpaper-grid|CardGrid|ModuleToolbar/);
});

test("missing files and unavailable player never present an enabled apply action", () => {
  let state=reduce(ready({library:[local({missing:true,url:""})]}),{type:"wallpaper-select",source:"local",id:"library-1"});
  assert.match(wallpaperDetail(state),/文件已丢失/);
  assert.match(wallpaperDetail(state),/data-wallpaper-action="apply"[^>]*disabled/);
  state=reduce(ready({playerAvailable:false}),{type:"wallpaper-select",source:"local",id:"library-1"});
  assert.match(wallpaperDetail(state),/播放器不可用/);
  assert.match(wallpaperDetail(state),/data-wallpaper-action="apply"[^>]*disabled/);
});

test("static images remain applicable without the video player", () => {
  const image=local({kind:"image",title:"Native image",url:"https://lume-wallpaper.local/photo.png"});
  const localState=reduce(ready({playerAvailable:false,library:[image]}),
    {type:"wallpaper-select",source:"local",id:image.id});
  const html=wallpaperDetail(localState);
  assert.match(html,/data-wallpaper-action="apply"/);
  assert.doesNotMatch(html,/data-wallpaper-action="apply"[^>]*disabled/);
  assert.doesNotMatch(html,/播放器不可用|Player unavailable/);
});

test("missing static image files remain disabled without the video player", () => {
  const state=reduce(ready({playerAvailable:false,
    library:[local({kind:"image",missing:true,url:""})]}),
    {type:"wallpaper-select",source:"local",id:"library-1"});
  const html=wallpaperDetail(state);
  assert.match(html,/文件已丢失/);
  assert.match(html,/data-wallpaper-action="apply"[^>]*disabled/);
});

function previewFixture() {
  const events=[];
  const video={src:"",pause(){events.push("pause");},play(){events.push("play");return Promise.resolve();},
    removeAttribute(name){events.push(`remove:${name}`);if(name==="src")this.src="";},load(){events.push("load");}};
  const controller=model.createWallpaperPreviewController({getVideo:()=>video});
  const visible={view:"wallpaperDetail",nativeVisible:true,documentVisible:true,id:"library-1"};
  return {video,events,controller,visible};
}

test("preview controller attaches only on request and hiding or navigating releases its media source", async () => {
  assert.equal(typeof model.createWallpaperPreviewController,"function");
  const {video,events,controller,visible}=previewFixture();
  controller.update(visible);
  assert.equal(video.src,"");
  assert.deepEqual(events,[]);
  assert.equal(await controller.play(local(),visible),true);
  assert.equal(video.src,localUrl);
  assert.equal(video.loop,true);
  assert.equal(events.filter(value=>value==="play").length,1);
  controller.update({...visible,nativeVisible:false});
  assert.equal(video.src,"");
  assert.deepEqual(events.slice(-3),["pause","remove:src","load"]);
  controller.update(visible);
  assert.equal(video.src,"");
  await controller.play(local(),visible);
  controller.update({...visible,view:"wallpaperLocal"});
  assert.equal(video.src,"");
  controller.dispose();
});

test("preview rejects hidden, untrusted or absent media, including pending play after disposal", async () => {
  assert.equal(typeof model.createWallpaperPreviewController,"function");
  const {video,controller,visible}=previewFixture();
  assert.equal(await controller.play(local(),{...visible,documentVisible:false}),false);
  assert.equal(await controller.play(local({url:"file:///C:/secret.mp4"}),visible),false);
  assert.equal(await controller.play(local({kind:"image"}),visible),false);
  assert.equal(video.src,"");
  let settle;
  video.play=()=>new Promise(resolve=>{settle=resolve;});
  const pending=controller.play(local(),visible);
  controller.dispose();
  settle();
  assert.equal(await pending,false);
  assert.equal(video.src,"");
});

test("preview releases a removed selection and reports failed play without retaining its source", async () => {
  const {video,controller,visible}=previewFixture();
  await controller.play(local(),visible);
  controller.update({...visible,id:""});
  assert.equal(video.src,"");
  video.play=()=>Promise.reject(Error("decode"));
  assert.equal(await controller.play(local(),visible),false);
  assert.equal(video.src,"");
});

test("image detail acquires the full media source and hiding releases the image decoder", async () => {
  const image={src:"",decodes:0,decode(){this.decodes++;return Promise.resolve();},
    removeAttribute(name){if(name==="src")this.src="";}};
  const controller=model.createWallpaperPreviewController({getVideo:()=>null,getImage:()=>image});
  const visible={view:"wallpaperDetail",nativeVisible:true,documentVisible:true,id:"library-1"};
  const full="https://lume-wallpaper.local/full-image.jpg";
  assert.equal(await controller.play(local({kind:"image",thumbnail:"https://lume-wallpaper.local/thumb.jpg",url:full}),visible),true);
  assert.equal(image.src,full);
  assert.equal(image.decodes,1);
  controller.update(visible);
  assert.equal(image.decodes,1);
  controller.update({...visible,documentVisible:false});
  assert.equal(image.src,"");
});
