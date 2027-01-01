import { test, expect } from '@playwright/test';
import { example_url, wait_for_wasm_done } from './helpers';

test('passive listeners: wheel default cancels only for the non-passive handler', async ({ page }) => {
  await page.goto(example_url('passive_listeners'));
  await wait_for_wasm_done(page);

  const passiveDefaultKept = await page.evaluate(() => {
    const zone = document.getElementById('passive-zone')!;
    return zone.dispatchEvent(new WheelEvent('wheel', { cancelable: true, bubbles: true }));
  });
  expect(passiveDefaultKept).toBe(true);
  await expect(page.locator('#passive-count')).toHaveText('1');

  const nonpassiveDefaultKept = await page.evaluate(() => {
    const zone = document.querySelector('#nonpassive-host #nonpassive-zone')!;
    return zone.dispatchEvent(new WheelEvent('wheel', { cancelable: true, bubbles: true }));
  });
  expect(nonpassiveDefaultKept).toBe(false);
  await expect(page.locator('#nonpassive-count')).toHaveText('1');
});
