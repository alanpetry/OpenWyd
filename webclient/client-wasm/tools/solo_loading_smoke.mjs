// Run against a packaged --field-preview site. All cache changes are confined
// to a disposable browser context, never the developer's own Chrome profile.
import assert from "node:assert/strict";
import { chromium } from "../../node_modules/playwright/index.mjs";
import { chromiumLaunchOptions } from "../../tools/playwright_portable_browser.mjs";

const url = process.argv[2] || "http://127.0.0.1:8080/";
const browser = await chromium.launch(chromiumLaunchOptions({ headless: true }));
try {
  const page = await browser.newPage({ viewport: { width: 900, height: 540 } });
  page.setDefaultTimeout(90000);
  let downloads = 0;
  page.on("request", request => {
    if (/openwyd_assets\..+\.data/.test(request.url())) downloads++;
  });
  await page.addInitScript(() => {
    window.samples = [];
    const observer = new MutationObserver(() => {
      const bar = document.querySelector("#loading-progress");
      if (!bar) return;
      const percent = +bar.getAttribute("aria-valuenow");
      const stage = document.querySelector("#loading-message").textContent;
      if (percent !== samples.at(-1)?.percent || stage !== samples.at(-1)?.stage)
        samples.push({ percent, stage });
    });
    observer.observe(document, { childList: true, subtree: true, attributeFilter: ["aria-valuenow"] });
  });
  const checkBoot = async (label, cached) => {
    await page.waitForFunction(() => window.Module?.soloStats?.ticks > 0 ||
      document.querySelector("#loading-retry")?.hidden === false);
    const report = await page.evaluate(() => ({
      visible: !document.body.classList.contains("loading"),
      fromCache: Object.values(Module.preloadResults || {})[0]?.fromCache,
      samples, ticks: Module.soloStats?.ticks, url: location.href,
    }));
    const stages = [...new Set(report.samples.map(s => s.stage))];
    console.log(label, { stages, downloads, ticks: report.ticks, cached: report.fromCache });
    assert.ok(report.visible && report.ticks > 0);
    assert.equal(report.fromCache, cached);
    assert.ok(!report.url.includes("fresh="));
    assert.equal(report.samples.at(-1).percent, 100);
    assert.ok(report.samples.every((s, i, a) => !i || s.percent >= a[i - 1].percent));
    assert.ok(report.samples.some(s => s.percent > 0 && s.percent < 78));
    assert.ok(report.samples.some(s => s.percent >= 88 && s.percent < 100));
  };
  await page.goto(url);
  await checkBoot("cold", false);
  assert.equal(downloads, 1);
  await page.reload();
  await checkBoot("warm", true);
  assert.equal(downloads, 1);

  // Same byte count, bad contents. A size check alone would accept this.
  await page.evaluate(() => new Promise((resolve, reject) => {
    const open = indexedDB.open("OPENWYD_PRELOAD_CACHE");
    open.onerror = reject;
    open.onsuccess = () => {
      const db = open.result;
      const tx = db.transaction("PACKAGES", "readwrite");
      const cursor = tx.objectStore("PACKAGES").openCursor();
      cursor.onsuccess = () => {
        const block = new Uint8Array(cursor.result.value);
        block[123] ^= 1;
        cursor.result.update(block.buffer);
      };
      tx.onabort = reject;
      tx.oncomplete = () => { db.close(); resolve(); };
    };
  }));
  await page.reload();
  await checkBoot("repaired", false);
  assert.equal(downloads, 2);

  // Keep the last module pending through the full inactivity timeout. A
  // delayed response must resume the same boot without redownloading assets.
  const retry = page.locator("#loading-retry");
  let delayed;
  await page.route("**/solo.mjs*", route => { delayed = route; }, { times: 1 });
  await page.reload({ waitUntil: "domcontentloaded" });
  await retry.waitFor();
  assert.match(await page.locator("#loading-detail").innerText(), /45 segundos/);
  await delayed.continue();
  await retry.waitFor({ state: "hidden" });
  await checkBoot("resumed", true);
  assert.equal(downloads, 2);

  await page.route("**/solo.mjs*", route => route.abort(), { times: 1 });
  await page.reload();
  await retry.waitFor();
  assert.match(await page.locator("#loading-message").innerText(), /TMSrv/);
  assert.equal(downloads, 2);
  await Promise.all([page.waitForNavigation(), retry.click()]);
  await checkBoot("retry", false);
  assert.equal(downloads, 3);
} finally {
  await browser.close();
}
