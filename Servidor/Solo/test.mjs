import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";

const dir = fileURLToPath(new URL("../../webclient/client-wasm/build/solo/", import.meta.url));
process.chdir(dir);
const { default: createTMSrv } = await import("../../webclient/client-wasm/build/solo/tmsrv.mjs");
const server = await createTMSrv({ print() {} });
const hero = server._solo_start();
assert.ok(hero, "TMSrv rejected the world or the character");
const data = new DataView(server.HEAPU8.buffer, hero, 1056);
assert.equal(data.getUint8(20), 0); // TransKnight
assert.equal(data.getUint16(44, true), 199); // displayed level 200
assert.deepEqual([76, 78, 80, 82].map(i => data.getUint16(i, true)), [2000, 4, 2913, 1500]);
assert.deepEqual([84, 86, 88, 90].map(i => data.getUint16(i, true)), [200, 200, 255, 200]);
const learned = data.getUint32(796, true);
assert.equal(learned & 0x808080, 1 << 15); // only Critical Armor
for (const index of [812,813,814,815, ...Array.from({length: 16}, (_,i) => 1040+i)]) {
  const id = data.getUint8(index);
  assert.ok(id === 255 || (id < 24 && learned & (1 << id)), 'unlearned shortcut ' + id);
}
const item = (bag, slot) => server._solo_item(bag, slot) & 65535;
const send = (type, size, fill) => {
  const offset = server._solo_inbox();
  const buf = new DataView(server.HEAPU8.buffer, offset, size);
  new Uint8Array(buf.buffer, offset, size).fill(0);
  buf.setUint16(4, type, true);
  fill(buf);
  assert.equal(server._solo_send(size), type);
  server._solo_drain();
};
server._solo_drain();
const slots = [6, 6, 6, 8, 11, 2, 3, 4, 5, 9, 14, 14];
for (const [i, slot] of slots.entries()) {
  const index = 5 + i;
  const before = item(0, slot), replacement = item(1, index);
  assert.ok(before && replacement && before !== replacement);
  const swap = () => send(0x376, 18, buf => {
    buf.setUint8(12, 1);
    buf.setUint8(13, index);
    buf.setUint8(15, slot);
  });
  swap();
  assert.equal(item(0, slot), replacement, 'equip reserve ' + index);
  assert.equal(item(1, index), before);
  swap();
  assert.equal(item(0, slot), before, 'restore slot ' + slot);
}
for (const index of [0, 1]) {
  if (index) await new Promise(resolve => setTimeout(resolve, 1500));
  send(0x373, 36, buf => {
    buf.setInt32(12, 1, true);
    buf.setInt32(16, index, true);
  });
  assert.equal(server._solo_item(1, index) >>> 16, 119, 'use potion ' + index);
}
console.log("TMSrv confirmed 12 equipment swaps, their reversals, HP and MP potions.");
