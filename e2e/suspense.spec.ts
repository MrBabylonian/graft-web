import { test, expect } from '@playwright/test';

const page_url = (scenario: string) =>
  `http://127.0.0.1:8124/e2e/suspense.html?scenario=${scenario}`;

const open = async (page: import('@playwright/test').Page, scenario: string) => {
  await page.goto(page_url(scenario));
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });
};

const root_order = (page: import('@playwright/test').Page) =>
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
  expect(await root_order(page)).toEqual(['finish', 'fallback', 'tail']);

  await page.locator('#finish').click();
  await expect(page.locator('#content')).toHaveText('Loaded');
  await expect(page.locator('#fallback')).toHaveCount(0);
  const order = await root_order(page);
  expect(order.indexOf('content')).toBeGreaterThan(order.indexOf('finish'));
  expect(order.indexOf('content')).toBeLessThan(order.indexOf('tail'));
});

test('a mounted boundary shows its fallback, then the content in its place', async ({ page }) => {
  await open(page, 'mount');
  const outcome = await page.evaluate(() => (globalThis as any).__suspense);
  expect(outcome.status).toBe('mounted');

  await expect(page.locator('#fallback')).toHaveText('Loading');
  await expect(page.locator('#content')).toHaveCount(0);
  expect(await root_order(page)).toEqual(['finish', 'fallback', 'tail']);

  await page.locator('#finish').click();
  await expect(page.locator('#content')).toHaveText('Loaded');
  await expect(page.locator('#fallback')).toHaveCount(0);
  expect(await root_order(page)).toEqual(['finish', 'content', 'tail']);
});
