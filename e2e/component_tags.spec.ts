import { test, expect } from '@playwright/test';

test('component tags keep independent state in the browser', async ({ page }) => {
  await page.goto('http://127.0.0.1:8124/e2e/component_tags.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });

  const first = page.locator('main .component-tags .counter').nth(0);
  const second = page.locator('main .component-tags .counter').nth(1);
  await expect(first.locator('.label')).toHaveText('first');
  await expect(first.locator('.count')).toHaveText('0');
  await expect(second.locator('.label')).toHaveText('second');
  await expect(second.locator('.count')).toHaveText('10');

  await first.locator('button').click();
  await expect(first.locator('.count')).toHaveText('1');
  await expect(second.locator('.count')).toHaveText('10');

  await second.locator('button').click();
  await expect(second.locator('.count')).toHaveText('11');
  await expect(first.locator('.count')).toHaveText('1');
});
