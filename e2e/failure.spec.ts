import { test, expect } from '@playwright/test';
import { example_url, wait_for_wasm_done } from './helpers';

const failures = [
  { button: '#handler', message: 'the handler failed' },
  { button: '#render', message: 'the render failed' },
];

for (const { button, message } of failures) {
  test(`a failure where ${message} reaches the custom callback`, async ({ page }) => {
    await page.goto(example_url('failure'));
    await wait_for_wasm_done(page);

    await page.locator(button).click();

    await page.waitForFunction(() => (globalThis as any)._failure !== undefined, null, {
      timeout: 5000,
    });
    expect(await page.evaluate(() => (globalThis as any)._failure)).toBe(message);
  });
}

const scriptErrors = [
  { button: '#script-in-handler', message: 'not valid JSON' },
  { button: '#script-in-render', message: 'createElement' },
];

for (const { button, message } of scriptErrors) {
  test(`a JavaScript error mentioning ${message} reaches the page with its message`, async ({
    page,
  }) => {
    const errors: string[] = [];
    page.on('pageerror', (error) => errors.push(error.message));
    await page.goto(example_url('failure'));
    await wait_for_wasm_done(page);

    await page.locator(button).click();

    await expect.poll(() => errors.join('\n'), { timeout: 5000 }).toContain(message);
  });
}
