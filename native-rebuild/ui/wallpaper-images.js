// Keep the placeholder visible if Windows can play an import that WebView cannot decode.
export function mountWallpaperImages(root) {
  function update(event) {
    const image=event.target;
    if (!image.matches?.("img[data-wallpaper-preview]")) return;
    const loaded=event.type==="load" && image.naturalWidth>0;
    image.hidden=!loaded;
    const hint=image.parentElement?.querySelector("[data-wallpaper-poster-fallback],[data-wallpaper-info-fallback]");
    if (hint) hint.hidden=loaded;
  }
  root.addEventListener("load",update,true);
  root.addEventListener("error",update,true);
  return () => {
    root.removeEventListener("load",update,true);
    root.removeEventListener("error",update,true);
  };
}
