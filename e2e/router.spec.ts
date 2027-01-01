import { test, expect } from '@playwright/test';
import { example_url, wait_for_wasm_done } from './helpers';

test('router links navigate without reload and browser back restores the route', async ({ page }) => {
  await page.goto(example_url('router'));
  await wait_for_wasm_done(page);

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
