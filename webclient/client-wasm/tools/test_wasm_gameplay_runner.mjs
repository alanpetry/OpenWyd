import assert from "node:assert/strict";
import test from "node:test";
import {
  buildHarnessUrl,
  classifyFatalConsole,
  coveredPortalPickAdjustment,
  fieldReady,
  GameplayCatalog,
  interactionTargets,
  INPUT_MESSAGES,
  movementObserved,
  movementRouteObserved,
  parseArguments,
  PersistentGameplayRunner,
  primaryMessageBox,
  portalPickIsSafe,
  portalProjectionIsStable,
  portalRegionContains,
  readSnapshot,
  selectionCandidatePoints,
  shouldCapture,
  targetHitCandidatePoints,
  targetInteractionObserved,
  teleportObserved,
  tickWithYield,
  visibleControlCoversPoint,
} from "./wasm_gameplay_runner.mjs";

test("harness URL fixes the real 800x600 SelectServer flow", () => {
  const value = buildHarnessUrl({
    url: "http://127.0.0.1:8877/harness.html",
    socketProxy: "ws://127.0.0.1:8282/",
    host: "127.0.0.1",
    account: "GP USER",
    password: "a&b",
  });
  const url = new URL(value);
  assert.equal(url.searchParams.get("screen"), "selectserver");
  assert.equal(url.searchParams.get("state"), "7");
  assert.equal(url.searchParams.get("logical"), "800x600");
  assert.equal(url.searchParams.get("fieldMode"), "real");
  assert.equal(url.searchParams.get("autostart"), "0");
  assert.equal(url.searchParams.get("socketProxy"), "ws://127.0.0.1:8282/");
  assert.equal(url.searchParams.get("account"), "GP USER");
  assert.equal(url.searchParams.get("password"), "a&b");
});

test("argument parser keeps gameplay defaults and reads explicit credentials", () => {
  const options = parseArguments([
    "--account", "ACCOUNT2",
    "--password", "secret",
    "--repeat", "2",
    "--prepare-chat", "/gm /teleport 2100 1600",
    "--prepare-chat-max-ticks", "77",
    "--headed",
  ]);
  assert.equal(options.account, "ACCOUNT2");
  assert.equal(options.password, "secret");
  assert.equal(options.repeat, 2);
  assert.equal(options.prepareChat, "/gm /teleport 2100 1600");
  assert.equal(options.prepareChatMaxTicks, 77);
  assert.equal(options.headless, false);
  assert.equal(options.scenario, "city-portal");
  assert.equal(options.characterName, "HTWASM");
});

test("Field preparation types through WM_CHAR and waits for the real server destination", async () => {
  const runner = new PersistentGameplayRunner({
    prepareChatCooldownTicks: 1,
    prepareChatMaxTicks: 3,
    prepareChatSettleTicks: 0,
  });
  const inputPayloads = [];
  const readyField = {
    debugFixtureUsed: 0,
    criticalError: 0,
    initialized: 1,
    hasGround: 1,
    hasMyHuman: 1,
    myHumanX: 2092.5,
    myHumanY: 2099.5,
  };
  const before = {
    fakeTime: 10000,
    gameState: 0,
    field: readyField,
    socket: { bytesSent: 100, lastSentOpcode: 0, lastRecvOpcode: 0 },
  };
  const after = {
    fakeTime: 10200,
    gameState: 0,
    field: { ...readyField, myHumanX: 2100.5, myHumanY: 1600.5 },
    socket: { bytesSent: 204, lastSentOpcode: 0x3a0, lastRecvOpcode: 0x36c },
  };
  const snapshots = [before, after];
  runner.tick = async () => snapshots.shift();
  const session = {
    page: {
      async evaluate(_callback, payload) {
        inputPayloads.push(payload);
        return payload.codes.map(() => 1);
      },
    },
  };
  const command = "/gm /teleport 2100 1600";
  const result = await runner.sendFieldChatCommand(session, command, before);
  assert.equal(inputPayloads.length, 1);
  assert.equal(inputPayloads[0].message, INPUT_MESSAGES.CHAR);
  assert.deepEqual(inputPayloads[0].codes, [
    0x0d,
    ...Array.from(command, (character) => character.charCodeAt(0)),
    0x0d,
  ]);
  assert.equal(result.evidence.destinationObserved, true);
  assert.deepEqual(result.evidence.expectedDestination, { x: 2100, y: 1600 });
  assert.equal(result.snapshot.field.myHumanX, 2100.5);
});

test("one tick evaluation is followed by an event-loop yield", async () => {
  const order = [];
  const page = {
    async evaluate(_callback, delta) {
      order.push(`tick:${delta}`);
      return 17;
    },
    async waitForTimeout(delay) {
      order.push(`yield:${delay}`);
    },
  };
  assert.equal(await tickWithYield(page, { tickMs: 100, yieldMs: 7 }), 17);
  assert.deepEqual(order, ["tick:100", "yield:7"]);
});

test("official click separates move, down, and up with one tick and yield each", async () => {
  const order = [];
  const runner = new PersistentGameplayRunner();
  runner.tick = async (_session, stage) => {
    order.push(`tick:${stage}`);
    return { stage };
  };
  const session = {
    page: {
      async evaluate(_callback, payload) {
        order.push(`mouse:${payload.message}:${payload.wParam}`);
        return 1;
      },
    },
  };
  const result = await runner.clickClient(session, 381, 154, "portal-click");
  assert.deepEqual(order, [
    `mouse:${INPUT_MESSAGES.MOUSE_MOVE}:0`,
    "tick:portal-click:move",
    `mouse:${INPUT_MESSAGES.LEFT_DOWN}:1`,
    "tick:portal-click:down",
    `mouse:${INPUT_MESSAGES.LEFT_UP}:0`,
    "tick:portal-click:up",
  ]);
  assert.deepEqual(result, { stage: "portal-click:up" });
});

test("ground pick waits for the real Field camera projection to settle", async () => {
  const runner = new PersistentGameplayRunner();
  const snapshot = {
    field: {
      myHumanX: 100,
      myHumanY: 200,
    },
  };
  const session = {
    page: {
      locator() {
        return {
          async evaluate() {
            return { width: 800, height: 600 };
          },
        };
      },
    },
  };
  let pickCalls = 0;
  let settleTicks = 0;
  runner.readGroundPickAt = async (_page, screenX, screenY) => {
    pickCalls += 1;
    if (pickCalls <= 8) return null;
    return {
      screenX,
      screenY,
      worldX: 110,
      worldY: 200,
      distance: 10,
    };
  };
  runner.tick = async () => {
    settleTicks += 1;
    return snapshot;
  };
  runner.dispatchMouse = async () => snapshot;
  runner.inspectMovedPointControl = async () => ({ coveringControl: null });

  const result = await runner.prepareSafeGroundClick(session, snapshot);
  assert.equal(settleTicks, 1);
  assert.equal(result.pick.worldX, 110);
  assert.equal(result.attempts.at(-1).cameraAttempt, 1);
  assert.equal(result.attempts.at(-1).safe, true);
});

test("portal click rejects a stale post-move probe and presses without a second move", async () => {
  const order = [];
  const runner = new PersistentGameplayRunner();
  const region = { minX: 2116, maxX: 2119.999, minY: 2100, maxY: 2103.999 };
  const initial = {
    screenX: 300,
    screenY: 150,
    worldX: 2117.5,
    worldY: 2101.5,
    distance: 0,
  };
  const refreshed = {
    screenX: 320,
    screenY: 160,
    worldX: 2117.4,
    worldY: 2101.4,
    distance: Math.hypot(0.1, 0.1),
  };
  const postMovePicks = [
    {
      screenX: 300,
      screenY: 150,
      worldX: 2117.5,
      worldY: 2090,
      distance: 11.5,
    },
    {
      screenX: 320,
      screenY: 160,
      worldX: 2117.45,
      worldY: 2101.45,
      distance: Math.hypot(0.05, 0.05),
    },
  ];
  runner.dispatchMouse = async (_session, message, x, y) => {
    order.push(`mouse:${message}:${x},${y}`);
    return {
      controls: { lastMouseFlags: message, lastMouseId: 0 },
      field: {},
    };
  };
  runner.readGroundPickAt = async (_page, x, y) => {
    order.push(`probe:${x},${y}`);
    return postMovePicks.shift();
  };
  runner.inspectMovedPointControl = async () => ({
    processedByCurrentMove: false,
    processedControl: null,
    coveringControl: null,
  });
  runner.findPortalGroundPick = async () => {
    order.push("find");
    return refreshed;
  };
  const result = await runner.clickStablePortal(
    {
      page: {
        async evaluate() {
          return {
            controls: { lastMouseFlags: INPUT_MESSAGES.MOUSE_MOVE, lastMouseId: 0 },
            field: {},
          };
        },
      },
    },
    initial,
    2117.5,
    2101.5,
    region,
    "portal",
  );
  assert.deepEqual(order, [
    `mouse:${INPUT_MESSAGES.MOUSE_MOVE}:300,150`,
    "probe:300,150",
    "find",
    `mouse:${INPUT_MESSAGES.MOUSE_MOVE}:320,160`,
    "probe:320,160",
    `mouse:${INPUT_MESSAGES.LEFT_DOWN}:320,160`,
    `mouse:${INPUT_MESSAGES.LEFT_UP}:320,160`,
  ]);
  assert.equal(result.evidence.length, 2);
  assert.equal(result.evidence[0].stable, false);
  assert.ok(result.evidence[0].projectionDelta > 10);
  assert.equal(result.evidence[1].stable, true);
  assert.equal(result.pick.worldX, 2117.45);
  assert.equal(result.pick.worldY, 2101.45);
});

test("field readiness requires server state and rejects a fixture", () => {
  const ready = {
    gameState: 0,
    field: {
      debugFixtureUsed: 0,
      criticalError: 0,
      initialized: 1,
      hasGround: 1,
      hasMyHuman: 1,
    },
  };
  assert.equal(fieldReady(ready), true);
  assert.equal(fieldReady({ ...ready, field: { ...ready.field, debugFixtureUsed: 1 } }), false);
  assert.equal(fieldReady({ ...ready, field: { ...ready.field, criticalError: 1 } }), false);
});

test("snapshot refreshes visible humans before reading their slots", async () => {
  const calls = [];
  let humans = [{ id: 77, x: 1, y: 2 }];
  const module = new Proxy({}, {
    get(_target, name) {
      if (name === "_wyd_field_visible_human_count") {
        return () => {
          calls.push("count");
          humans = [
            { id: 101, x: 11, y: 12 },
            { id: 102, x: 21, y: 22 },
          ];
          return humans.length;
        };
      }
      if (name === "_wyd_field_visible_human_limit") return () => 64;
      if (name === "_wyd_field_visible_human_id") {
        return (index) => {
          calls.push(`id:${index}`);
          return humans[index]?.id || 0;
        };
      }
      if (name === "_wyd_field_visible_human_x") return (index) => humans[index]?.x || 0;
      if (name === "_wyd_field_visible_human_y") return (index) => humans[index]?.y || 0;
      return () => null;
    },
  });
  const previousWindow = globalThis.window;
  globalThis.window = { Module: module };
  try {
    const snapshot = await readSnapshot({
      async evaluate(callback) {
        return callback();
      },
    });
    assert.equal(snapshot.field.visibleHumanCount, 2);
    assert.deepEqual(
      snapshot.field.visibleHumans.map(({ id, x, y }) => ({ id, x, y })),
      [
        { id: 101, x: 11, y: 12 },
        { id: 102, x: 21, y: 22 },
      ],
    );
    assert.ok(calls.indexOf("count") < calls.indexOf("id:0"));
  } finally {
    if (previousWindow === undefined) delete globalThis.window;
    else globalThis.window = previousWindow;
  }
});

test("movement proof requires position and exposes route targeting", () => {
  const before = {
    gameState: 0,
    field: {
      myHumanX: 100,
      myHumanY: 200,
      moving: 0,
      progressRate: 0,
      lastRouteIndex: 0,
      maxRouteIndex: 0,
      targetX: 100,
      targetY: 200,
      moveToX: 100,
      moveToY: 200,
    },
  };
  const after = {
    gameState: 0,
    field: {
      ...before.field,
      myHumanX: 103,
      moving: 1,
      maxRouteIndex: 7,
      targetX: 110,
      targetY: 205,
    },
  };
  assert.equal(movementObserved(before, after), true);
  assert.equal(
    movementRouteObserved(before, after, { worldX: 110, worldY: 205 }),
    true,
  );
});

test("interaction target list excludes only the player and prefers live nearby humans", () => {
  const targets = interactionTargets({
    field: {
      myHumanId: 10,
      myHumanX: 100,
      myHumanY: 100,
      visibleHumans: [
        { id: 10, x: 100, y: 100, hp: 100 },
        { id: 30, x: 101, y: 100, hp: 0 },
        { id: 20, x: 104, y: 103, hp: 50 },
      ],
    },
  });
  assert.deepEqual(targets.map(({ id }) => id), [20, 30]);
  assert.equal(targetInteractionObserved(
    { socket: { bytesSent: 100 } },
    { gameState: 0, field: { attackDestId: 20 }, socket: { bytesSent: 120 } },
    20,
  ), true);
  assert.equal(targetInteractionObserved(
    { socket: { bytesSent: 100 } },
    { gameState: 0, field: { attackDestId: 0 }, socket: { bytesSent: 120 } },
    20,
  ), false);
});

test("target hit candidates scan upward from the official ground projection", () => {
  const points = targetHitCandidatePoints({ screenX: 400, screenY: 300 });
  assert.deepEqual(points[0], { x: 400, y: 282, dx: 0, dy: -18 });
  assert.ok(points.some(({ x, y }) => x === 416 && y === 212));
  assert.ok(points.every(({ x, y }) => x > 0 && x < 800 && y > 0 && y < 600));
});

test("ground-click accepts the action acknowledgement when 0x291 masks the sent opcode", async () => {
  const runner = new PersistentGameplayRunner({ movementMaxTicks: 3 });
  runner.capture = async () => null;
  const before = {
    gameState: 0,
    field: {
      debugFixtureUsed: 0,
      myHumanX: 100,
      myHumanY: 200,
      motion: 0,
      sentMotion: 0,
      moving: 0,
      progressRate: 0,
      lastRouteIndex: 0,
      maxRouteIndex: 0,
      targetX: 100,
      targetY: 200,
      moveToX: 100,
      moveToY: 200,
    },
    socket: { bytesSent: 100, lastSentOpcode: 0 },
  };
  const after = {
    gameState: 0,
    field: {
      ...before.field,
      myHumanX: 103,
      moving: 1,
      progressRate: 0.25,
      maxRouteIndex: 8,
      targetX: 115,
      targetY: 207,
      moveToX: 115,
      moveToY: 207,
    },
    socket: {
      bytesSent: 168,
      lastSentOpcode: 0x291,
      lastRecvOpcode: 0x36c,
    },
  };
  runner.prepareSafeGroundClick = async () => ({
    pick: { screenX: 560, screenY: 348, worldX: 115, worldY: 207 },
    moveSnapshot: before,
    attempts: [{ safe: true }],
  });
  runner.dispatchMouse = async () => after;
  const result = await runner.runGroundClickMoveScenario(
    { page: {}, logicalTick: 4 },
    { id: "ground-click-move" },
    before,
  );
  assert.equal(result.ok, true);
  assert.equal(result.evidence.fixtureFree, true);
  assert.equal(result.evidence.routeObserved, true);
  assert.equal(result.evidence.positionObserved, true);
  assert.equal(result.evidence.actionOpcodeObserved, false);
  assert.equal(result.evidence.actionAcknowledged, true);
  assert.deepEqual(result.evidence.opcodesSent, [0x291]);
});

test("target interaction skips explicitly only when no other human is visible", async () => {
  const runner = new PersistentGameplayRunner({ interactionMaxTicks: 4 });
  runner.capture = async () => null;
  const snapshot = {
    gameState: 0,
    field: {
      debugFixtureUsed: 0,
      myHumanId: 10,
      myHumanX: 100,
      myHumanY: 100,
      visibleHumanCount: 1,
      visibleHumans: [{ id: 10, x: 100, y: 100, hp: 100 }],
    },
  };
  let discoveryTicks = 0;
  runner.tick = async () => {
    discoveryTicks += 1;
    return snapshot;
  };
  const result = await runner.runTargetInteractionScenario(
    { page: {}, logicalTick: 2 },
    { id: "target-interaction" },
    snapshot,
  );
  assert.equal(result.ok, true);
  assert.equal(result.skipped, true);
  assert.equal(result.skipReason, "no-visible-human-other-than-player");
  assert.equal(discoveryTicks, 2);
  assert.equal(result.evidence.discoveryTicks, 2);
});

test("target interaction uses official hit id and proves attack destination plus opcode", async () => {
  const runner = new PersistentGameplayRunner({ interactionMaxTicks: 5 });
  runner.capture = async () => null;
  const target = { id: 1200, x: 106, y: 102, hp: 50, maxHp: 50, classId: 1 };
  const entry = {
    gameState: 0,
    field: {
      debugFixtureUsed: 0,
      myHumanId: 10,
      myHumanX: 100,
      myHumanY: 100,
      visibleHumanCount: 2,
      visibleHumans: [
        { id: 10, x: 100, y: 100, hp: 100 },
        target,
      ],
    },
  };
  const hitSnapshot = {
    ...entry,
    field: { ...entry.field, mouseOverHumanId: target.id, attackDestId: 0 },
    socket: { bytesSent: 100, lastSentOpcode: 0 },
  };
  const attacked = {
    ...entry,
    field: {
      ...entry.field,
      mouseOverHumanId: target.id,
      attackDestId: target.id,
    },
    socket: { bytesSent: 164, lastSentOpcode: 0x39d },
  };
  runner.findOfficialHumanHit = async () => ({
    projection: { screenX: 420, screenY: 330, worldX: target.x, worldY: target.y, distance: 0 },
    hit: { point: { x: 420, y: 290 }, snapshot: hitSnapshot },
    attempts: [{ x: 420, y: 290, mouseOverHumanId: target.id }],
    ticksUsed: 1,
  });
  runner.dispatchMouse = async () => attacked;
  const result = await runner.runTargetInteractionScenario(
    { page: {}, logicalTick: 3 },
    { id: "target-interaction" },
    entry,
  );
  assert.equal(result.ok, true);
  assert.equal(result.evidence.officialHitTestId, target.id);
  assert.equal(result.evidence.attackDestId, target.id);
  assert.deepEqual(result.evidence.attempts[0].opcodesSent, [0x39d]);
  assert.equal(result.evidence.attempts[0].attackOpcodeObserved, true);
});

test("runOne dispatches movement and target scenarios", async () => {
  for (const [scenarioId, expectedMethod] of [
    ["ground-click-move", "ground"],
    ["target-interaction", "target"],
  ]) {
    const calls = [];
    const runner = new PersistentGameplayRunner();
    let closed = false;
    runner.createSession = async () => ({
      page: {
        isClosed: () => closed,
        async evaluate() {},
        async close() {
          closed = true;
        },
      },
      logicalTick: 0,
      ring: [],
      fatalEvents: [],
      browserEvents: [],
      lastPresent: null,
    });
    runner.writeProgress = async () => {};
    runner.initializeClient = async () => {};
    runner.realLogin = async () => ({});
    runner.unlockCharacterAccount = async () => ({ required: false, unlocked: true });
    runner.selectCharacter = async () => ({});
    runner.enterField = async () => ({
      gameState: 0,
      field: { debugFixtureUsed: 0 },
    });
    runner.runTeleportScenario = async () => {
      calls.push("teleport");
      return { ok: true, scenarioId };
    };
    runner.runGroundClickMoveScenario = async () => {
      calls.push("ground");
      return { ok: true, scenarioId };
    };
    runner.runTargetInteractionScenario = async () => {
      calls.push("target");
      return { ok: true, scenarioId };
    };
    const result = await runner.runOne({ id: scenarioId }, 1);
    assert.equal(result.ok, true);
    assert.deepEqual(calls, [expectedMethod]);
  }
});

test("teleport completion accepts movement, map change, or completed protocol", () => {
  const before = {
    gameState: 0,
    field: { myHumanX: 100, myHumanY: 200, mapX: 0, mapY: 0 },
  };
  assert.equal(teleportObserved(before, {
    gameState: 0,
    field: { myHumanX: 120, myHumanY: 200, mapX: 0, mapY: 0 },
  }), true);
  assert.equal(teleportObserved(before, {
    gameState: 0,
    field: { myHumanX: 100, myHumanY: 200, mapX: 1, mapY: 0 },
  }), true);
  assert.equal(teleportObserved(before, before, {
    useItemSent: true,
    serverActivityAfterUse: true,
  }), true);
  assert.equal(teleportObserved(before, before, {
    useItemSent: true,
    serverActivityAfterUse: false,
  }), false);
});

test("city portal region matches the official 2116/2100 aligned cells", () => {
  const region = { minX: 2116, maxX: 2119.999, minY: 2100, maxY: 2103.999 };
  assert.equal(portalRegionContains(region, 2116, 2100), true);
  assert.equal(portalRegionContains(region, 2119.5, 2103.5), true);
  assert.equal(portalRegionContains(region, 2115.999, 2101), false);
  assert.equal(portalRegionContains(region, 2117, 2104), false);
});

test("portal confirmation reads the primary message box instead of duplicate control id 4617", () => {
  const popup = primaryMessageBox({
    field: {
      messageBoxVisible: 1,
      messageBoxMessage: 16,
    },
  });
  assert.deepEqual(popup, {
    id: 4617,
    visible: 1,
    message: 16,
  });
});

test("portal pick must be below top UI and outside a visible control", () => {
  const topPanel = {
    exists: 1,
    visible: 1,
    x: 300,
    y: 20,
    width: 200,
    height: 100,
  };
  assert.equal(visibleControlCoversPoint(topPanel, 381, 54), true);
  assert.equal(portalPickIsSafe({ screenX: 381, screenY: 54 }, topPanel), false);
  assert.equal(visibleControlCoversPoint(topPanel, 381, 154), false);
  assert.equal(portalPickIsSafe({ screenX: 381, screenY: 154 }, topPanel), true);
  assert.equal(portalPickIsSafe({ screenX: 381, screenY: 100 }, null), false);
  assert.equal(portalProjectionIsStable(
    { screenX: 381, screenY: 154, worldX: 2117.5, worldY: 2101.5 },
    { screenX: 381, screenY: 154, worldX: 2117.55, worldY: 2101.45 },
    2117.5,
    2101.5,
    { minX: 2116, maxX: 2119.999, minY: 2100, maxY: 2103.999 },
    null,
  ), true);
});

test("covered portal pick builds y=150 clearance before a small horizontal step", () => {
  const leftBar = {
    exists: 1,
    visible: 1,
    x: 0,
    y: 0,
    width: 96,
    height: 298,
  };
  assert.deepEqual(
    coveredPortalPickAdjustment({ screenX: 21, screenY: 109 }, leftBar, -1),
    {
      dx: 0,
      dy: -40,
      reason: "build-vertical-clearance-before-horizontal",
    },
  );
  assert.deepEqual(
    coveredPortalPickAdjustment({ screenX: 21, screenY: 150 }, leftBar, -1),
    {
      dx: 40,
      dy: 0,
      reason: "small-horizontal-step-off-visible-control",
    },
  );
  assert.equal(
    coveredPortalPickAdjustment({ screenX: 120, screenY: 150 }, leftBar, -1),
    null,
  );
});

test("selection scan uses the validated 20-attempt tape", () => {
  const first = selectionCandidatePoints();
  const second = selectionCandidatePoints();
  assert.deepEqual(first, second);
  assert.equal(first.length, 20);
  assert.deepEqual({ x: first[0].x, y: first[0].y }, { x: 128, y: 380 });
  assert.deepEqual(
    first.slice(0, 9).map(({ x, y }) => [x, y]),
    [
      [128, 380], [285, 380], [452, 380], [616, 380],
      [294, 325], [453, 325], [504, 281], [347, 281], [310, 382],
    ],
  );
  assert.ok(first.every(({ x, y }) => x > 0 && x < 800 && y > 0 && y < 600));
});

test("only checkpoints and failures produce captures", () => {
  assert.equal(shouldCapture("checkpoint"), true);
  assert.equal(shouldCapture("failure"), true);
  assert.equal(shouldCapture("tick"), false);
  assert.equal(shouldCapture("input"), false);
});

test("console errors and page errors are fatal", () => {
  assert.equal(classifyFatalConsole("warning", "deprecated"), false);
  assert.equal(classifyFatalConsole("error", "shader failed"), true);
  assert.equal(classifyFatalConsole("pageerror", "boom"), true);
  assert.equal(classifyFatalConsole("error", "favicon.ico missing"), false);
  assert.equal(classifyFatalConsole(
    "error",
    "Failed to load resource",
    { url: "http://127.0.0.1/favicon.ico" },
  ), false);
});

test("WASM-GP catalog deduplicates signatures and assigns stable bug IDs", () => {
  const catalog = new GameplayCatalog("unit-run", "2026-01-01T00:00:00.000Z");
  const first = catalog.addIssue({ kind: "bug", stage: "field", message: "one", gameState: 0 });
  const duplicate = catalog.addIssue({ kind: "bug", stage: "field", message: "two", gameState: 0 });
  const blocker = catalog.addIssue({
    kind: "blocker",
    code: "WASM-GP-BLOCKER-X",
    stage: "login",
    message: "blocked",
  });
  assert.equal(first.code, "WASM-GP-0001");
  assert.equal(duplicate, first);
  assert.equal(first.occurrences, 2);
  assert.equal(blocker.code, "WASM-GP-BLOCKER-X");
  assert.equal(catalog.document.schema, "WASM-GP");
  assert.equal(catalog.document.issues.length, 2);
});

test("runner launches Chromium and creates its context only once", async () => {
  let launches = 0;
  let contexts = 0;
  const fakeContext = {
    async close() {},
  };
  const fakeBrowser = {
    async newContext(options) {
      contexts += 1;
      assert.deepEqual(options.viewport, { width: 800, height: 600 });
      return fakeContext;
    },
    async close() {},
  };
  const browserType = {
    async launch() {
      launches += 1;
      return fakeBrowser;
    },
  };
  const runner = new PersistentGameplayRunner(
    { artifactsRoot: "artifacts/openwyd_compare/wasm-gameplay-unit" },
    { browserType, launchOptions: (value) => value },
  );
  try {
    await runner.start("unit-persistent");
    await runner.start("ignored-second-id");
    assert.equal(launches, 1);
    assert.equal(contexts, 1);
    assert.equal(runner.catalog.document.runtime.browserLaunches, 1);
    assert.equal(runner.catalog.document.runtime.contextsCreated, 1);
  } finally {
    await runner.close();
  }
});
