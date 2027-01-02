import { test, expect } from '@playwright/test';
import { exampleUrl, waitForWasmDone } from './helpers';

const pageUrl = (scenario: string) =>
  `${exampleUrl('suspense')}?scenario=${scenario}`;

const open = async (page: import('@playwright/test').Page, scenario: string) => {
  await page.goto(pageUrl(scenario));
  await waitForWasmDone(page);
};

const rootOrder = (page: import('@playwright/test').Page) =>
  page.evaluate(() =>
    Array.from(document.querySelectorAll('#root > *')).map((element) => element.id),
  );

test('a hydrated boundary adopts the server fallback and swaps in the content when the work finishes', async ({
  page,
}) => {
  await open(page, 'hydrate');
  const outcome = await page.evaluate(() => (globalThis as any).__suspense);
  expect(outcome.status).toBe('hydrated');

  // The fallback is the element the browser parsed.
  const adopted = await page.evaluate(
    () => (globalThis as any).__before.fallback === document.querySelector('#fallback'),
  );
  expect(adopted).toBe(true);
  await expect(page.locator('#content')).toHaveCount(0);
  expect(await rootOrder(page)).toEqual(['finish', 'fallback', 'tail']);

  await page.locator('#finish').click();
  await expect(page.locator('#content')).toHaveText('Loaded');
  await expect(page.locator('#fallback')).toHaveCount(0);
  const order = await rootOrder(page);
  expect(order.indexOf('content')).toBeGreaterThan(order.indexOf('finish'));
  expect(order.indexOf('content')).toBeLessThan(order.indexOf('tail'));
});

test('a mounted boundary shows its fallback, then the content in its place', async ({ page }) => {
  await open(page, 'mount');
  const outcome = await page.evaluate(() => (globalThis as any).__suspense);
  expect(outcome.status).toBe('mounted');

  await expect(page.locator('#fallback')).toHaveText('Loading');
  await expect(page.locator('#content')).toHaveCount(0);
  expect(await rootOrder(page)).toEqual(['finish', 'fallback', 'tail']);

  await page.locator('#finish').click();
  await expect(page.locator('#content')).toHaveText('Loaded');
  await expect(page.locator('#fallback')).toHaveCount(0);
  expect(await rootOrder(page)).toEqual(['finish', 'content', 'tail']);
});
