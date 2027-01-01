import { test, expect } from '@playwright/test';
import { example_url, wait_for_wasm_done } from './helpers';

const page_url = (scenario: string) =>
  `${example_url('hydration')}?scenario=${scenario}`;

test('hydration adopts the parsed markup and wires handlers to it', async ({ page }) => {
  await page.goto(page_url('match'));
  await wait_for_wasm_done(page);

  const outcome = await page.evaluate(() => (globalThis as any).__hydration);
  expect(outcome.status).toBe('hydrated');

  // The elements the browser parsed from the server markup are the
  // ones the app now owns.
  const adopted = await page.evaluate(() => {
    const before = (globalThis as any).__before;
    return {
      button: before.button === document.querySelector('#app button'),
      paragraph: before.paragraph === document.querySelector('#app p'),
    };
  });
  expect(adopted).toEqual({ button: true, paragraph: true });

  const paragraph = page.locator('#app p');
  await expect(paragraph).toHaveText('Count: 0');
  await page.locator('#app button').click();
  await expect(paragraph).toHaveText('Count: 1');
  await page.locator('#app button').click();
  await expect(paragraph).toHaveText('Count: 2');

  // Updates reach the adopted button without replacing it.
  const still_adopted = await page.evaluate(
    () => (globalThis as any).__before.button === document.querySelector('#app button'),
  );
  expect(still_adopted).toBe(true);
});

test('a markup mismatch fails hydration and the app mounts fresh', async ({ page }) => {
  await page.goto(page_url('mismatch'));
  await wait_for_wasm_done(page);

  const outcome = await page.evaluate(() => (globalThis as any).__hydration);
  expect(outcome.status).toBe('fell-back');
  expect(outcome.error).toContain('hydration expected');

  const paragraph = page.locator('#app p');
  await expect(paragraph).toHaveText('Count: 0');
  await page.locator('#app button').click();
  await expect(paragraph).toHaveText('Count: 1');
  await expect(page.locator('#app section')).toHaveCount(0);
});
