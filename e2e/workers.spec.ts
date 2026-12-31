import { test, expect } from '@playwright/test';

test('workers example computes Fibonacci in a real worker while the page stays responsive', async ({ page }) => {
  test.setTimeout(120000);
  await page.goto('http://127.0.0.1:8124/e2e/workers.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });

  await expect(page.locator('#result')).toHaveText('waiting');
  await expect(page.locator('#heartbeat')).toHaveText('0');
  await page.locator('#compute').click();

  // Responsiveness during computation: fib(44) = 701408733 takes roughly
  // 1.5-3 s in the worker, so clicking #tick every 150 ms reaches
  // #heartbeat >= 2 at ~300-450 ms while #result still reads 'waiting'.
  // #result is read first and #heartbeat must be numeric; a tick that
  // only works after the result would not prove the main thread was free.
  const deadline = Date.now() + 30000;
  let ticksWhileWaiting = 0;
  let heartbeatWhileWaiting = 0;
  while (true) {
    const resultText = await page.locator('#result').textContent();
    if (resultText !== 'waiting') {
      throw new Error('result changed before #heartbeat reached 2');
    }
    const heartbeatText = await page.locator('#heartbeat').textContent();
    if (heartbeatText === null || !/^[0-9]+$/.test(heartbeatText)) {
      throw new Error(`#heartbeat is not numeric: ${heartbeatText}`);
    }
    heartbeatWhileWaiting = Number(heartbeatText);
    if (heartbeatWhileWaiting >= 2) {
      await expect(page.locator('#result')).toHaveText('waiting');
      break;
    }
    if (Date.now() > deadline) {
      throw new Error('heartbeat did not reach 2 while #result stayed waiting');
    }
    await page.locator('#tick').click();
    ticksWhileWaiting += 1;
    await page.waitForTimeout(150);
  }
  expect(ticksWhileWaiting).toBeGreaterThanOrEqual(2);
  expect(heartbeatWhileWaiting).toBeGreaterThanOrEqual(2);
  await expect(page.locator('#result')).toHaveText('fib(44) = 701408733', { timeout: 60000 });

  // Reload destroys every connection; a fresh spawn must compute again.
  await page.reload();
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });
  await expect(page.locator('#result')).toHaveText('waiting');
  await page.locator('#compute').click();
  await expect(page.locator('#result')).toHaveText('fib(44) = 701408733', { timeout: 60000 });
});
