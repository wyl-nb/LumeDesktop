import assert from "node:assert/strict";

const flushMicrotasks = async () => {
  for (let index = 0; index < 8; index++) await Promise.resolve();
};

// jsdom supplies the DOM but not these browser rendering APIs. Keep their
// completion explicitly controlled so a failed or skipped startup cannot be
// mistaken for a passing interaction test.
export function installStartupBrowserApis(view) {
  if (typeof view.matchMedia !== "function") view.matchMedia = query => {
    const result = new view.EventTarget();
    result.media = String(query);
    result.matches = Boolean(globalThis.matchMedia?.(query)?.matches);
    result.onchange = null;
    result.addListener = listener => result.addEventListener("change", listener);
    result.removeListener = listener => result.removeEventListener("change", listener);
    return result;
  };
  const frames = [], decoded = [];
  let resolveFonts;
  const fontsReady = new Promise(resolve => { resolveFonts = resolve; });
  const fonts = new view.EventTarget();
  fonts.ready = fontsReady;
  Object.defineProperty(view.document, "fonts", {
    configurable: true,
    value: fonts,
  });
  view.HTMLImageElement.prototype.decode = function () {
    decoded.push(this.src);
    return Promise.resolve();
  };
  view.Element.prototype.getAnimations = () => [];
  view.requestAnimationFrame = callback => frames.push(callback);
  // App navigation mounts the music compositor; pixels are verified in Edge.
  view.HTMLCanvasElement.prototype.getContext = function (type) {
    return type === "2d" ? { globalAlpha: 1, fillStyle: "",
      clearRect() {}, fillRect() {}, drawImage() {} } : null;
  };

  return async (commands, connected = true) => {
    const readyCount = () => commands.filter(message => message === "v1|ready").length;
    await flushMicrotasks();
    assert.equal(readyCount(), 0, "ready waits for the initial fonts");
    assert.deepEqual(decoded, [], "empty library decodes no covers");
    assert.equal(view.document.querySelectorAll(".module-tab[data-view]").length, 2);
    for (const page of ["wallpaperLocal","desktopBeauty"])
      assert.ok(view.document.querySelector(`.module-tab[data-view="${page}"]:not([disabled])`),
        page + " navigation is ready before the first snapshot");
    assert.equal(frames.length, 0, "render frames cannot precede resources");
    resolveFonts();
    await flushMicrotasks();
    assert.equal(frames.length, 1, "startup requests its first render frame");
    frames.shift()(16);
    await flushMicrotasks();
    assert.equal(readyCount(), 0, "one render frame cannot signal ready");
    assert.equal(frames.length, 1, "startup requests its second render frame");
    frames.shift()(32);
    await flushMicrotasks();
    assert.equal(readyCount(), connected ? 1 : 0,
      "connected DOM interactions require exactly one completed initial ready command");
    assert.doesNotMatch(view.document.querySelector("#notice").textContent,
      /界面加载失败/, "startup errors must fail the integration runner");
  };
}
