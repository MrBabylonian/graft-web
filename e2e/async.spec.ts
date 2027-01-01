import { test, expect } from '@playwright/test';
import { exampleUrl, heldRoute, makeGate, waitForWasmDone } from './helpers';

test('use_task shows the fallback then the fetched value', async ({ page }) => {
  // Deterministic gate: the fixture response is held by a deferred
  // promise until the test releases it. The handler records that the
  // request started, so the request is provably in flight and the
  // boundary fallback is provably visible before any response is
  // fulfilled; no fixed delay or timing assumption is involved.
  const fixtureGate = makeGate();
  await heldRoute(page, '**/e2e/fetch_fixture.json', fixtureGate, {
    status: 200,
    body: '{"ok":true}',
  });
  await page.goto(exampleUrl('async'));
  await waitForWasmDone(page);

  // Await the route handler's started signal and the visible fallback
  // before releasing the held fixture.
  await fixtureGate.started;
  await expect(page.locator('#async-fallback')).toHaveText('Loading');
  await expect(page.locator('#async-result')).toHaveCount(0);

  // Release the held fixture: the fetched value replaces the fallback.
  fixtureGate.release();
  await expect.poll(() => fixtureGate.fulfilled(), { timeout: 5000 }).toBe(true);
  await expect(page.locator('#async-result')).toHaveText('{"ok":true}');
  await expect(page.locator('#async-fallback')).toHaveCount(0);
});

test('use_task shows snapshot.error for a missing (404) fetch', async ({ page }) => {
  await page.goto(exampleUrl('async'));
  await waitForWasmDone(page);

  // Prove the initial ok fetch landed before switching the dependency.
  await expect(page.locator('#async-result')).toHaveText('{"ok":true}');
  await page.locator('#load-missing').click();
  await expect(page.locator('#async-error')).toHaveText(
    'fetch failed: status 404 for /e2e/fetch_missing.json');
  await expect(page.locator('#async-result')).toHaveCount(0);
});
