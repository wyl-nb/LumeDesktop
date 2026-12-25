import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {installStartupBrowserApis} from './startup-dom.mjs';
import {validHostMessage} from '../bridge.js';

const {JSDOM, VirtualConsole} = createRequire(import.meta.url)(process.argv[2]);
const failures = [], virtualConsole = new VirtualConsole();
virtualConsole.on('jsdomError', error => failures.push(error.message));
const dom = new JSDOM('<div id="app"><header id="titlebar"></header><main id="content"></main><div id="notice" hidden></div></div>',
  {url:'https://lume.local/', pretendToBeVisual:true, virtualConsole});
globalThis.window = dom.window;
globalThis.document = dom.window.document;
globalThis.File = dom.window.File;
globalThis.matchMedia = () => ({matches:true});
const finishStartup = installStartupBrowserApis(window);
const listeners = new Set(), commands = [];
const receive = message => {
  assert.equal(validHostMessage(message), true, 'fixture must pass the real bridge validator');
  listeners.forEach(listener => listener({data:message}));
};
window.chrome = {webview:{
  addEventListener(_, listener) {listeners.add(listener);},
  removeEventListener(_, listener) {listeners.delete(listener);},
  postMessage(command) {commands.push(command);},
}};
const find = selector => {
  const element=document.querySelector(selector);
  assert.ok(element, selector);
  return element;
};
const desktopCommands = action => commands.filter(command =>
  command?.scope==='music-desktop' && command.action===action);
const snapshot = (enabled, result='snapshot') => ({
  version:1,type:'music-desktop-state',enabled,running:enabled,stopped:false,
  locked:false,material:'liquid-glass',width:400,height:152,loadStatus:'loaded',error:'',
  smtc:{registered:true,status:'ready'},result,saved:result==='applied',
});
try {
  await import('../app.js');
  await finishStartup(commands,true);
  assert.equal(document.querySelector('[data-titlebar-music]'),null,'the personal build has no standalone player entry');
  receive({version:1,type:'navigate',page:'music'});
  assert.equal(document.querySelector('[data-music-root]'),null,'archived player navigation does not open a page');

  let enabled=false;
  for(let i=0;i<20;i++) {
    const snapshots=desktopCommands('snapshot').length;
    const toggles=desktopCommands('setEnabled').length;
    receive({version:1,type:'navigate',page:'music',section:'desktop'});
    assert.equal(find('[data-music-root]').dataset.screen,'desktop');
    assert.equal(desktopCommands('snapshot').length,snapshots+1);
    receive(snapshot(enabled));
    const button=find('#music-desktop-enabled');
    assert.equal(button.getAttribute('aria-checked'),String(enabled));
    assert.equal(button.disabled,false);

    button.click();
    assert.equal(desktopCommands('setEnabled').length,toggles+1,'one gesture sends one command');
    assert.deepEqual(desktopCommands('setEnabled').at(-1),
      {version:1,scope:'music-desktop',action:'setEnabled',value:!enabled});
    assert.equal(button.disabled,true,'pending operation blocks duplicate clicks');
    button.click();
    assert.equal(desktopCommands('setEnabled').length,toggles+1);

    enabled=!enabled;
    receive(snapshot(enabled,'applied'));
    assert.equal(find('#music-desktop-enabled'),button,'native state updates the existing control');
    assert.equal(button.getAttribute('aria-checked'),String(enabled));
    assert.equal(button.disabled,false);

    receive({version:1,type:'navigate',page:'wallpaperLocal'});
    assert.equal(document.querySelector('[data-music-root]'),null);
    button.click();
    assert.equal(desktopCommands('setEnabled').length,toggles+1,'detached settings cannot dispatch');
  }
  assert.deepEqual(failures,[]);
  console.log('PASS: desktop music settings, 20 round trips, one command per gesture and no stale handlers');
} finally {
  window.dispatchEvent(new window.Event('beforeunload'));
  dom.window.close();
}
