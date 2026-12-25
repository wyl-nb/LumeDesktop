import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile,mkdir} from 'node:fs/promises';
import {createServer} from 'node:http';
import {createRequire} from 'node:module';
import {homedir} from 'node:os';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {installMusicPreferencesHarness} from './music-preferences-harness.js';

test('music view uses the bundled static forest independently of local wallpapers and Escape preserves playback',
  {skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:60000},async()=>{
  const ui=path.resolve(fileURLToPath(new URL('..',import.meta.url)));
  const require=createRequire(import.meta.url);
  const runtime=path.join(homedir(),'.cache/codex-runtimes/codex-primary-runtime/dependencies/node/node_modules');
  const {chromium}=require(path.join(runtime,'playwright')),{PNG}=require(path.join(runtime,'pngjs'));
  const png=new PNG({width:64,height:64});
  for(let i=0;i<png.data.length;i+=4){png.data[i]=18;png.data[i+1]=180;png.data[i+2]=192;png.data[i+3]=255;}
  const bytes=PNG.sync.write(png),evidence=path.resolve(ui,'../../build-artifacts/native-rebuild/music-home-background');
  const server=createServer(async(req,res)=>{
    if(req.url==='/favicon.ico')return res.writeHead(204).end();
    const file=path.resolve(ui,'.'+new URL(req.url,'http://localhost').pathname);
    if(!file.startsWith(ui+path.sep))return res.writeHead(403).end();
    try{res.setHeader('Content-Type',({'.html':'text/html','.js':'text/javascript','.css':'text/css','.webp':'image/webp'})[path.extname(file)]||'application/octet-stream');res.end(await readFile(file));}
    catch{res.writeHead(404).end();}
  });
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  let browser;
  try {
    await mkdir(evidence,{recursive:true});
    browser=await chromium.launch({headless:true,channel:'msedge'});
    const page=await browser.newPage({viewport:{width:1440,height:900}}),errors=[];
    page.on('pageerror',error=>errors.push(error.message));
    await page.route('https://**/*',route=>route.fulfill({status:200,
      headers:{'content-type':'image/png','access-control-allow-origin':'*'},body:bytes}));
    await page.addInitScript(()=>{
      const listeners=new Set();
      window.harness={commands:[],receive:message=>listeners.forEach(listener=>listener({data:message}))};
      window.chrome={webview:{addEventListener:(_,fn)=>listeners.add(fn),removeEventListener:(_,fn)=>listeners.delete(fn),
        postMessage:command=>{
          harness.commands.push(command);
          if(command?.scope==='music-background'&&command.action==='snapshot')
            queueMicrotask(()=>harness.receive({version:1,type:'music-background-state',revision:0,request:0,status:'ready',error:'',media:null}));
        }}};
    });
    await page.addInitScript(installMusicPreferencesHarness);
    await page.goto(`http://127.0.0.1:${server.address().port}/index.html`);
    await page.waitForFunction(()=>harness.commands.includes('v1|ready'));
    await page.evaluate(async()=>{
      harness.receive({version:1,type:'wallpaper-state',revision:1,status:'idle',error:'',loadStatus:'loaded',
        playerAvailable:true,library:[{id:'cover',title:'Local image',kind:'image',width:1920,height:1080,
          url:'https://lume-wallpaper.local/cover.png',bytes:1024,missing:false}],displays:[],pauseFullscreen:false});
      const {initialMusicState}=await import('./music.js'),{query,nav,lyrics,score,...native}=initialMusicState();
      const {validHostMessage}=await import('./bridge.js');
      const track={id:'fixture',title:'Desktop fixture',artist:'Lume',album:'',artwork:'',source:'C:/fixture.wav',duration:60};
      const snapshot={...native,version:1,type:'music-state',session:1,revision:1,pageOpen:true,pageVisible:true,
        status:'paused',current:track,queue:[track],timeline:{position:3,duration:60},
        capabilities:{canToggle:true,canSeek:true,canNext:true,canPrevious:true}};
      if(!validHostMessage(snapshot))throw new Error('Home background fixture must use the native music-state schema');
      harness.snapshot=snapshot;
    });
    await page.locator('.wallpaper-card[data-wallpaper-id="cover"] img').evaluate(image=>image.decode());
    // The desktop shell exposes the widget. Mount the standalone player
    // directly to exercise its fallback artwork against the loaded library.
    await page.evaluate(async()=>{
      const {mountMusicView}=await import('./music-view.js');
      const host=document.createElement('main');
      host.style.cssText='position:fixed;inset:0;z-index:50';
      document.getElementById('app').appendChild(host);
      harness.view=mountMusicView(host,{
        snapshot:harness.snapshot,
        onExitFullscreen(){
          if(!document.getElementById('app').classList.contains('fullscreen'))return false;
          chrome.webview.postMessage('v1|window|maximize');
          return true;
        },
      });
    });
    await page.waitForFunction(()=>document.querySelector('.MusicBackground')?.dataset.musicBackgroundId==='default-forest'&&
      document.querySelector('.MusicBackground')?.dataset.musicBackgroundState==='ready');
    const pixel=await page.locator('.MusicBackground').evaluate(node=>
      [...node.getContext('2d').getImageData(node.width/2,node.height/2,1,1).data]);
    assert.equal(pixel[3],255,'bundled forest paints an opaque background');
    assert.notDeepEqual(pixel,[18,180,192,255],'local wallpaper must not replace the bundled default');
    await page.locator('[data-music-open-player]').click();
    await page.evaluate(()=>harness.receive({version:1,type:'window',fullscreen:true}));
    await page.locator('[data-music-root]').evaluate(node=>{node.tabIndex=-1;node.focus();});
    await page.keyboard.press('Escape');
    assert.equal(await page.locator('[data-music-root]').getAttribute('data-screen'),'player');
    assert.equal(await page.evaluate(()=>harness.commands.filter(value=>value==='v1|window|maximize').length),1);
    await page.evaluate(()=>harness.receive({version:1,type:'window',fullscreen:false}));
    await page.keyboard.press('Escape');
    assert.equal(await page.locator('[data-music-root]').getAttribute('data-screen'),'home');
    assert.deepEqual(await page.evaluate(()=>harness.commands.filter(command=>
      command?.scope==='wallpaper'&&['apply','applyAll','stop','stopAll','import'].includes(command.action))),[]);
    assert.equal(await page.locator('.MusicBackground').count(),1);
    assert.deepEqual(errors,[]);
    await page.screenshot({path:path.join(evidence,'desktop-default-home.png')});
    await page.evaluate(()=>harness.view.dispose());
  } finally {await browser?.close();await new Promise(resolve=>server.close(resolve));}
});
