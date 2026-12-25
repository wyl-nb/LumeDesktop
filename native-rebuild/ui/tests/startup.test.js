import assert from "node:assert/strict";
import { test } from "node:test";
import { prepareInitialView } from "../startup.js";

test("the first local library frame waits for fonts and two animation frames", async () => {
  const frames = [];
  let finishFonts;
  const fonts = { ready: new Promise(resolve => { finishFonts = resolve; }) };
  const defaultView = { requestAnimationFrame(callback) { frames.push(callback); } };
  const ready = prepareInitialView({ownerDocument:{fonts,defaultView}});
  assert.equal(frames.length, 0);
  finishFonts();
  await Promise.resolve();
  assert.equal(frames.length, 1);
  frames.shift()(16);
  await Promise.resolve();
  assert.equal(frames.length, 1);
  frames.shift()(32);
  await ready;
  assert.equal(frames.length, 0);
});
