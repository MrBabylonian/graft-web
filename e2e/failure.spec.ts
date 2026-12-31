import { test, expect } from '@playwright/test';

const failures = [
  { button: '#handler', message: 'the handler failed' },
  { button: '#render', message: 'the render failed' },
];

for (const { button, message } of failures) {
  test(`a failure where ${message} reaches the custom callback`, async ({ page }) => {
    await page.goto('http://127.0.0.1:8124/e2e/failure.html');
    await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
      timeout: 15000,
    });

    await page.click(button);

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
    await page.goto('http://127.0.0.1:8124/e2e/failure.html');
    await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
      timeout: 15000,
    });

    await page.click(button);

    await expect.poll(() => errors.join('\n'), { timeout: 5000 }).toContain(message);
  });
}
