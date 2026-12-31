import { test, expect } from '@playwright/test';

test('use_task shows the fallback then the fetched value', async ({ page }) => {
  // Deterministic gate: the fixture response is held by a deferred
  // promise until the test releases it. The handler records that the
  // request started, so the request is provably in flight and the
  // boundary fallback is provably visible before any response is
  // fulfilled; no fixed delay or timing assumption is involved.
  let release_fixture: () => void = () => {};
  let fixture_started_resolve: () => void = () => {};
  let fixture_fulfilled = false;
  const fixture_gate = new Promise<void>((resolve) => { release_fixture = resolve; });
  const fixture_started = new Promise<void>((resolve) => { fixture_started_resolve = resolve; });
  await page.route('**/e2e/fetch_fixture.json', async (route) => {
    fixture_started_resolve();
    await fixture_gate;
    await route.fulfill({ status: 200, body: '{"ok":true}' });
    fixture_fulfilled = true;
  });
  await page.goto('http://127.0.0.1:8124/e2e/async.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });

  // Await the route handler's started signal and the visible fallback
  // before releasing the held fixture.
  await fixture_started;
  await expect(page.locator('#async-fallback')).toHaveText('Loading');
  await expect(page.locator('#async-result')).toHaveCount(0);

  // Release the held fixture: the fetched value replaces the fallback.
  release_fixture();
  await expect.poll(() => fixture_fulfilled, { timeout: 5000 }).toBe(true);
  await expect(page.locator('#async-result')).toHaveText('{"ok":true}');
  await expect(page.locator('#async-fallback')).toHaveCount(0);
});

test('use_task shows snapshot.error for a missing (404) fetch', async ({ page }) => {
  await page.goto('http://127.0.0.1:8124/e2e/async.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });

  // Prove the initial ok fetch landed before switching the dependency.
  await expect(page.locator('#async-result')).toHaveText('{"ok":true}');
  await page.locator('#load-missing').click();
  await expect(page.locator('#async-error')).toHaveText(
    'fetch failed: status 404 for /e2e/fetch_missing.json');
  await expect(page.locator('#async-result')).toHaveCount(0);
});
