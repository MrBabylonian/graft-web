import { test, expect } from '@playwright/test';

test('passive listeners: wheel default cancels only for the non-passive handler', async ({ page }) => {
  await page.goto('http://127.0.0.1:8124/e2e/passive_listeners.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });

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
