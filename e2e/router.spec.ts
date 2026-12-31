import { test, expect } from '@playwright/test';

test('router links navigate without reload and browser back restores the route', async ({ page }) => {
  await page.goto('http://127.0.0.1:8124/e2e/router.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });

  await expect(page.locator('#view')).toHaveText('Not found');

  const home = page.getByRole('link', { name: 'Home' });
  const profile = page.getByRole('link', { name: 'Profile 7' });
  await expect(home).toHaveText('Home');
  await expect(profile).toHaveText('Profile 7');

  await page.evaluate(() => {
    (globalThis as any).__routerNoReload = 'kept';
  });

  await home.click();
  await expect(page.locator('#view')).toHaveText('Home');
  expect(new URL(page.url()).pathname).toBe('/');
  expect(await page.evaluate(() => (globalThis as any).__routerNoReload)).toBe('kept');

  await profile.click();
  await expect(page.locator('#view')).toHaveText('User 7');
  expect(new URL(page.url()).pathname).toBe('/user/7');
  expect(await page.evaluate(() => (globalThis as any).__routerNoReload)).toBe('kept');

  await page.goBack();
  await expect(page.locator('#view')).toHaveText('Home');
  expect(new URL(page.url()).pathname).toBe('/');
  expect(await page.evaluate(() => (globalThis as any).__routerNoReload)).toBe('kept');
});
