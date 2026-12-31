import { test, expect } from '@playwright/test';

test('fetch example shows a fetched fixture', async ({ page }) => {
  await page.goto('http://127.0.0.1:8124/e2e/fetch.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });
  await expect(page.locator('#fetch-output')).toHaveText('{"ok":true}');
});

test('fetch example shows a 404 as an error', async ({ page }) => {
  await page.goto('http://127.0.0.1:8124/e2e/fetch.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });
  await page.locator('#load-missing').click();
  await expect(page.locator('#fetch-output')).toHaveText(
    'error: fetch failed: status 404 for /e2e/fetch_missing.json');
});

test('dependency change cancels the in-flight fetch and the stale body never appears',
     async ({ page }) => {
  // Deterministic gate: the slow request is held by a deferred
  // promise until the test releases it. The handler records that the
  // request started before the dependency change, so the slow task
  // is provably in flight (and the output provably shows `loading`)
  // before #load-missing is clicked. The initial fixture is served
  // immediately through its own route.
  let release_slow: () => void = () => {};
  let slow_started_resolve: () => void = () => {};
  let slow_fulfilled = false;
  const slow_gate = new Promise<void>((resolve) => { release_slow = resolve; });
  const slow_started = new Promise<void>((resolve) => { slow_started_resolve = resolve; });
  await page.route('**/e2e/fetch_fixture_slow.json', async (route) => {
    slow_started_resolve();
    await slow_gate;
    await route.fulfill({ status: 200, body: 'stale-body' });
    slow_fulfilled = true;
  });
  await page.route('**/e2e/fetch_fixture.json', async (route) => {
    await route.fulfill({ status: 200, body: '{"ok":true}' });
  });
  await page.goto('http://127.0.0.1:8124/e2e/fetch.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });
  await expect(page.locator('#fetch-output')).toHaveText('{"ok":true}');

  // Start the slow request (request_id 1), then wait until the route
  // proves it started and the DOM proves the loading state, before
  // changing the dependency to missing (request_id 2). The old
  // cleanup cancels the slow task before the missing task starts.
  await page.locator('#load-slow').click();
  await slow_started;
  await expect(page.locator('#fetch-output')).toHaveText('loading');
  await page.locator('#load-missing').click();
  await expect(page.locator('#fetch-output')).toHaveText(
    'error: fetch failed: status 404 for /e2e/fetch_missing.json');

  // Only now release the held slow response. Its slot was erased by
  // the cancel/untrack, so the trampoline must find no slot and do
  // nothing: the stale body never appears and the error stays.
  release_slow();
  await expect.poll(() => slow_fulfilled, { timeout: 5000 }).toBe(true);
  await page.evaluate(() => new Promise<void>((resolve) => requestAnimationFrame(() => resolve())));
  await expect(page.locator('#fetch-output')).toHaveText(
    'error: fetch failed: status 404 for /e2e/fetch_missing.json');
  await expect(page.locator('#fetch-root')).not.toContainText('stale-body');
});
