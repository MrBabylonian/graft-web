import { defineConfig } from '@playwright/test';

const serveRepoRoot = (port: number) => ({
  command: `python3 -m http.server ${port} --bind 127.0.0.1`,
  port,
  reuseExistingServer: false,
});

export default defineConfig({
  testDir: './e2e',
  use: { headless: true },
  webServer: [serveRepoRoot(8123), serveRepoRoot(8124)],
});
