import type { Page, Route } from '@playwright/test';

interface wasm_globals {
  __wasmDone?: boolean;
}

export const example_url = (name: string, port = 8124): string =>
  `http://127.0.0.1:${port}/e2e/${name}.html`;

export async function wait_for_wasm_done(page: Page): Promise<void> {
  await page.waitForFunction(
    () => (globalThis as unknown as wasm_globals).__wasmDone === true,
    null,
    { timeout: 15000 },
  );
}

export interface held_gate {
  started: Promise<void>;
  release: () => void;
  fulfilled: () => boolean;
  handle: (route: Route, response: { status: number; body: string }) => Promise<void>;
}

export function make_gate(): held_gate {
  let release_gate: () => void = () => {};
  let started_resolve: () => void = () => {};
  let is_fulfilled = false;
  const held = new Promise<void>((resolve) => { release_gate = resolve; });
  const started = new Promise<void>((resolve) => { started_resolve = resolve; });
  return {
    started,
    release: () => release_gate(),
    fulfilled: () => is_fulfilled,
    handle: async (route, response) => {
      started_resolve();
      await held;
      await route.fulfill(response);
      is_fulfilled = true;
    },
  };
}

export async function held_route(
  page: Page,
  pattern: string,
  gate: held_gate,
  response: { status: number; body: string },
): Promise<void> {
  await page.route(pattern, (route) => gate.handle(route, response));
}
