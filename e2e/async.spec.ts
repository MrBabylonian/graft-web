import { test, expect } from '@playwright/test';
import { example_url, held_route, make_gate, wait_for_wasm_done } from './helpers';

test('use_task shows the fallback then the fetched value', async ({ page }) => {
  // Deterministic gate: the fixture response is held by a deferred
  // promise until the test releases it. The handler records that the
  // request started, so the request is provably in flight and the
  // boundary fallback is provably visible before any response is
  // fulfilled; no fixed delay or timing assumption is involved.
  const fixture_gate = make_gate();
  await held_route(page, '**/e2e/fetch_fixture.json', fixture_gate, {
    status: 200,
    body: '{"ok":true}',
  });
  await page.goto(example_url('async'));
  await wait_for_wasm_done(page);

  // Await the route handler's started signal and the visible fallback
  // before releasing the held fixture.
  await fixture_gate.started;
  await expect(page.locator('#async-fallback')).toHaveText('Loading');
  await expect(page.locator('#async-result')).toHaveCount(0);

  // Release the held fixture: the fetched value replaces the fallback.
  fixture_gate.release();
  await expect.poll(() => fixture_gate.fulfilled(), { timeout: 5000 }).toBe(true);
  await expect(page.locator('#async-result')).toHaveText('{"ok":true}');
  await expect(page.locator('#async-fallback')).toHaveCount(0);
});

test('use_task shows snapshot.error for a missing (404) fetch', async ({ page }) => {
  await page.goto(example_url('async'));
  await wait_for_wasm_done(page);

  // Prove the initial ok fetch landed before switching the dependency.
  await expect(page.locator('#async-result')).toHaveText('{"ok":true}');
  await page.locator('#load-missing').click();
  await expect(page.locator('#async-error')).toHaveText(
    'fetch failed: status 404 for /e2e/fetch_missing.json');
  await expect(page.locator('#async-result')).toHaveCount(0);
});
