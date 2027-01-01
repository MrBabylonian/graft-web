import { test, expect } from '@playwright/test';
import { example_url, wait_for_wasm_done } from './helpers';

test('directives example renders every approved markup construct', async ({ page }) => {
  await page.goto(example_url('directives'));
  await wait_for_wasm_done(page);

  await expect(page.locator('#branch')).toHaveText('off');
  await page.locator('#toggle').click();
  await expect(page.locator('#branch')).toHaveText('on');

  await expect(page.locator('#items li')).toHaveText(['alpha', 'beta']);
  await page.locator('#reverse').click();
  await expect(page.locator('#items li')).toHaveText(['beta', 'alpha']);

  await expect(page.locator('#frag-a')).toHaveText('a');
  await expect(page.locator('#frag-b')).toHaveText('b');

  await page.locator('#check-ref').click();
  await expect(page.locator('#ref-status')).toHaveText('ref set');

  await expect(page.locator('#fallback')).toHaveText('Loading');
  await page.locator('#finish').click();
  await expect(page.locator('#lazy-content')).toHaveText('Ready');
  await expect(page.locator('#fallback')).toHaveCount(0);

  await expect(page.locator('#overlay #toast')).toHaveText('Toast');
  await expect(page.locator('#directives-root #toast')).toHaveCount(0);
});
