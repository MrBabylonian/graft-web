import { test, expect } from '@playwright/test';
import { example_url, wait_for_wasm_done } from './helpers';

test('Counter example increments through a real browser click', async ({ page }) => {
  await page.goto(example_url('counter'));
  await wait_for_wasm_done(page);

  const paragraph = page.locator('main p');
  await expect(paragraph).toHaveText('Count: 0');

  const button = page.locator('main button', { hasText: 'Increment' });
  await button.click();
  await expect(paragraph).toHaveText('Count: 1');
  await button.click();
  await expect(paragraph).toHaveText('Count: 2');

  // The anchor's click handler calls prevent_default, so the browser
  // must not navigate away from the page.
  const link = page.locator('main a');
  await link.click();
  await expect(page).toHaveURL(/counter\.html$/);
  await expect(paragraph).toHaveText('Count: 2');
});