// The native parent waits for a laid-out first frame before showing the manager.
export async function prepareInitialView(root) {
  const document = root.ownerDocument;
  const view = document.defaultView;
  await document.fonts.ready;
  await new Promise(resolve => view.requestAnimationFrame(resolve));
  await new Promise(resolve => view.requestAnimationFrame(resolve));
}
