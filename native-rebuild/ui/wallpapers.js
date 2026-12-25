import {validWallpaperMediaUrl} from "./bridge.js";
import {t} from "./localization.js";

export const wallpaperPageSize = 36;

export function wallpaperThumbnailUrl(item) {
  return item?.kind==="image" && !item.missing && validWallpaperMediaUrl(item.url) ? item.url : "";
}
export function wallpaperCollection(state) {
  const source="local";
  const filter=state.wallpaperBrowse.local;
  const all=state.wallpaper.library;
  const query=filter.query.trim().toLocaleLowerCase();
  const filtered=all.filter(item=>(filter.kind === "all" || item.kind === filter.kind) &&
    item.title.toLocaleLowerCase().includes(query));
  const pages=Math.max(1,Math.ceil(filtered.length/wallpaperPageSize));
  const page=Math.min(filter.page,pages);
  return {source,...filter,page,pages,total:filtered.length,
    items:filtered.slice((page-1)*wallpaperPageSize,page*wallpaperPageSize)};
}

export function selectedWallpaper(state) {
  const id=state.wallpaperSelection?.id;
  return id ? state.wallpaper.library.find(item=>item.id===id) ?? null : null;
}
export function selectedWallpaperDisplay(state) {
  return state.wallpaper.displays.find(display=>display.id === state.wallpaperDisplay) || null;
}

export function wallpaperPages(page, total) {
  if (total <= 7) return Array.from({length:total},(_,index)=>index+1);
  const chosen=new Set([1,total,page-1,page,page+1]);
  if (page <= 3) [2,3,4,5].forEach(value=>chosen.add(value));
  if (page >= total-2) [total-4,total-3,total-2,total-1].forEach(value=>chosen.add(value));
  const numbers=[...chosen].filter(value=>value>=1 && value<=total).sort((a,b)=>a-b);
  return numbers.flatMap((value,index)=>index && value-numbers[index-1]>1 ? ["…",value] : [value]);
}

export function wallpaperBytes(value) {
  if (!value) return "";
  if (value >= 1024*1024*1024) return `${(value/(1024*1024*1024)).toFixed(1)} GB`;
  if (value >= 1024*1024) return `${(value/(1024*1024)).toFixed(1)} MB`;
  return `${Math.max(1,Math.round(value/1024))} KB`;
}

export function wallpaperNotice(state) {
  const wallpaper=state.wallpaper;
  if (state.wallpaperStatus === "unavailable") return t("宿主未连接，壁纸操作不可用","Host disconnected. Wallpaper operations are unavailable.");
  if (wallpaper.loadStatus === "failed") return t("壁纸库读取失败，请重试","Could not load the wallpaper library. Please try again.");
  if (wallpaper.error) return wallpaperError(wallpaper.error);
  if (wallpaper.loadStatus === "recovered") return t("壁纸库已从备份恢复","Wallpaper library restored from backup.");
  return "";
}

export function wallpaperError(error) {
  const messages={
    "WALLPAPER_PLAYER_EXITED":t("壁纸播放器意外退出，请点击“应用”重试",'The wallpaper player exited unexpectedly. Click "Apply" to try again.'),
    "WALLPAPER_RUNTIME_FAILED":t("壁纸服务异常，请重新启动 Lume","The wallpaper service failed. Restart Lume."),
    "WALLPAPER_BUSY":t("正在处理壁纸，请稍候","Processing wallpaper. Please wait."),
    "WALLPAPER_SAVE_FAILED":t("壁纸设置保存失败，请重试","Could not save wallpaper settings. Please try again."),
    "WALLPAPER_MEDIA_IN_USE":t("这张壁纸正在使用，请先停止壁纸和预览","This wallpaper is in use. Stop wallpaper playback and its preview first."),
    "WALLPAPER_FILE_BUSY":t("壁纸文件正在使用，请停止播放后重试","The wallpaper file is in use. Stop playback and try again."),
    "WALLPAPER_DISPLAY_MISSING":t("所选显示器已断开，请重新选择显示器","The selected display was disconnected. Select a display again."),
    "WALLPAPER_PLAYER_MISSING":t("播放器不可用，请检查安装文件","Player unavailable. Check the installation files."),
    "MPV_EXECUTABLE_NOT_FOUND":t("播放器不可用，请检查安装文件","Player unavailable. Check the installation files."),
    "WALLPAPER_FILE_MISSING":t("文件已丢失，请重新导入","File missing. Import it again."),
    "WALLPAPER_IMPORT_MISSING":t("文件已丢失，请重新选择文件","File missing. Select the file again."),
    "WALLPAPER_NOT_PLAYING":t("所选显示器尚未播放壁纸","No wallpaper is playing on the selected display."),
    "WALLPAPER_IMPORT_FORMAT":t("不支持此壁纸格式","This wallpaper format is not supported."),
    "WALLPAPER_IMPORT_LIMIT":t("一次最多导入 32 个壁纸文件","You can import up to 32 wallpaper files at a time."),
    "WALLPAPER_CANCELLED":t("操作已取消","Operation cancelled."),
    "WALLPAPER_IMPORT_SIZE":t("请选择不超过 1 GB 的非空文件","Choose a non-empty file up to 1 GB."),
    "WALLPAPER_SYSTEM_EFFECTS_DISABLED":t("此验证环境未启用桌面壁纸","Desktop wallpapers are disabled in this validation environment."),
    "player-unavailable":t("播放器不可用，请检查安装文件","Player unavailable. Check the installation files."),
    "missing-player":t("播放器不可用，请检查安装文件","Player unavailable. Check the installation files."),
    "player-start":t("壁纸启动失败，请重试","Could not start the wallpaper. Please try again."),
    "missing":t("文件已丢失，请重新导入","File missing. Please import it again."),
    "missing-file":t("文件已丢失，请重新导入","File missing. Please import it again."),
    "save":t("壁纸设置保存失败，请重试","Could not save wallpaper settings. Please try again."),
    "load":t("壁纸库读取失败，请重试","Could not load the wallpaper library. Please try again."),
    "busy":t("正在处理壁纸，请稍候","Processing wallpaper. Please wait."),
    "unsupported":t("不支持此壁纸格式","This wallpaper format is not supported."),
    "import":t("导入失败，请检查文件后重试","Import failed. Check the file and try again."),
    "cancelled":t("导入已取消","Import cancelled."),
  };
  const code=error?.split(":",1)[0];
  if (messages[code]) return messages[code];
  if (/^WALLPAPER_IMPORT_/.test(error)) return t("导入失败，请检查文件后重试","Import failed. Check the file and try again.");
  if (/^WALLPAPER_LIBRARY_/.test(error)) return t("壁纸库操作失败，请重试","Wallpaper library operation failed. Please try again.");
  if (/^MPV_/.test(error)) return t("壁纸播放失败，请重新应用壁纸","Wallpaper playback failed. Apply the wallpaper again.");
  return messages[error] || (error ? t(`壁纸操作失败：${error}`,`Wallpaper operation failed: ${error}`) : "");
}

// Playback intent belongs to the page. This controller owns only the current
// media source and decoder, which are released whenever the surface is hidden.
export function createWallpaperPreviewController({getVideo,getImage=()=>null,onChange=()=>{},onError=()=>{},timeoutMs=12000}) {
  let active=null,generation=0;
  const visible=surface=>surface.nativeVisible && surface.documentVisible && surface.view === "wallpaperDetail";
  function stop() {
    generation++;
    if (!active) return;
    const {element,kind,previousSrc,cancel}=active;
    active=null;
    cancel?.();
    if (kind==="video") {
      if(element.dataset)delete element.dataset.ready;
      element.pause();
      element.removeAttribute("src");
      element.load();
    } else {
      element.removeAttribute("src");
      if (previousSrc) element.setAttribute("src",previousSrc);
    }
    onChange(false);
  }
  async function decodeImage(image) {
    if (typeof image.decode==="function") {
      await image.decode();
      return;
    }
    if (image.complete) return;
    await new Promise((resolve,reject)=>{
      const loaded=()=>{cleanup();resolve();};
      const failed=()=>{cleanup();reject(Error("image decode failed"));};
      const cleanup=()=>{
        image.removeEventListener?.("load",loaded);
        image.removeEventListener?.("error",failed);
      };
      image.addEventListener?.("load",loaded,{once:true});
      image.addEventListener?.("error",failed,{once:true});
    });
  }
  return {
    get playing() { return active?.playing===true; },
    async play(item,surface,{reportError=true}={}) {
      if (!visible(surface) || !["video","image"].includes(item?.kind) || item.missing ||
        !validWallpaperMediaUrl(item.url)) return false;
      stop();
      const kind=item.kind,element=kind==="video" ? getVideo() : getImage();
      if (!element) return false;
      const token=++generation;
      active={element,kind,id:item.id,previousSrc:element.getAttribute?.("src") || ""};
      element.src=item.url;
      if (kind==="video") {
        element.muted=true;
        element.loop=true;
      }
      let timer;
      try {
        const stopped=new Promise((_,reject)=>{
          active.cancel=()=>reject(Error("preview stopped"));
          // Video play() resolves once buffering permits playback. A slow CDN
          // must not turn that pending playback into a permanent preview error.
          // Navigation still cancels immediately, and media errors reject play().
          if(kind!=="video")timer=setTimeout(()=>reject(Error("preview timeout")),timeoutMs);
        });
        await Promise.race([kind==="video"?element.play():decodeImage(element),stopped]);
        if(token!==generation || active?.element!==element)return false;
        active.playing=true;
        if(kind==="video"&&element.dataset)element.dataset.ready="true";
        onChange(true);
        return true;
      } catch {
        if (token===generation) {
          stop();
          if (reportError) onError(t("预览播放失败，请检查媒体文件或编码格式","Preview playback failed. Check the media file and codec."));
        }
        return false;
      } finally {
        clearTimeout(timer);
        if(token===generation&&active)active.cancel=null;
      }
    },
    update(surface) {
      if (active && (!visible(surface) || active.id !== surface.id)) stop();
    },
    stop,
    dispose:stop,
  };
}
