import { defineConfig } from '@playwright/test';

const serve_repo_root = (port: number) => ({
  command: `python3 -m http.server ${port} --bind 127.0.0.1`,
  port,
  reuseExistingServer: false,
});

export default defineConfig({
  testDir: './e2e',
  use: { headless: true },
  webServer: [serve_repo_root(8123), serve_repo_root(8124)],
});
