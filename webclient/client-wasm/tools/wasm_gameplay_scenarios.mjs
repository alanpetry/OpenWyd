export const WASM_GAMEPLAY_CATALOG_SCHEMA = "WASM-GP";
export const WASM_GAMEPLAY_CATALOG_VERSION = 1;

export const GAMEPLAY_SCENARIOS = Object.freeze([
  Object.freeze({
    id: "city-portal",
    title: "Field real: portal físico de cidade",
    trigger: Object.freeze({
      kind: "ground-click",
      targetRegion: Object.freeze({
        minX: 2116,
        maxX: 2119.999,
        minY: 2100,
        maxY: 2103.999,
      }),
    }),
    protocol: Object.freeze({
      requestTeleportOpcode: 656,
      expectedDestination: Object.freeze({ x: 1046, y: 1726 }),
      field2State: 9,
    }),
    checkpoints: Object.freeze(["field-entry", "city-portal-complete"]),
  }),
  Object.freeze({
    id: "teleport-f11",
    title: "Field real: teleporte pelo atalho oficial F11",
    trigger: Object.freeze({
      kind: "key",
      virtualKey: 0x7a,
      name: "VK_F11",
    }),
    protocol: Object.freeze({
      delayStartOpcode: 942,
      useItemOpcode: 0x373,
      countdownMs: 5000,
    }),
    checkpoints: Object.freeze(["field-entry", "teleport-complete"]),
  }),
  Object.freeze({
    id: "ground-click-move",
    title: "Field real: movimento pelo clique oficial no terreno",
    trigger: Object.freeze({
      kind: "mouse-ground-click",
    }),
    checkpoints: Object.freeze(["field-entry", "movement-observed"]),
  }),
  Object.freeze({
    id: "target-interaction",
    title: "Field real: seleção/ataque por hit-test oficial",
    trigger: Object.freeze({
      kind: "mouse-human-hit-test",
    }),
    optionalWhenNoTarget: true,
    checkpoints: Object.freeze(["field-entry", "target-interaction-observed"]),
  }),
]);

export function findGameplayScenario(id) {
  return GAMEPLAY_SCENARIOS.find((scenario) => scenario.id === id) || null;
}
