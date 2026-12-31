import { test, expect } from '@playwright/test';

test('handlers receive keyboard, mouse and form event data in the browser', async ({ page }) => {
  await page.goto('http://127.0.0.1:8124/e2e/event_data.html');
  await page.waitForFunction(() => (globalThis as any).__wasmDone === true, null, {
    timeout: 15000,
  });

  await page.locator('#key-input').focus();
  await page.keyboard.press('Shift+A');
  await expect(page.locator('#key-result')).toHaveText(
    'key=A;code=KeyA;repeat=0;shift=1;ctrl=0;alt=0;meta=0',
  );

  await page.locator('#click-target').click();
  await expect(page.locator('#click-result')).toHaveText(
    /^button=0;buttons=0;client_x=[0-9.]+;client_y=[0-9.]+;page_x=[0-9.]+;page_y=[0-9.]+$/,
  );

  await page.locator('#check-target').click();
  await expect(page.locator('#check-result')).toHaveText('checked=1');
  await page.locator('#check-target').click();
  await expect(page.locator('#check-result')).toHaveText('checked=0');

  await page.locator('#select-target').selectOption('beta');
  await expect(page.locator('#select-result')).toHaveText('selected_index=1;value=beta');

  await page.locator('#file-target').setInputFiles([
    { name: 'one.txt', mimeType: 'text/plain', buffer: Buffer.from('1') },
    { name: 'two.txt', mimeType: 'text/plain', buffer: Buffer.from('2') },
  ]);
  await expect(page.locator('#files-result')).toHaveText('files=one.txt,two.txt');
});
