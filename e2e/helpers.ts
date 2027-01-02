import type { Page, Route } from '@playwright/test';

interface WasmGlobals {
  __wasmDone?: boolean;
}

export const exampleUrl = (name: string, port = 8124): string =>
  `http://127.0.0.1:${port}/e2e/${name}.html`;

export async function waitForWasmDone(page: Page): Promise<void> {
  await page.waitForFunction(
    () => (globalThis as unknown as WasmGlobals).__wasmDone === true,
    null,
    { timeout: 15000 },
  );
}

export interface HeldGate {
  started: Promise<void>;
  release: () => void;
  fulfilled: () => boolean;
  handle: (route: Route, response: { status: number; body: string }) => Promise<void>;
}

export function makeGate(): HeldGate {
  let releaseGate: () => void = () => {};
  let startedResolve: () => void = () => {};
  let isFulfilled = false;
  const held = new Promise<void>((resolve) => { releaseGate = resolve; });
  const started = new Promise<void>((resolve) => { startedResolve = resolve; });
  return {
    started,
    release: () => releaseGate(),
    fulfilled: () => isFulfilled,
    handle: async (route, response) => {
      startedResolve();
      await held;
      await route.fulfill(response);
      isFulfilled = true;
    },
  };
}

export async function heldRoute(
  page: Page,
  pattern: string,
  gate: HeldGate,
  response: { status: number; body: string },
): Promise<void> {
  await page.route(pattern, (route) => gate.handle(route, response));
}
