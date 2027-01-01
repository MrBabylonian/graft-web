import { test, expect } from '@playwright/test';
import { example_url, wait_for_wasm_done } from './helpers';

test('workers example computes Fibonacci in a real worker while the page stays responsive', async ({ page }) => {
  test.setTimeout(120000);
  await page.goto(example_url('workers'));
  await wait_for_wasm_done(page);

  await expect(page.locator('#result')).toHaveText('waiting');
  await expect(page.locator('#heartbeat')).toHaveText('0');
  await page.locator('#compute').click();

  // Responsiveness during computation: fib(44) = 701408733 takes roughly
  // 1.5-3 s in the worker, so clicking #tick every 150 ms reaches
  // #heartbeat >= 2 at ~300-450 ms while #result still reads 'waiting'.
  // #result is read first, in the same evaluate as #heartbeat, and
  // #heartbeat must be numeric; a tick that only works after the
  // result would not prove the main thread was free.
  const deadline = Date.now() + 30000;
  let heartbeatWhileWaiting = 0;
  while (true) {
    const { result: resultText, heartbeat: heartbeatText } = await page.evaluate(() => ({
      result: document.querySelector('#result')?.textContent ?? null,
      heartbeat: document.querySelector('#heartbeat')?.textContent ?? null,
    }));
    if (resultText !== 'waiting') {
      throw new Error('result changed before #heartbeat reached 2');
    }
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
    await page.waitForTimeout(150);
  }
  expect(heartbeatWhileWaiting).toBeGreaterThanOrEqual(2);
  await expect(page.locator('#result')).toHaveText('fib(44) = 701408733', { timeout: 60000 });

  // Reload destroys every connection; a fresh spawn must compute again.
  await page.reload();
  await wait_for_wasm_done(page);
  await expect(page.locator('#result')).toHaveText('waiting');
  await page.locator('#compute').click();
  await expect(page.locator('#result')).toHaveText('fib(44) = 701408733', { timeout: 60000 });
});
