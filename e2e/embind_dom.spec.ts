import { test, expect } from '@playwright/test';
import { exampleUrl, waitForWasmDone } from './helpers';

test('BrowserDom passes its wasm test suite in a real browser', async ({ page }) => {
  await page.goto(exampleUrl('embind_dom', 8123));
  await waitForWasmDone(page);
  await expect(page.locator('#result')).toHaveText('embind_dom_test: PASS');
});