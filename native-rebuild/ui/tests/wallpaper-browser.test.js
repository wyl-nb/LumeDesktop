import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness} from './component-settings-browser.mjs';

function installLibrary() {
  const listeners=new Set();
  const item=(id,kind,ext)=>({
    id,title:id,kind,width:1280,height:720,bytes:1024,missing:false,
    url:`https://lume-wallpaper.local/${id}.${ext}`,
  });
  const display=(id,primary)=>({
    id,name:`Display ${id}`,width:1920,height:1080,primary,wallpaperId:'',
    state:'stopped',autoPaused:false,fit:'cover',volume:0,error:'',
  });
  const state={version:1,type:'wallpaper-state',revision:0,status:'idle',error:'',
    loadStatus:'fresh',playerAvailable:true,pauseFullscreen:false,
    library:[item('photo','image','webp'),item('broken','image','webp'),item('clip','video','mp4')],
    displays:[display('1',true),display('18446744073709551615',false)]};
  const receive=data=>listeners.forEach(fn=>fn({data:structuredClone(data)}));
  window.commands=[];
  window.visibility=visible=>receive({version:1,type:'visibility',visible});
  window.chrome={webview:{
    addEventListener:(_,fn)=>listeners.add(fn),
    removeEventListener:(_,fn)=>listeners.delete(fn),
    postMessage(command) {
      if (command!=='v1|ready' && command?.scope!=='wallpaper') return;
      window.commands.push(command);
      if (command.action==='remove') state.library=state.library.filter(i=>i.id!==command.id);
      if (command.action==='apply' || command.action==='stop') {
        const target=state.displays.find(d=>d.id===command.display);
        target.wallpaperId=command.id || '';
        target.state=command.id?'playing':'stopped';
      }
      queueMicrotask(()=>receive({...state,revision:++state.revision}));
    },
  }};
}

test('My wallpapers opens directly and only requests local media',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:60000,
},async t=>{
  const output=fileURLToPath(new URL('../../../build-artifacts/native-rebuild/local-wallpapers/',import.meta.url));
  const harness=await createBrowserHarness(output);
  try {
    const page=await harness.browser.newPage({viewport:{width:1100,height:720},reducedMotion:'reduce'});
    page.setDefaultTimeout(6500);
    const cover=await readFile(new URL('../assets/black-texture.webp',import.meta.url));
    const video=process.env.LUME_UI_TEST_VIDEO && await readFile(process.env.LUME_UI_TEST_VIDEO);
    const errors=[],unexpected=[];
    page.on('pageerror',error=>errors.push(error.message));
    await page.route('**/*',route=>{
      const url=new URL(route.request().url());
      if (url.origin===harness.origin) return route.continue();
      if (url.hostname!=='lume-wallpaper.local') {
        unexpected.push(url.origin);
        return route.abort();
      }
      if (url.pathname==='/broken.webp') return route.fulfill({status:404});
      if (url.pathname==='/clip.mp4' && video) return route.fulfill({contentType:'video/mp4',body:video});
      return route.fulfill({contentType:'image/webp',body:cover});
    });
    await page.addInitScript(installLibrary);
    await page.goto(harness.origin);
    const card=id=>page.locator(`.wallpaper-card[data-wallpaper-id="${id}"]`);
    const action=name=>page.locator(`[data-wallpaper-action="${name}"]`);
    const last=()=>page.evaluate(()=>window.commands.at(-1));
    await card('photo').waitFor();
    await t.test('library navigation, import and image decode fallback',async()=>{
      assert.deepEqual(await page.locator('.module-tab').evaluateAll(tabs=>tabs.map(node=>node.dataset.view)),
        ['wallpaperLocal','desktopBeauty']);
      assert.equal(await page.locator('[data-wallpaper-drop-zone="local"]').count(),1);
      await card('photo').locator('img').evaluate(img=>img.decode());
      assert.equal(await card('photo').locator('[data-wallpaper-poster-fallback]').isVisible(),false);
      await card('broken').locator('img').waitFor({state:'hidden'});
      assert.equal(await card('broken').locator('[data-wallpaper-poster-fallback]').isVisible(),true);
      await action('import').click();
      assert.deepEqual(await last(),{version:1,scope:'wallpaper',action:'import'});
    });
    await t.test('select, apply to a secondary monitor, stop, remove and return',async()=>{
      await card('photo').click();
      await page.locator('.wallpaper-detail-poster').evaluate(img=>img.decode());
      await page.locator('.wallpaper-apply').click();
      await action('apply').nth(1).click();
      assert.deepEqual(await last(),{version:1,scope:'wallpaper',action:'apply',id:'photo',display:'18446744073709551615'});
      await page.locator('.wallpaper-apply').click();
      await action('stop').click();
      assert.equal((await last()).action,'stop');
      await action('remove').click();
      await card('clip').waitFor();
      assert.equal(await card('photo').count(),0);
    });
    await t.test('loop local MP4, pause, hide, resume and release on back',{skip:!video},async()=>{
      await card('clip').click();
      const ready=()=>page.waitForFunction(()=>{
        const video=document.querySelector('video');
        return video?.currentTime>0 && video.loop && !video.paused;
      });
      await ready();
      const player=page.locator('video');
      await player.evaluate(v=>{window.firstPlayer=v;v.currentTime=v.duration-.18;});
      await page.waitForFunction(()=>firstPlayer.currentTime<1 && !firstPlayer.paused);
      assert.equal(await player.evaluate(v=>v===firstPlayer),true);
      await action('preview').click();
      await page.waitForFunction(()=>!firstPlayer.hasAttribute('src'));
      await page.evaluate(()=>{visibility(false);visibility(true);});
      assert.equal(await player.getAttribute('src'),null);
      await action('preview').click();
      await ready();
      await page.evaluate(()=>visibility(false));
      await page.waitForFunction(()=>!firstPlayer.hasAttribute('src'));
      await page.evaluate(()=>visibility(true));
      await ready();
      await page.locator('.wallpaper-detail-back').click();
      await card('clip').waitFor();
      assert.equal(await page.locator('video').count(),0);
      assert.equal((await last()).action,'endPreview');
    });
    assert.deepEqual(errors,[]);
    assert.deepEqual(unexpected,[]);
  } finally {
    await harness.close();
  }
});
