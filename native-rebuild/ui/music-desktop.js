import {settingsFrame,syncSettingsControlBusy} from './settings-frame.js';
import {t} from './localization.js';

const defaultLyrics={fontSize:36,color:0xeec1d1,alignment:'center'};
const alignments=['left','center','right'];
const colorHex=value=>'#'+value.toString(16).padStart(6,'0');
const desktopTitle=()=>t('桌面歌词','Desktop lyrics');
const desktopDescription=()=>t('在桌面显示当前歌词。没有可同步的歌词时显示歌名和艺人。','Show synced lyrics on the desktop, or the track and artist when lyrics are unavailable.');
const desktopStatus=controls=>controls.error?t('桌面音乐组件操作失败，请重试','Could not update the desktop music widget.'):
  !controls.pending&&controls.enabled&&!controls.running?t('桌面音乐组件未运行','The desktop music widget is not running.'): '';
export function musicDesktopPage(controls={pending:true},tab='settings') {
  const style=controls.lyrics||defaultLyrics;
  const disabled=controls.pending?'disabled':'';
  const alignmentLabels=[t('左对齐','Left'),t('居中','Center'),t('右对齐','Right')];
  const body=`<div class="setting-row"><label for="music-desktop-enabled">${t('启用组件','Enable widget')}</label>
    <button id="music-desktop-enabled" type="button" role="switch" aria-label="${desktopTitle()}" aria-checked="${!!controls.enabled}"
      class="switch${controls.enabled?' checked':''}" data-music-action="desktop-enabled" ${controls.pending?'disabled':''}><span></span></button></div>
    <div class="setting-row"><label for="music-lyrics-size">${t('字号','Font size')}</label>
      <input id="music-lyrics-size" class="music-lyric-input" data-music-lyric-style="fontSize"
        type="number" min="14" max="64" step="1" value="${style.fontSize}" ${disabled}></div>
    <div class="setting-row"><label for="music-lyrics-color">${t('高亮颜色','Highlight color')}</label>
      <input id="music-lyrics-color" class="music-lyric-input" data-music-lyric-style="color"
        type="color" value="${colorHex(style.color)}" ${disabled}></div>
    <div class="setting-row"><label for="music-lyrics-alignment">${t('对齐方式','Alignment')}</label>
      <select id="music-lyrics-alignment" class="music-lyric-input" data-music-lyric-style="alignment" ${disabled}>
        ${alignments.map((value,index)=>`<option value="${value}" ${value===style.alignment?'selected':''}>${alignmentLabels[index]}</option>`).join('')}
      </select></div>`;
  return `<section class="MusicDesktopSettings" data-music-root data-screen="desktop">${settingsFrame({
    title:desktopTitle(),description:desktopDescription(),tab,
    body:tab==='settings'?body:`<div class="settings-details"><p>${desktopDescription()}</p></div>`,
    status:desktopStatus(controls),error:!!controls.error,scope:'music-desktop',
  })}</section>`;
}

export function syncMusicDesktopSettings(root,controls) {
  const settings=root.querySelector('[data-settings-scope="music-desktop"]');
  if(!settings)return;
  const enabled=settings.querySelector('#music-desktop-enabled');
  if(enabled) {
    enabled.classList.toggle('checked',!!controls.enabled);
    enabled.setAttribute('aria-checked',String(!!controls.enabled));
    syncSettingsControlBusy(enabled,!!controls.pending);
  }
  const style=controls.lyrics||defaultLyrics;
  for(const control of settings.querySelectorAll('[data-music-lyric-style]')) {
    const key=control.dataset.musicLyricStyle;
    if(control!==control.ownerDocument.activeElement||controls.pending||controls.result==='applied')
      control.value=key==='color'?colorHex(style.color):String(style[key]);
    syncSettingsControlBusy(control,!!controls.pending);
  }
  const status=settings.querySelector('.settings-card > .status');
  if(status) {
    status.textContent=desktopStatus(controls);
    status.hidden=!status.textContent;
    status.classList.toggle('error',!!controls.error);
    status.setAttribute('role',controls.error?'alert':'status');
  }
}

const exact=(value,keys)=>value && typeof value==='object' && !Array.isArray(value) &&
  Object.keys(value).length===keys.length&&keys.every(key=>Object.hasOwn(value,key));
const materials=['liquid-glass','frosted-glass','acrylic'];
const lyricCommands={fontSize:'setFontSize',color:'setLyricColor',alignment:'setLyricAlignment'};
const inRange=(value,min,max)=>Number.isInteger(value)&&value>=min&&value<=max;
export function mountMusicDesktopStyle(root,controller) {
  const change=event=>{
    const control=event.target.closest?.('[data-music-lyric-style]');
    if(!control||!root.contains(control)||control.disabled||!controller)return;
    const key=control.dataset.musicLyricStyle,style=controller.state.lyrics||defaultLyrics;
    const value=key==='fontSize'?control.valueAsNumber:key==='color'?Number.parseInt(control.value.slice(1),16):control.value;
    if(value!==style[key]&&controller.setLyricsStyle(key,value))return;
    control.value=key==='color'?colorHex(style.color):String(style[key]);
  };
  root.addEventListener('change',change);
  return ()=>root.removeEventListener('change',change);
}
export function validMusicDesktopCommand(action,fields) {
  return action==='snapshot'&&exact(fields,[]) ||
    action==='setEnabled'&&exact(fields,['value'])&&typeof fields.value==='boolean' ||
    exact(fields,['value'])&&(
      action==='setMaterial'&&materials.includes(fields.value) ||
      action==='setFontSize'&&inRange(fields.value,14,64) ||
      action==='setLyricColor'&&inRange(fields.value,0,0xffffff) ||
      action==='setLyricAlignment'&&alignments.includes(fields.value));
}
export function validMusicDesktopMessage(message) {
  const keys=['version','type','enabled','running','stopped','locked','material','width','height',
    'loadStatus','error','smtc','result','saved'];
  const lyrics=message?.lyrics;
  return (exact(message,keys)||exact(message,[...keys,'lyrics'])&&
    exact(lyrics,['fontSize','color','alignment'])&&inRange(lyrics.fontSize,14,64)&&
    inRange(lyrics.color,0,0xffffff)&&alignments.includes(lyrics.alignment))&&
    message.version===1&&message.type==='music-desktop-state'&&
    ['enabled','running','stopped','locked','saved'].every(key=>typeof message[key]==='boolean')&&
    materials.includes(message.material)&&
    Number.isInteger(message.width)&&message.width>=320&&message.width<=720&&
    Number.isInteger(message.height)&&message.height>=152&&message.height<=720&&
    ['not-restored','fresh','loaded','recovered','failed'].includes(message.loadStatus)&&
    ['','path','load','runtime','rollback','save','smtc','settings','not-restored'].includes(message.error)&&
    exact(message.smtc,['registered','status'])&&typeof message.smtc.registered==='boolean'&&
    ['stopped','not-restored','verification','failed','ready','inactive'].includes(message.smtc.status)&&
    ['snapshot','applied'].includes(message.result);
}
export function createMusicDesktop({send,onChange,onError}={}) {
  let state={enabled:false,running:false,error:'',pending:false},disposed=false;
  const emit=()=>onChange?.({...state});
  function post(action,fields={}) {
    if(disposed||!validMusicDesktopCommand(action,fields))return false;
    if(action!=='snapshot'&&state.pending)return false;
    state={...state,pending:action!=='snapshot'};emit();
    try {if(send?.(action,fields)===true)return true;}catch{}
    state={...state,pending:false,error:'unavailable'};emit();onError?.(state.error);return false;
  }
  return {
    get state(){return {...state};},
    load:()=>post('snapshot'),
    setEnabled:value=>post('setEnabled',{value}),
    setLyricsStyle:(key,value)=>Object.hasOwn(lyricCommands,key)&&post(lyricCommands[key],{value}),
    receive(message) {
      if(disposed||!validMusicDesktopMessage(message))return false;
      state={...message,pending:false};emit();
      if(message.error)onError?.(message.error);
      return true;
    },
    dispose(){disposed=true;},
  };
}
