import { test, expect } from '@playwright/test';
import { example_url, wait_for_wasm_done } from './helpers';

test('BrowserDom passes its wasm test suite in a real browser', async ({ page }) => {
  await page.goto(example_url('embind_dom', 8123));
  await wait_for_wasm_done(page);
  await expect(page.locator('#result')).toHaveText('embind_dom_test: PASS');
});