// Run against a --field-preview directory served over HTTP.
import assert from "node:assert/strict";
import { chromium } from "playwright";
import { chromiumLaunchOptions } from "../../tools/playwright_portable_browser.mjs";

const browser = await chromium.launch(chromiumLaunchOptions({ headless: true }));
try {
  const page = await browser.newPage({ viewport: { width: 864, height: 486 } });
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  page.on("websocket", () => errors.push("unexpected socket"));
  page.on("console", m => {
    if (m.type() === "error") errors.push(m.text());
  });
  await page.goto(process.argv[2] || "http://127.0.0.1:8080/");
  await page.waitForFunction(() => window.Module?.soloStats?.ticks >= 3, null, { timeout: 120000 });
  const before = await page.evaluate(() => {
    const equipment = [1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 14];
    const reserves = [6, 6, 6, 8, 11, 2, 3, 4, 5, 9, 14, 14];
    return {
      items: [...equipment.map(i => Module._wyd_solo_item(0, i, i)),
              ...reserves.map((slot, i) => Module._wyd_solo_item(1, i + 5, slot))],
      fixture: Module._wyd_field_debug_fixture_used(),
      position: [Math.floor(Module._wyd_field_myhuman_x()), Math.floor(Module._wyd_field_myhuman_y())],
      hp: Module._wyd_field_myhuman_hp(), ...Module.soloStats,
    };
  });
  assert.equal(before.fixture, 0);
  assert.deepEqual([before.x, before.y], [1122, 3800]);
  assert.deepEqual(before.position, [before.x, before.y]);
  assert.ok(before.hp > 0 && before.mobs > 0 && before.received > 1);
  assert.ok(before.items.every(id => id > 0), "client rejected gear " + before.items);
  // The dungeon generator places the Demon Lord on the same tile each run.
  // Use normal pointer events and read the HP from the server packet on screen.
  const health = id => page.evaluate(id => {
    for (let i = 0; i < Module._wyd_field_visible_human_count(); i++)
      if (Module._wyd_field_visible_human_id(i) === id) return Module._wyd_field_visible_human_hp(i);
    return 0;
  }, id);
  let damage = 0;
  for (const [x, y] of [[536,149], [540,174], [535,208], [505,168], [488,201], [557,142]]) {
    await page.mouse.move(x, y);
    await page.waitForTimeout(300);
    const id = await page.evaluate(() => Module._wyd_field_mouse_over_human_id());
    if (id < 1000 || id > 32000) continue;
    const hp = await health(id);
    if (!hp) continue;
    await page.mouse.click(x, y, { delay: 250 });
    await page.waitForTimeout(1200);
    const after = await health(id);
    if (after > 0 && after < hp) {
      damage = hp - after;
      break;
    }
  }
  assert.ok(damage, "no visible damage after clicking a dungeon NPC");
  for (const index of [1,2,3,4,5,0]) {
    const previous = await page.evaluate(() => Module.soloStats.x);
    await page.locator("#solo-menu summary").click();
    await page.locator("#solo-routes button").nth(index).click();
    await page.waitForFunction(oldX => Module.soloStats.x !== oldX &&
      Math.floor(Module._wyd_field_myhuman_x()) === Module.soloStats.x &&
      Math.floor(Module._wyd_field_myhuman_y()) === Module.soloStats.y, previous, { timeout: 15000 });
    await page.waitForTimeout(650);
  }
  const end = await page.evaluate(() => ({
    ...Module.soloStats, gl: Module._wyd_d3d9_gl_error_total(),
  }));
  assert.ok(end.sent && end.received > before.received && end.ticks > before.ticks);
  assert.deepEqual([end.x,end.y,end.gl],[1122,3800,0]);
  assert.deepEqual(errors, []);
  console.log({damage, equipmentChecks: before.items.length, ...end});
} finally {
  await browser.close();
}
