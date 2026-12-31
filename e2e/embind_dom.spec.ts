import { test, expect } from '@playwright/test';



test('BrowserDom passes its wasm test suite in a real browser', async ({ page }) => {
  const html = 'http://127.0.0.1:8123/e2e/embind_dom.html';
  await page.goto(html);
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });
  await expect(page.locator('#result')).toHaveText('embind_dom_test: PASS');
});