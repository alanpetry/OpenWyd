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
  // An NPC can cross the cursor between mousemove and mousedown. Step the
  // real client/server pair while picking, then wait for the target's HP packet.
  await page.evaluate(() => window.stopAutoTick());
  const readTarget = id => page.evaluate(id => {
    if (window.tickClient(true, true) < 0) throw Error("Field tick failed");
    const target = id ?? Module._wyd_field_mouse_over_human_id();
    if (target < 1000 || target > 32000) return null;
    for (let i = 0; i < Module._wyd_field_visible_human_count(); i++) {
      if (Module._wyd_field_visible_human_id(i) === target)
        return { id: target, hp: Module._wyd_field_visible_human_hp(i) };
    }
    return null;
  }, id);
  let damage = 0;
  const attempts = [];
  for (const [x, y] of [[536,149], [540,174], [535,208], [505,168], [488,201],
                        [557,142], [470,218], [438,192], [480,260], [392,227]]) {
    await page.mouse.move(x, y);
    const target = await readTarget();
    if (!target?.hp) continue;
    attempts.push(target);
    await page.mouse.down();
    let current = await readTarget(target.id);
    await page.mouse.up();
    const deadline = Date.now() + 3500;
    while (current && current.hp >= target.hp && Date.now() < deadline) {
      await page.waitForTimeout(50);
      current = await readTarget(target.id);
    }
    if (current?.hp > 0 && current.hp < target.hp) {
      damage = target.hp - current.hp;
      break;
    }
  }
  assert.ok(damage, "no visible damage after clicking " + JSON.stringify(attempts));
  await page.evaluate(() => window.startAutoTick());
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
