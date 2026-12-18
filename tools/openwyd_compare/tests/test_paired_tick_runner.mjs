import assert from "node:assert/strict";
import {
  mkdir,
  mkdtemp,
  readFile,
  readdir,
  rm,
  utimes,
  writeFile,
} from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import test from "node:test";

import {
  applyWasmInputs,
  armPairedNetworkIngress,
  armWasmNetworkIngress,
  completePairedRun,
  createBrowserErrorMonitor,
  createPairedReleaseBarrier,
  createTargetAcceptanceTracker,
  encodeCp1252,
  executeWasmTick,
  initializePairedRun,
  nativeIngressArmCommand,
  nativeIngressStatusCommand,
  nativeInputCommand,
  nativeRandomSeedCommand,
  normalizePipePath,
  parseActionSchedule,
  parseArguments,
  parseNativeEvent,
  parseRandomSeed,
  parseRequiredTarget,
  prepareAndBootWasmClient,
  prepareArtifactDirectories,
  queryWasmNetworkIngress,
  releasePairedFrame,
  observeTargetAcceptance,
  targetAcceptanceManifest,
  unsignedFrameId,
  validateActionScheduleRange,
  waitForFreshFile,
} from "../paired_tick_runner.mjs";

function fieldTargetSnapshot(
  side,
  {
    connectResult = 1,
    criticalError = 0,
    fixture = 0,
    game = 0,
    ground = 1,
    human = 1,
    initialized = 1,
    lastError = 0,
    scene = 30000,
    socket = 1234,
  } = {},
) {
  const network = {
    connect_result: connectResult,
    last_error: lastError,
  };
  if (side === "native") network.socket = socket;
  return {
    state: {
      game,
      scene,
    },
    network,
    extensions: {
      [side]: {
        field_observation: {
          debug_fixture_used: fixture,
          initialized,
          has_ground: ground,
          has_my_human: human,
          critical_error: criticalError,
        },
      },
    },
  };
}

function fakeWasmIngress({ frameId = 17n, generation = 7, quota = 0 } = {}) {
  const low = Number(frameId & 0xffff_ffffn) >>> 0;
  const high = Number((frameId >> 32n) & 0xffff_ffffn) >>> 0;
  let active = false;
  const descriptor = {
    protocol_version: 1,
    frame_id: Number(frameId),
    quota_bytes: quota,
    attempt_count: 1,
    native: {
      generation: 5,
      available_bytes: quota,
      capacity_bytes: 4096,
      already_armed: false,
    },
    wasm: {
      generation,
      available_bytes: quota,
      capacity_bytes: 4096,
      already_armed: false,
    },
  };
  return {
    descriptor,
    exports: {
      _wyd_socket_compare_ingress_begin(frameLow, frameHigh) {
        if (frameLow !== low || frameHigh !== high || active) return 0;
        active = true;
        return 1;
      },
      _wyd_socket_compare_ingress_end(frameLow, frameHigh) {
        if (frameLow !== low || frameHigh !== high || !active) return 0;
        active = false;
        return 1;
      },
      _wyd_socket_compare_ingress_status() {
        return 1;
      },
      _wyd_socket_compare_ingress_status_active() {
        return active ? 1 : 0;
      },
      _wyd_socket_compare_ingress_status_frame_low() {
        return low;
      },
      _wyd_socket_compare_ingress_status_frame_high() {
        return high;
      },
      _wyd_socket_compare_ingress_status_arm_generation() {
        return generation;
      },
      _wyd_socket_compare_ingress_status_quota() {
        return quota;
      },
      _wyd_socket_compare_ingress_status_consumed() {
        return quota;
      },
      _wyd_socket_compare_ingress_status_remaining() {
        return 0;
      },
    },
  };
}

function fakePresentStateExports(readLatch) {
  const matrixHeap = new Float32Array(64);
  matrixHeap.set(
    [
      1, 0, 0, 0,
      0, 1, 0, 0,
      0, 0, 1, 0,
      0, 0, 0, 1,
      2, 3, 5, 7,
      11, 13, 17, 19,
      23, 29, 31, 37,
      41, 43, 47, 53,
      59, 61, 67, 71,
      73, 79, 83, 89,
      97, 101, 103, 107,
      109, 113, 127, 131,
    ],
    4,
  );
  const visibleHumans = [
    {
      id: 13001,
      x: 2101.5,
      y: 2101.5,
      hp: 280,
      maxHp: 312,
      motion: 0,
      classId: 0,
      titleProgressVisible: 0,
    },
    {
      id: 13002,
      x: 2103.5,
      y: 2100.5,
      hp: 140,
      maxHp: 220,
      motion: 4,
      classId: 1,
      titleProgressVisible: 1,
    },
  ];
  return {
    UTF8ToString(pointer) {
      return pointer === 9001 ? "TKNATIVE" : "";
    },
    _wyd_compare_present_state_sequence() {
      return readLatch().sequence;
    },
    _wyd_compare_present_game_state_valid() {
      return readLatch().gameValid;
    },
    _wyd_compare_present_game_state() {
      return readLatch().game;
    },
    _wyd_compare_present_scene_type_valid() {
      return readLatch().sceneValid;
    },
    _wyd_compare_present_scene_type() {
      return readLatch().scene;
    },
    _wyd_compare_3d_state_sequence() {
      return readLatch().threeDSequence ?? readLatch().sequence;
    },
    _wyd_compare_3d_state_valid() {
      return readLatch().threeDValid ?? 1;
    },
    _wyd_compare_3d_state_frame_serial() {
      return readLatch().threeDFrameSerial ?? 73;
    },
    _wyd_compare_3d_state_draw_serial() {
      return readLatch().threeDDrawSerial ?? 219;
    },
    _wyd_compare_3d_state_matrices() {
      return 4 * Float32Array.BYTES_PER_ELEMENT;
    },
    _wyd_compare_3d_state_matrix_value(index) {
      return matrixHeap[4 + index];
    },
    _wyd_d3d9_gl_error_total() {
      return 0;
    },
    _wyd_gdi_font_atlas_loaded() {
      return 1;
    },
    _wyd_gdi_font_atlas_textout_calls() {
      return 17;
    },
    _wyd_gdi_font_atlas_fallback_calls() {
      return 0;
    },
    _wyd_gdi_font_atlas_last_width() {
      return 3;
    },
    _wyd_gdi_font_atlas_last_alpha_hash_lo() {
      return 0x12345678;
    },
    _wyd_gdi_font_atlas_last_alpha_hash_hi() {
      return 0x9abcdef0;
    },
    _wyd_gdi_font_atlas_last_alpha_histogram(alpha) {
      return alpha === 0 ? 48 : 0;
    },
    _wyd_input_mouse_x() {
      return 453;
    },
    _wyd_input_mouse_y() {
      return 325;
    },
    _wyd_input_mouse_left_down() {
      return 1;
    },
    _wyd_input_mouse_right_down() {
      return 0;
    },
    _wyd_input_mouse_middle_down() {
      return 0;
    },
    _wyd_input_mouse_event_count() {
      return 17;
    },
    _wyd_input_mouse_last_msg() {
      return 0x0201;
    },
    _wyd_input_mouse_last_wparam() {
      return 1;
    },
    _wyd_control_last_mouse_processed_id() {
      return 66446;
    },
    _wyd_control_last_mouse_processed_flags() {
      return 0x0201;
    },
    _wyd_control_last_mouse_processed_type() {
      return 4;
    },
    _wyd_control_last_mouse_processed_x() {
      return 453;
    },
    _wyd_control_last_mouse_processed_y() {
      return 325;
    },
    _wyd_get_field_mode() {
      return 1;
    },
    _wyd_field_debug_fixture_used() {
      return 0;
    },
    _wyd_field_initialized() {
      return 1;
    },
    _wyd_field_has_ground() {
      return 1;
    },
    _wyd_field_has_my_human() {
      return 1;
    },
    _wyd_field_critical_error() {
      return 0;
    },
    _wyd_field_map_x() {
      return 2101;
    },
    _wyd_field_map_y() {
      return 2101;
    },
    _wyd_field_myhuman_x() {
      return 2101.5;
    },
    _wyd_field_myhuman_y() {
      return 2101.5;
    },
    _wyd_field_myhuman_id() {
      return 13001;
    },
    _wyd_field_myhuman_name() {
      return 9001;
    },
    _wyd_field_myhuman_hp() {
      return 280;
    },
    _wyd_field_myhuman_max_hp() {
      return 312;
    },
    _wyd_field_myhuman_class_id() {
      return 0;
    },
    _wyd_field_myhuman_attack_dest_id() {
      return 13002;
    },
    _wyd_field_myhuman_title_progress_visible() {
      return 0;
    },
    _wyd_field_mouse_over_human_id() {
      return 13002;
    },
    _wyd_field_visible_human_count() {
      return visibleHumans.length;
    },
    _wyd_field_visible_human_total() {
      return visibleHumans.length;
    },
    _wyd_field_visible_human_limit() {
      return 64;
    },
    _wyd_field_visible_human_id(index) {
      return visibleHumans[index]?.id ?? 0;
    },
    _wyd_field_visible_human_x(index) {
      return visibleHumans[index]?.x ?? 0;
    },
    _wyd_field_visible_human_y(index) {
      return visibleHumans[index]?.y ?? 0;
    },
    _wyd_field_visible_human_hp(index) {
      return visibleHumans[index]?.hp ?? 0;
    },
    _wyd_field_visible_human_max_hp(index) {
      return visibleHumans[index]?.maxHp ?? 0;
    },
    _wyd_field_visible_human_motion(index) {
      return visibleHumans[index]?.motion ?? -1;
    },
    _wyd_field_visible_human_class_id(index) {
      return visibleHumans[index]?.classId ?? -1;
    },
    _wyd_field_visible_human_title_progress_visible(index) {
      return visibleHumans[index]?.titleProgressVisible ?? 0;
    },
    _wyd_field_myhuman_motion() {
      return 0;
    },
    _wyd_field_myhuman_sent_motion() {
      return 0;
    },
    _wyd_field_myhuman_moving() {
      return 0;
    },
    _wyd_field_myhuman_progress_rate() {
      return 0;
    },
    _wyd_field_myhuman_last_route_index() {
      return 0;
    },
    _wyd_field_myhuman_max_route_index() {
      return 0;
    },
    _wyd_field_myhuman_target_x() {
      return 2101;
    },
    _wyd_field_myhuman_target_y() {
      return 2101;
    },
    _wyd_field_myhuman_move_to_x() {
      return 2101.5;
    },
    _wyd_field_myhuman_move_to_y() {
      return 2101.5;
    },
    _wyd_field_myhuman_height() {
      return 4.25;
    },
    _wyd_field_myhuman_want_height() {
      return 4.25;
    },
    _wyd_field_ground_height_under_player() {
      return 4.25;
    },
    _wyd_field_myhuman_height_delta() {
      return 0;
    },
    _wyd_field_ground_mask_under_player() {
      return 1;
    },
    _wyd_field_ground_normal_under_player_x() {
      return 0;
    },
    _wyd_field_ground_normal_under_player_y() {
      return 1;
    },
    _wyd_field_ground_normal_under_player_z() {
      return 0;
    },
    _wyd_field_weather_active() {
      return 0;
    },
    _wyd_field_rain_visible() {
      return 0;
    },
    _wyd_field_snow_visible() {
      return 0;
    },
    _wyd_field_snow2_visible() {
      return 0;
    },
    _wyd_field_object_count() {
      return 117;
    },
    _wyd_field_object_failed() {
      return 0;
    },
    _wyd_field_object_checksum_failed() {
      return 0;
    },
    _wyd_field_object_sea_count() {
      return 1;
    },
    _wyd_field_object_tree_count() {
      return 5;
    },
    _wyd_field_object_house_count() {
      return 11;
    },
    _wyd_field_object_light_count() {
      return 3;
    },
    _wyd_field_object_generic_count() {
      return 97;
    },
    _wyd_field_object_last_mask_index() {
      return 17;
    },
    _wyd_field_static_object_draws() {
      return 83;
    },
    _wyd_field_visual_total_draws() {
      return 236;
    },
    _wyd_field_visual_terrain_draws() {
      return 64;
    },
    _wyd_field_visual_ground_draws() {
      return 1;
    },
    _wyd_field_visual_water_draws() {
      return 2;
    },
    _wyd_field_visual_sky_draws() {
      return 1;
    },
    _wyd_field_visual_human_draws() {
      return 2;
    },
    _wyd_field_visual_object_draws() {
      return 83;
    },
    _wyd_field_visual_effect_draws() {
      return 12;
    },
    _wyd_field_visual_hud_draws() {
      return 71;
    },
    _wyd_field_visual_hud_art_draws() {
      return 42;
    },
  };
}

function fakeClockExports(initialTime = 0) {
  let fakeTime = initialTime >>> 0;
  return {
    _wyd_debug_set_fake_time(value) {
      fakeTime = value >>> 0;
    },
    _wyd_debug_get_time() {
      return fakeTime;
    },
  };
}

test("normalizes only local named-pipe paths", () => {
  assert.equal(
    normalizePipePath("OpenWyd.Compare.1"),
    "\\\\.\\pipe\\OpenWyd.Compare.1",
  );
  assert.equal(
    normalizePipePath("\\\\.\\pipe\\OpenWyd.Compare.2"),
    "\\\\.\\pipe\\OpenWyd.Compare.2",
  );
  assert.throws(() => normalizePipePath("bad\nname"), /line breaks/u);
});

test("artifact roots are fresh, empty, distinct, and never cleaned implicitly", async (t) => {
  const scratch = await mkdtemp(path.join(tmpdir(), "openwyd-runner-artifacts-"));
  t.after(async () => {
    await rm(scratch, { force: true, recursive: true });
  });

  const outputRoot = path.join(scratch, "paired");
  const nativeArtifacts = path.join(scratch, "native");
  const prepared = await prepareArtifactDirectories(
    outputRoot,
    nativeArtifacts,
  );
  assert.deepEqual(prepared, {
    nativeArtifacts: path.resolve(nativeArtifacts),
    outputRoot: path.resolve(outputRoot),
    wasmArtifacts: path.resolve(outputRoot, "wasm"),
  });
  assert.deepEqual(await readdir(prepared.nativeArtifacts), []);
  assert.deepEqual(await readdir(prepared.wasmArtifacts), []);

  await assert.rejects(
    prepareArtifactDirectories(outputRoot, path.join(scratch, "native-2")),
    /must be new or empty/u,
  );

  const occupiedNative = path.join(scratch, "occupied-native");
  const untouched = path.join(occupiedNative, "do-not-delete.txt");
  await mkdir(occupiedNative);
  await writeFile(untouched, "preserve me", "utf8");
  await assert.rejects(
    prepareArtifactDirectories(
      path.join(scratch, "paired-2"),
      occupiedNative,
    ),
    /must be new or empty/u,
  );
  assert.equal(await readFile(untouched, "utf8"), "preserve me");

  await assert.rejects(
    prepareArtifactDirectories(
      path.join(scratch, "overlap"),
      path.join(scratch, "overlap", "native"),
    ),
    /must not overlap/u,
  );
  await assert.rejects(
    prepareArtifactDirectories(
      path.join(scratch, "same"),
      path.join(scratch, "same"),
    ),
    /must be distinct/u,
  );
});

test("invalid action preflight leaves no running artifact manifest", async (t) => {
  const scratch = await mkdtemp(path.join(tmpdir(), "openwyd-runner-preflight-"));
  t.after(async () => {
    await rm(scratch, { force: true, recursive: true });
  });

  const actionsJson = path.join(scratch, "actions.json");
  const outputRoot = path.join(scratch, "paired");
  const nativeArtifacts = path.join(scratch, "native");
  await writeFile(
    actionsJson,
    `${JSON.stringify({
      schema: "openwyd.paired-input-actions",
      schema_version: 1,
      actions: [{ frame_id: 64, type: "mouse_move", x: 1, y: 1 }],
    })}\n`,
    "utf8",
  );

  const options = parseArguments([
    "--url",
    "http://127.0.0.1:8877/harness.html",
    "--pipe",
    "OpenWyd.Compare.Preflight",
    "--native-artifacts",
    nativeArtifacts,
    "--output",
    outputRoot,
    "--frame-start",
    "1",
    "--frame-count",
    "60",
    "--actions-json",
    actionsJson,
  ]);
  await assert.rejects(
    initializePairedRun(options),
    /action frame 64 is outside run range 1\.\.60/u,
  );
  await assert.rejects(readdir(outputRoot), { code: "ENOENT" });
  await assert.rejects(readdir(nativeArtifacts), { code: "ENOENT" });
});

test("artifact wait refuses a file older than this frame", async (t) => {
  const scratch = await mkdtemp(path.join(tmpdir(), "openwyd-runner-fresh-"));
  t.after(async () => {
    await rm(scratch, { force: true, recursive: true });
  });
  const artifact = path.join(scratch, "frame.png");
  await writeFile(artifact, "old frame");
  await utimes(artifact, new Date(1000), new Date(1000));

  await assert.rejects(
    waitForFreshFile(artifact, 60, Date.now()),
    /artifact predates this frame/u,
  );

  const notBeforeMs = Date.now() - 1000;
  await writeFile(artifact, "current frame");
  assert.equal(
    (await waitForFreshFile(artifact, 1000, notBeforeMs)).toString("utf8"),
    "current frame",
  );
});

test("parses bounded native READY and PRESENT events", () => {
  assert.deepEqual(parseNativeEvent("READY 1 42 800 600 1"), {
    kind: "READY",
    version: 1,
    pid: 42,
    width: 800,
    height: 600,
    captureEnabled: true,
  });
  assert.deepEqual(parseNativeEvent("PRESENT 7 32 0x00000000 1"), {
    kind: "PRESENT",
    frameId: 7n,
    timeMs: 32,
    captureHresult: 0,
    snapshotWritten: true,
  });
  assert.deepEqual(parseNativeEvent("INPUT_QUEUED 19 7"), {
    kind: "INPUT_QUEUED",
    inputSequence: 19n,
    frameId: 7n,
  });
  assert.deepEqual(parseNativeEvent("RANDOM_SEEDED 4294967295"), {
    kind: "RANDOM_SEEDED",
    seed: 0xffff_ffff,
  });
  assert.throws(
    () => parseNativeEvent("PRESENT 7 32 0x0 1"),
    /eight hex digits/u,
  );
  assert.throws(
    () => parseNativeEvent("READY 2 42 800 600 1"),
    /unsupported/u,
  );
});

test("network-ingress commands and events preserve uint64 frames and uint32 quotas", () => {
  const frame = (1n << 63n) + 17n;
  assert.equal(
    nativeIngressStatusCommand(frame),
    `INGRESS_STATUS 1 ${frame}`,
  );
  assert.equal(
    nativeIngressArmCommand(frame, 0xffff_ffff, 65535),
    `INGRESS_ARM 1 ${frame} 4294967295 65535`,
  );
  assert.deepEqual(
    parseNativeEvent(`INGRESS_STATUS 1 ${frame} 91 68 65536 0`),
    {
      kind: "INGRESS_STATUS",
      version: 1,
      frameId: frame,
      generation: 91,
      availableBytes: 68,
      capacityBytes: 65536,
      armed: false,
    },
  );
  assert.deepEqual(
    parseNativeEvent(`INGRESS_ARMED 1 ${frame} 91 68`),
    {
      kind: "INGRESS_ARMED",
      version: 1,
      frameId: frame,
      generation: 91,
      quotaBytes: 68,
    },
  );
  assert.deepEqual(
    parseNativeEvent(`INGRESS_STALE 1 ${frame} 92 80 65468`),
    {
      kind: "INGRESS_STALE",
      version: 1,
      frameId: frame,
      generation: 92,
      availableBytes: 80,
      capacityBytes: 65468,
    },
  );
  assert.throws(
    () => parseNativeEvent(`INGRESS_STATUS 2 ${frame} 1 0 1 0`),
    /unsupported ingress protocol/u,
  );
});

test("paired network ingress retries a stale generation and arms the exact minimum", async () => {
  const sent = [];
  const nativeStatuses = [
    {
      kind: "INGRESS_STATUS",
      version: 1,
      frameId: 77n,
      generation: 10,
      availableBytes: 80,
      capacityBytes: 100,
      armed: false,
    },
    {
      kind: "INGRESS_STATUS",
      version: 1,
      frameId: 77n,
      generation: 11,
      availableBytes: 68,
      capacityBytes: 100,
      armed: false,
    },
  ];
  const nativeArms = [
    {
      kind: "INGRESS_STALE",
      version: 1,
      frameId: 77n,
      generation: 11,
      availableBytes: 68,
      capacityBytes: 100,
    },
    {
      kind: "INGRESS_ARMED",
      version: 1,
      frameId: 77n,
      generation: 11,
      quotaBytes: 52,
    },
  ];
  const native = {
    send(command) {
      sent.push(command);
    },
    async expect(kind) {
      assert.equal(kind, "INGRESS_STATUS");
      return nativeStatuses.shift();
    },
    async next() {
      return nativeArms.shift();
    },
  };
  const wasmStatuses = [
    {
      version: 1,
      frameId: "77",
      generation: 20,
      availableBytes: 52,
      capacityBytes: 90,
      armed: false,
    },
    {
      version: 1,
      frameId: "77",
      generation: 20,
      availableBytes: 52,
      capacityBytes: 90,
      armed: true,
    },
  ];
  const wasmArmArguments = [];
  const page = {
    async evaluate(fn, args) {
      if (fn === queryWasmNetworkIngress) return wasmStatuses.shift();
      assert.equal(fn, armWasmNetworkIngress);
      wasmArmArguments.push(args);
      return 1;
    },
  };

  const result = await armPairedNetworkIngress({
    frameId: 77n,
    native,
    page,
    timeoutMs: 1000,
  });
  assert.equal(result.quota_bytes, 52);
  assert.equal(result.attempt_count, 2);
  assert.equal(result.native.generation, 11);
  assert.equal(result.wasm.generation, 20);
  assert.deepEqual(sent, [
    "INGRESS_STATUS 1 77",
    "INGRESS_ARM 1 77 10 52",
    "INGRESS_STATUS 1 77",
    "INGRESS_ARM 1 77 11 52",
  ]);
  assert.deepEqual(wasmArmArguments, [
    { frameId: "77", generation: 20, quotaBytes: 52 },
    { frameId: "77", generation: 20, quotaBytes: 52 },
  ]);
});

test("WASM ingress helpers use split uint64 frame parts without touching payloads", () => {
  const priorModule = globalThis.Module;
  const calls = [];
  globalThis.Module = {
    _wyd_socket_compare_ingress_protocol_version() {
      return 1;
    },
    _wyd_socket_compare_ingress_status(low, high) {
      calls.push(["status", low >>> 0, high >>> 0]);
      return 1;
    },
    _wyd_socket_compare_ingress_status_generation() {
      return 27;
    },
    _wyd_socket_compare_ingress_status_available() {
      return 91;
    },
    _wyd_socket_compare_ingress_status_capacity() {
      return 65536;
    },
    _wyd_socket_compare_ingress_status_armed() {
      return 0;
    },
    _wyd_socket_compare_ingress_arm(low, high, generation, quota) {
      calls.push([
        "arm",
        low >>> 0,
        high >>> 0,
        generation >>> 0,
        quota >>> 0,
      ]);
      return 1;
    },
  };
  try {
    const frame = (3n << 32n) | 0x89ab_cdefn;
    assert.deepEqual(
      queryWasmNetworkIngress({ frameId: frame.toString(10) }),
      {
        version: 1,
        frameId: frame.toString(10),
        generation: 27,
        availableBytes: 91,
        capacityBytes: 65536,
        armed: false,
      },
    );
    assert.equal(
      armWasmNetworkIngress({
        frameId: frame.toString(10),
        generation: 27,
        quotaBytes: 68,
      }),
      1,
    );
    assert.deepEqual(calls, [
      ["status", 0x89ab_cdef, 3],
      ["arm", 0x89ab_cdef, 3, 27, 68],
    ]);
  } finally {
    globalThis.Module = priorModule;
  }
});

test("random seed CLI and native command preserve the full uint32 range", () => {
  assert.equal(parseRandomSeed("0"), 0);
  assert.equal(parseRandomSeed("4294967295"), 0xffff_ffff);
  assert.equal(nativeRandomSeedCommand(123456789), "RANDOM_SEED 123456789");
  assert.throws(() => parseRandomSeed("-1"), /unsigned decimal/u);
  assert.throws(() => parseRandomSeed("4294967296"), /range/u);
  assert.throws(() => parseRandomSeed("0x10"), /unsigned decimal/u);
});

test("frame IDs accept only strict decimal uint64 values", () => {
  assert.equal(unsignedFrameId(0), 0n);
  assert.equal(unsignedFrameId(42n), 42n);
  assert.equal(unsignedFrameId("18446744073709551615"), (1n << 64n) - 1n);
  for (const invalid of [
    true,
    false,
    "",
    " ",
    " 1",
    "1 ",
    "0x10",
    "01",
    -1,
    1.5,
    Number.MAX_SAFE_INTEGER + 1,
  ]) {
    assert.throws(
      () => unsignedFrameId(invalid),
      /unsigned(?: decimal)? 64-bit integer/u,
      `unexpectedly accepted ${JSON.stringify(invalid)}`,
    );
  }
  assert.throws(
    () => unsignedFrameId("18446744073709551616"),
    /range/u,
  );
});

test("required target CLI is explicit and rejects unknown targets", () => {
  const requiredArguments = [
    "--url",
    "http://127.0.0.1:8877/startup_harness.html",
    "--pipe",
    "OpenWyd.Compare.TargetTest",
    "--output",
    "paired-target-output",
    "--native-artifacts",
    "native-target-output",
  ];
  assert.equal(parseArguments(requiredArguments).requireTarget, null);
  assert.equal(
    parseArguments([
      ...requiredArguments,
      "--require-target",
      "FIELD",
    ]).requireTarget,
    "field",
  );
  assert.equal(parseRequiredTarget(" field "), "field");
  assert.throws(
    () =>
      parseArguments([
        ...requiredArguments,
        "--require-target",
        "select-character",
      ]),
    /unsupported required target.*supported targets: field/u,
  );
});

test("field target requires both clients for three consecutive frames", () => {
  const tracker = createTargetAcceptanceTracker("field");
  for (let frameId = 10; frameId <= 11; frameId += 1) {
    observeTargetAcceptance(tracker, {
      frameId,
      timeMs: frameId * 16,
      nativeSnapshot: fieldTargetSnapshot("native"),
      wasmSnapshot: fieldTargetSnapshot("wasm"),
    });
  }
  assert.deepEqual(
    {
      reached: tracker.reached,
      maximum: tracker.maximumConsecutiveFrames,
      status: targetAcceptanceManifest(tracker).status,
    },
    {
      reached: false,
      maximum: 2,
      status: "pending",
    },
  );

  observeTargetAcceptance(tracker, {
    frameId: 12,
    timeMs: 192,
    nativeSnapshot: fieldTargetSnapshot("native"),
    wasmSnapshot: fieldTargetSnapshot("wasm"),
  });
  const acceptance = targetAcceptanceManifest(tracker, true);
  assert.equal(acceptance.status, "passed");
  assert.equal(acceptance.reached, true);
  assert.equal(acceptance.required_consecutive_frames, 3);
  assert.deepEqual(acceptance.reached_range, {
    first_frame: 10,
    last_frame: 12,
  });
  assert.equal(acceptance.last_observation.matched, true);
  assert.equal(acceptance.last_observation.native.network.connected, true);
  assert.equal(acceptance.last_observation.wasm.network.connected, true);
});

test("field target enforces every state, fixture, scene, and network predicate", () => {
  for (const [name, side, overrides, expectedUnmet] of [
    ["game", "native", { game: 7 }, "state.game=0"],
    ["scene", "wasm", { scene: 30004 }, "state.scene=30000"],
    [
      "fixture",
      "native",
      { fixture: 1 },
      "field_observation.debug_fixture_used=0",
    ],
    [
      "initialized",
      "wasm",
      { initialized: 0 },
      "field_observation.initialized=1",
    ],
    [
      "ground",
      "native",
      { ground: 0 },
      "field_observation.has_ground=1",
    ],
    [
      "human",
      "wasm",
      { human: 0 },
      "field_observation.has_my_human=1",
    ],
    [
      "critical error",
      "native",
      { criticalError: 1 },
      "field_observation.critical_error=0",
    ],
    [
      "connect result",
      "wasm",
      { connectResult: 2 },
      "network.connect_result=1",
    ],
    [
      "socket error",
      "wasm",
      { lastError: 1005 },
      "network.last_error=0",
    ],
    ["native socket", "native", { socket: 0 }, "network.socket!=0"],
  ]) {
    const tracker = createTargetAcceptanceTracker("field");
    const observation = observeTargetAcceptance(tracker, {
      frameId: 1,
      timeMs: 16,
      nativeSnapshot: fieldTargetSnapshot(
        "native",
        side === "native" ? overrides : {},
      ),
      wasmSnapshot: fieldTargetSnapshot(
        "wasm",
        side === "wasm" ? overrides : {},
      ),
    });
    assert.equal(observation.matched, false, name);
    assert.equal(observation[side].matched, false, name);
    assert.ok(observation[side].unmet.includes(expectedUnmet), name);
  }
});

test("a reached field target persists a passed manifest", async (t) => {
  const outputRoot = await mkdtemp(
    path.join(tmpdir(), "openwyd-target-passed-"),
  );
  t.after(() => rm(outputRoot, { recursive: true, force: true }));
  const tracker = createTargetAcceptanceTracker("field");
  for (let frameId = 1; frameId <= 3; frameId += 1) {
    observeTargetAcceptance(tracker, {
      frameId,
      timeMs: frameId * 16,
      nativeSnapshot: fieldTargetSnapshot("native"),
      wasmSnapshot: fieldTargetSnapshot("wasm"),
    });
  }
  const result = await completePairedRun({
    completedAt: "2026-07-29T11:59:00.000Z",
    outputRoot,
    result: {
      schema: "openwyd.paired-tick-run",
      schema_version: 1,
      required_target: "field",
      frames: [],
    },
    targetTracker: tracker,
  });
  assert.equal(result.status, "passed");
  assert.equal(result.target_acceptance.status, "passed");
  assert.deepEqual(result.target_acceptance.reached_range, {
    first_frame: 1,
    last_frame: 3,
  });
  const manifest = JSON.parse(
    await readFile(path.join(outputRoot, "paired-run.json"), "utf8"),
  );
  assert.equal(manifest.status, "passed");
});

test("field target resets on either client and persists failed evidence before rejecting", async (t) => {
  const outputRoot = await mkdtemp(
    path.join(tmpdir(), "openwyd-target-failure-"),
  );
  t.after(() => rm(outputRoot, { recursive: true, force: true }));
  const tracker = createTargetAcceptanceTracker("field");
  observeTargetAcceptance(tracker, {
    frameId: 1,
    timeMs: 16,
    nativeSnapshot: fieldTargetSnapshot("native"),
    wasmSnapshot: fieldTargetSnapshot("wasm"),
  });
  observeTargetAcceptance(tracker, {
    frameId: 2,
    timeMs: 32,
    nativeSnapshot: fieldTargetSnapshot("native", { socket: 0 }),
    wasmSnapshot: fieldTargetSnapshot("wasm", { ground: 0 }),
  });
  for (let frameId = 3; frameId <= 4; frameId += 1) {
    observeTargetAcceptance(tracker, {
      frameId,
      timeMs: frameId * 16,
      nativeSnapshot: fieldTargetSnapshot("native"),
      wasmSnapshot: fieldTargetSnapshot("wasm"),
    });
  }

  await assert.rejects(
    completePairedRun({
      completedAt: "2026-07-29T12:00:00.000Z",
      outputRoot,
      result: {
        schema: "openwyd.paired-tick-run",
        schema_version: 1,
        required_target: "field",
        frames: [],
      },
      targetTracker: tracker,
    }),
    (error) => {
      assert.equal(error.code, "OPENWYD_REQUIRED_TARGET_NOT_REACHED");
      assert.match(error.message, /maximum observed 2/u);
      return true;
    },
  );

  const manifest = JSON.parse(
    await readFile(path.join(outputRoot, "paired-run.json"), "utf8"),
  );
  assert.equal(manifest.status, "failed");
  assert.equal(manifest.completed_at, "2026-07-29T12:00:00.000Z");
  assert.equal(manifest.target_acceptance.reached, false);
  assert.equal(manifest.target_acceptance.maximum_consecutive_frames, 2);
  assert.deepEqual(manifest.target_acceptance.best_range, {
    first_frame: 3,
    last_frame: 4,
  });
  assert.equal(manifest.target_acceptance.last_observation.matched, true);
  assert.equal(manifest.target_acceptance.last_mismatch.frame_id, 2);
  assert.deepEqual(
    manifest.target_acceptance.last_mismatch.native.unmet,
    ["network.socket!=0"],
  );
  assert.deepEqual(
    manifest.target_acceptance.last_mismatch.wasm.unmet,
    ["field_observation.has_ground=1"],
  );
});

test("a run without a required target is captured rather than passed", async (t) => {
  const outputRoot = await mkdtemp(
    path.join(tmpdir(), "openwyd-target-captured-"),
  );
  t.after(() => rm(outputRoot, { recursive: true, force: true }));
  const result = await completePairedRun({
    completedAt: "2026-07-29T12:01:00.000Z",
    outputRoot,
    result: {
      schema: "openwyd.paired-tick-run",
      schema_version: 1,
      required_target: null,
      frames: [],
    },
  });
  assert.equal(result.status, "captured");
  assert.equal(Object.hasOwn(result, "target_acceptance"), false);
  const manifest = JSON.parse(
    await readFile(path.join(outputRoot, "paired-run.json"), "utf8"),
  );
  assert.equal(manifest.status, "captured");
  assert.notEqual(manifest.status, "passed");
});

test("WASM deterministic RNG is armed and verified before client boot", () => {
  const priorModule = globalThis.Module;
  const priorStopAutoTick = globalThis.stopAutoTick;
  const calls = [];
  let configuredSeed = 0;
  let armed = false;
  let fakeTime = 0;
  globalThis.stopAutoTick = () => calls.push("stop-auto-tick");
  globalThis.Module = {
    _wyd_compare_random_arm(seed) {
      calls.push("random-arm");
      configuredSeed = seed >>> 0;
      armed = true;
      return 1;
    },
    _wyd_compare_random_is_armed() {
      calls.push("random-verify-armed");
      return armed ? 1 : 0;
    },
    _wyd_compare_random_configured_seed() {
      calls.push("random-verify-seed");
      return configuredSeed;
    },
    _wyd_debug_set_fake_time(timeMs) {
      calls.push(`fake-time-${timeMs}`);
      fakeTime = timeMs >>> 0;
    },
    _wyd_debug_get_time() {
      calls.push("fake-time-read");
      return fakeTime;
    },
    _wyd_boot_client() {
      calls.push("boot");
      assert.equal(armed, true);
      assert.equal(configuredSeed, 0xfedc_ba98);
      return 1;
    },
  };
  try {
    assert.deepEqual(
      prepareAndBootWasmClient({
        randomSeed: 0xfedc_ba98,
        startTimeMs: 1234,
      }),
      {
        bootResult: 1,
        random: {
          armResult: 1,
          armed: 1,
          configuredSeed: 0xfedc_ba98,
        },
      },
    );
    assert.deepEqual(calls, [
      "stop-auto-tick",
      "random-arm",
      "random-verify-armed",
      "random-verify-seed",
      "fake-time-1234",
      "fake-time-read",
      "boot",
      "fake-time-read",
    ]);
  } finally {
    globalThis.Module = priorModule;
    globalThis.stopAutoTick = priorStopAutoTick;
  }
});

test("WASM boot rejects a fake clock that does not take the requested value", () => {
  const priorModule = globalThis.Module;
  let bootCalls = 0;
  globalThis.Module = {
    _wyd_debug_set_fake_time() {},
    _wyd_debug_get_time() {
      return 0;
    },
    _wyd_boot_client() {
      bootCalls += 1;
      return 1;
    },
  };
  try {
    assert.throws(
      () =>
        prepareAndBootWasmClient({
          randomSeed: null,
          startTimeMs: 1234,
        }),
      /does not match requested boot time/u,
    );
    assert.equal(bootCalls, 0);
  } finally {
    globalThis.Module = priorModule;
  }
});

test("browser page errors and console.error are collected as fatal", () => {
  const handlers = new Map();
  const monitor = createBrowserErrorMonitor({
    on(name, handler) {
      handlers.set(name, handler);
    },
  });

  handlers.get("console")({
    type: () => "warning",
    text: () => "not fatal",
    location: () => ({}),
  });
  monitor.assertClean("warning-only stage");

  handlers.get("console")({
    type: () => "error",
    text: () => "WebGL exploded",
    location: () => ({ url: "http://127.0.0.1/client.js", lineNumber: 9 }),
  });
  handlers.get("pageerror")(new Error("uncaught client failure"));
  assert.equal(monitor.failures.length, 2);
  assert.throws(
    () => monitor.assertClean("frame 7"),
    /console\.error[\s\S]*WebGL exploded[\s\S]*pageerror[\s\S]*uncaught client failure/u,
  );
});

test("strict CP1252 encoding covers official text and rejects substitutions", () => {
  assert.deepEqual(
    encodeCp1252("OpenWyd €–ação"),
    [79, 112, 101, 110, 87, 121, 100, 32, 0x80, 0x96, 97, 231, 227, 111],
  );
  assert.throws(() => encodeCp1252("\0"), /not representable/u);
  assert.throws(() => encodeCp1252("🎮"), /U\+1F3AE/u);
});

test("action schedule preserves frame semantics and allows distinct accounts", () => {
  const schedule = parseActionSchedule({
    schema: "openwyd.paired-input-actions",
    schema_version: 1,
    actions: [
      {
        frame_id: "3",
        type: "text",
        native_text: "CMPNATIVE",
        wasm_text: "CMPWASM",
      },
      { frame_id: 1, type: "mouse_move", x: 400, y: 300 },
      {
        frame_id: 2,
        type: "mouse_down",
        button: "left",
        x: 510,
        y: 440,
      },
      {
        frame_id: 2,
        type: "mouse_up",
        button: "LEFT",
        x: 510,
        y: 440,
      },
      { frame_id: 4, type: "char", char: "€" },
      {
        frame_id: 5,
        type: "mouse_down",
        button: "RIGHT",
        x: 100,
        y: 200,
      },
      {
        frame_id: 5,
        type: "mouse_up",
        button: "RIGHT",
        x: 100,
        y: 200,
      },
      { frame_id: 6, type: "key_down", key: 13 },
      { frame_id: 6, type: "key_up", key: 13 },
    ],
  });

  assert.equal(schedule.actionCount, 9);
  assert.deepEqual(
    [...schedule.byFrame.keys()],
    ["1", "2", "3", "4", "5", "6"],
  );
  assert.deepEqual(schedule.byFrame.get("2").wasmInputs, [
    {
      channel: "mouse",
      message: 0x0201,
      wParam: 1,
      x: 510,
      y: 440,
    },
    {
      channel: "mouse",
      message: 0x0202,
      wParam: 0,
      x: 510,
      y: 440,
    },
  ]);
  assert.equal(schedule.byFrame.get("3").nativeInputs.length, 9);
  assert.equal(schedule.byFrame.get("3").wasmInputs.length, 7);
  assert.equal(
    nativeInputCommand(3n, schedule.byFrame.get("3").nativeInputs[0]),
    "INPUT 1 3 CHAR 67",
  );
  assert.equal(schedule.byFrame.get("4").nativeInputs[0].byte, 0x80);
  assert.deepEqual(schedule.byFrame.get("5").wasmInputs, [
    {
      channel: "mouse",
      message: 0x0204,
      wParam: 2,
      x: 100,
      y: 200,
    },
    {
      channel: "mouse",
      message: 0x0205,
      wParam: 0,
      x: 100,
      y: 200,
    },
  ]);
  assert.deepEqual(schedule.byFrame.get("6").wasmInputs, [
    {
      channel: "key",
      message: 0x0100,
      wParam: 13,
      lParam: 1,
    },
    {
      channel: "key",
      message: 0x0101,
      wParam: 13,
      lParam: 0xc0000001,
    },
  ]);
  validateActionScheduleRange(schedule, 1n, 6n);
  assert.throws(
    () => validateActionScheduleRange(schedule, 1n, 5n),
    /outside run range/u,
  );
});

test("action parser catches imprecise frames, invalid input, and state errors", () => {
  const document = (actions) => ({
    schema_version: 1,
    actions,
  });
  assert.throws(
    () =>
      parseActionSchedule(
        document([
          {
            frame_id: Number.MAX_SAFE_INTEGER + 1,
            type: "mouse_move",
            x: 0,
            y: 0,
          },
        ]),
      ),
    /unsigned 64-bit/u,
  );
  assert.throws(
    () =>
      parseActionSchedule(
        document([
          {
            frame_id: 1,
            type: "mouse_up",
            button: "LEFT",
            x: 0,
            y: 0,
          },
        ]),
      ),
    /not down/u,
  );
  assert.throws(
    () =>
      parseActionSchedule(
        document([
          {
            frame_id: 1,
            type: "text",
            text: "same",
            native_text: "different",
          },
        ]),
      ),
    /either text/u,
  );
  assert.throws(
    () =>
      parseActionSchedule(
        document([{ frame_id: 1, type: "char", char: "ab" }]),
      ),
    /exactly one/u,
  );
});

test("WASM input application calls only the original input exports", () => {
  const priorModule = globalThis.Module;
  const calls = [];
  globalThis.Module = {
    _wyd_mouse_event(...args) {
      calls.push(["mouse", ...args]);
      return 11;
    },
    _wyd_key_event(...args) {
      calls.push(["key", ...args]);
      return 12;
    },
  };
  try {
    assert.deepEqual(
      applyWasmInputs([
        {
          channel: "mouse",
          message: 0x0201,
          wParam: 1,
          x: 22,
          y: 33,
        },
        {
          channel: "key",
          message: 0x0102,
          wParam: 0xe7,
          lParam: 1,
        },
      ]),
      [11, 12],
    );
    assert.deepEqual(calls, [
      ["mouse", 0x0201, 1, 22, 33, 0],
      ["key", 0x0102, 0xe7, 1],
    ]);
  } finally {
    globalThis.Module = priorModule;
  }
});

test("paired release prepares WASM before STEP and ticks after the same release", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  const events = [];
  const wasmInputs = [
    {
      channel: "key",
      message: 0x0100,
      wParam: 13,
      lParam: 1,
    },
  ];
  let fakeTime = 0;
  let presents = 0;
  const presentState = {
    sequence: 0,
    gameValid: 1,
    game: 1,
    sceneValid: 1,
    scene: 30001,
  };
  const ingress = fakeWasmIngress({ frameId: 17n });
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    ...ingress.exports,
    _wyd_debug_set_fake_time(value) {
      fakeTime = value;
      events.push(`wasm:clock:${value}`);
    },
    _wyd_debug_get_time() {
      return fakeTime;
    },
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_key_event(message, wParam, lParam) {
      events.push(`wasm:input:${fakeTime}:${message}:${wParam}:${lParam}`);
      return 73;
    },
    _wyd_tick_client() {
      events.push(`wasm:tick:${fakeTime}`);
      presentState.sequence += 1;
      presents += 1;
      return 1;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          return "data:image/png;base64,AA==";
        },
      };
    },
  };

  const native = {
    send(command) {
      events.push(`send:${command}`);
    },
    async expect(kind) {
      if (kind === "STEP_ACCEPTED") {
        events.push("wait:STEP_ACCEPTED");
        assert.ok(
          events.includes("wasm:tick:272"),
          "WASM tick must start before STEP_ACCEPTED is awaited",
        );
        return {
          kind: "STEP_ACCEPTED",
          frameId: 17n,
          timeMs: 272,
        };
      }
      assert.equal(kind, "PRESENT");
      events.push("wait:PRESENT");
      return {
        kind: "PRESENT",
        frameId: 17n,
        timeMs: 272,
        captureHresult: 0,
        snapshotWritten: true,
      };
    },
  };
  const exposed = new Map();
  const page = {
    async exposeBinding(name, callback) {
      exposed.set(name, callback);
      globalThis[name] = (request) => callback({ page }, request);
    },
    async evaluate(fn, args) {
      assert.equal(fn, executeWasmTick);
      assert.equal(args.frameId, 17);
      assert.equal(args.maxPumps, 9);
      assert.equal(args.selector, "#canvas");
      assert.equal(args.timeMs, 272);
      assert.deepEqual(args.networkIngress, ingress.descriptor);
      assert.deepEqual(args.wasmInputs, wasmInputs);
      assert.equal(args.release.frameId, "17");
      assert.equal(args.release.timeMs, 272);
      assert.equal(typeof args.release.token, "string");
      assert.equal(args.release.bindingName, releaseBarrier.bindingName);
      events.push("wasm:evaluate");
      return fn(args);
    },
  };
  const releaseBarrier = createPairedReleaseBarrier({ native });
  await page.exposeBinding(
    releaseBarrier.bindingName,
    releaseBarrier.callback,
  );

  try {
    const released = await releasePairedFrame({
      frameId: 17n,
      maxWasmPumps: 9,
      native,
      networkIngress: ingress.descriptor,
      page,
      releaseBarrier,
      selector: "#canvas",
      timeMs: 272,
      timeoutMs: 1000,
      wasmInputs,
    });
    assert.equal(released.wasm.snapshot.ticks.wasm_pump_count, 1);
    assert.deepEqual(
      released.wasm.snapshot.extensions.wasm.release_barrier,
      {
        frame_id: "17",
        released: true,
        time_ms: 272,
      },
    );
    assert.deepEqual(events, [
      "wasm:evaluate",
      "wasm:clock:272",
      `wasm:input:272:${0x0100}:13:1`,
      "send:STEP 17 272",
      "wasm:tick:272",
      "wait:STEP_ACCEPTED",
      "wait:PRESENT",
    ]);
  } finally {
    delete globalThis[releaseBarrier.bindingName];
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("paired release validates frame, time, token, and one-time use", () => {
  const sent = [];
  const native = {
    send(command) {
      sent.push(command);
    },
    expect() {
      throw new Error("event wait is not part of binding validation");
    },
  };
  const barrier = createPairedReleaseBarrier({ native });
  const armed = barrier.arm(23n, 460);

  assert.throws(
    () => barrier.callback({}, { ...armed, frameId: "24" }),
    /frame does not match/u,
  );
  assert.throws(
    () => barrier.callback({}, { ...armed, timeMs: 461 }),
    /time does not match/u,
  );
  assert.throws(
    () => barrier.callback({}, { ...armed, token: "wrong-token" }),
    /token does not match/u,
  );
  assert.deepEqual(sent, []);

  assert.deepEqual(barrier.callback({}, armed), {
    frameId: "23",
    timeMs: 460,
    token: armed.token,
  });
  assert.deepEqual(sent, ["STEP 23 460"]);
  assert.throws(
    () => barrier.callback({}, armed),
    /already used/u,
  );
  assert.throws(
    () => barrier.finish("wrong-token"),
    /completion token is not armed/u,
  );
  const completed = barrier.finish(armed.token);
  assert.equal(typeof completed.nativeReleasedAtMs, "number");
});

test("WASM preparation failure cancels release without STEP or native wait", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  globalThis.Module = {
    ...fakePresentStateExports(() => ({
      sequence: 0,
      gameValid: 0,
      game: 0,
      sceneValid: 0,
      scene: 0,
    })),
    _wyd_debug_set_fake_time() {},
    _wyd_debug_get_time() {
      return 0;
    },
    _wyd_d3d9_present_calls() {
      return 0;
    },
    _wyd_tick_client() {
      throw new Error("tick must not run after preparation failure");
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          throw new Error("capture must not run");
        },
      };
    },
  };

  const events = [];
  const native = {
    send(command) {
      events.push(`send:${command}`);
    },
    expect(kind) {
      events.push(`wait:${kind}`);
      throw new Error("native wait must not start");
    },
  };
  const page = {
    async exposeBinding(name, callback) {
      globalThis[name] = (request) => callback({ page }, request);
    },
    evaluate(fn, args) {
      return fn(args);
    },
  };
  const releaseBarrier = createPairedReleaseBarrier({ native });
  const ingress = fakeWasmIngress({ frameId: 5n });
  await page.exposeBinding(
    releaseBarrier.bindingName,
    releaseBarrier.callback,
  );

  try {
    await assert.rejects(
      releasePairedFrame({
        frameId: 5n,
        maxWasmPumps: 2,
        native,
        networkIngress: ingress.descriptor,
        page,
        releaseBarrier,
        selector: "#canvas",
        timeMs: 55,
        timeoutMs: 1000,
      }),
      /does not match requested frame time/u,
    );
    assert.deepEqual(events, []);

    const next = releaseBarrier.arm(6n, 66);
    assert.equal(releaseBarrier.cancel(next.token), true);
  } finally {
    delete globalThis[releaseBarrier.bindingName];
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("WASM frame sets clock N before dispatching its inputs and pumping", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  let fakeTime = 111;
  let presents = 0;
  const observations = [];
  const presentState = {
    sequence: 0,
    gameValid: 1,
    game: 1,
    sceneValid: 1,
    scene: 30001,
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    _wyd_debug_set_fake_time(value) {
      fakeTime = value;
      observations.push(["clock", value]);
    },
    _wyd_debug_get_time() {
      return fakeTime;
    },
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_key_event(message, wParam, lParam) {
      observations.push(["input", fakeTime, message, wParam, lParam]);
      return 73;
    },
    _wyd_tick_client() {
      observations.push(["pump", fakeTime]);
      presentState.sequence += 1;
      presents += 1;
      return 1;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          return "data:image/png;base64,AA==";
        },
      };
    },
  };
  try {
    const result = await executeWasmTick({
      frameId: 9,
      maxPumps: 2,
      selector: "#canvas",
      timeMs: 9000,
      wasmInputs: [
        {
          channel: "key",
          message: 0x0100,
          wParam: 13,
          lParam: 1,
        },
      ],
    });
    assert.deepEqual(observations, [
      ["clock", 9000],
      ["input", 9000, 0x0100, 13, 1],
      ["pump", 9000],
    ]);
    assert.deepEqual(result.inputResults, [73]);
    assert.equal(result.snapshot.extensions.wasm.inputs_before_tick, 1);
    assert.deepEqual(result.snapshot.extensions.wasm.input_results, [73]);
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("WASM frame rejects a fake clock that changes before Present", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  let fakeTime = 0;
  let presents = 0;
  const presentState = {
    sequence: 0,
    gameValid: 1,
    game: 1,
    sceneValid: 1,
    scene: 30001,
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    _wyd_debug_set_fake_time(value) {
      fakeTime = value >>> 0;
    },
    _wyd_debug_get_time() {
      return fakeTime;
    },
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_tick_client() {
      fakeTime += 1;
      presentState.sequence += 1;
      presents += 1;
      return 1;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          throw new Error("capture must not run after clock divergence");
        },
      };
    },
  };
  try {
    await assert.rejects(
      executeWasmTick({
        frameId: 1,
        maxPumps: 2,
        selector: "#canvas",
        timeMs: 100,
      }),
      /changed during frame/u,
    );
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("WASM pumps RunTick until exactly one Present and emits common snapshot", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  let fakeTime = null;
  let presents = 9;
  let pumps = 0;
  let fontTextoutCalls = 17;
  const presentState = {
    sequence: 21,
    gameValid: 1,
    game: 7,
    sceneValid: 1,
    scene: 30004,
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    _wyd_debug_set_fake_time(value) {
      fakeTime = value;
    },
    _wyd_debug_get_time() {
      return fakeTime;
    },
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_gdi_font_atlas_textout_calls() {
      return fontTextoutCalls;
    },
    _wyd_tick_client() {
      pumps += 1;
      if (pumps === 3) {
        fontTextoutCalls += 1;
        presentState.sequence += 1;
        presents += 1;
      }
      return 0;
    },
    _wyd_d3d9_gl_error_total() {
      return 0;
    },
  };
  globalThis.document = {
    querySelector(selector) {
      assert.equal(selector, "#canvas");
      return {
        width: 800,
        height: 600,
        toDataURL(type) {
          assert.equal(type, "image/png");
          return "data:image/png;base64,iVBORw0KGgo=";
        },
      };
    },
  };
  try {
    const result = await executeWasmTick({
      frameId: 11,
      maxPumps: 8,
      selector: "#canvas",
      timeMs: 48,
    });
    assert.equal(fakeTime, 48);
    assert.equal(result.snapshot.frame_id, 11);
    assert.equal(result.snapshot.state.game, 7);
    assert.equal(result.snapshot.state.scene, 30004);
    assert.equal(result.snapshot.render.present_before, 9);
    assert.equal(result.snapshot.render.present_after, 10);
    assert.equal(result.snapshot.render.gl_error_total, 0);
    assert.equal(result.snapshot.ticks.wasm_pump_count, 3);
    assert.equal(result.snapshot.ticks.wasm_pump_limit, 8);
    assert.equal(result.snapshot.extensions.wasm.run_tick_pumps, 3);
    assert.equal(result.snapshot.extensions.wasm.direct_state_navigation, false);
    assert.deepEqual(
      result.snapshot.extensions.wasm.gdi_font_atlas,
      {
        loaded: 1,
        textout_calls: 18,
        textout_calls_before: 17,
        textout_calls_after: 18,
        textout_calls_delta: 1,
        fallback_calls: 0,
        last_valid: true,
        last_width: 3,
        last_alpha_hash_lo: 0x12345678,
        last_alpha_hash_hi: 0x9abcdef0,
        last_alpha_histogram: [
          48, 0, 0, 0, 0, 0, 0, 0,
          0, 0, 0, 0, 0, 0, 0, 0,
        ],
      },
    );
    assert.deepEqual(result.snapshot.matrices.world, [
      1, 0, 0, 0,
      0, 1, 0, 0,
      0, 0, 1, 0,
      0, 0, 0, 1,
    ]);
    assert.deepEqual(result.snapshot.matrices.view, [
      2, 3, 5, 7,
      11, 13, 17, 19,
      23, 29, 31, 37,
      41, 43, 47, 53,
    ]);
    assert.deepEqual(result.snapshot.matrices.projection, [
      59, 61, 67, 71,
      73, 79, 83, 89,
      97, 101, 103, 107,
      109, 113, 127, 131,
    ]);
    assert.deepEqual(result.snapshot.render.three_d_state, {
      capture_point: "before_SetMatrixForUI",
      attempted: true,
      valid: true,
      sequence: 22,
      frame_serial: 11,
      source_frame_serial: 73,
      draw_serial: 219,
      draw_serial_available: true,
    });
    assert.deepEqual(result.snapshot.extensions.wasm.present_state_latch, {
      capture_point: "after_EndScene_before_Present",
      sequence_before: 21,
      sequence_after: 22,
      sequence_delta: 1,
    });
    assert.deepEqual(result.snapshot.extensions.wasm.three_d_state_latch, {
      capture_point: "before_SetMatrixForUI",
      sequence_before: 21,
      sequence_after: 22,
      sequence_delta: 1,
    });
    assert.deepEqual(result.snapshot.extensions.wasm.input_observation, {
      mouse: {
        x: 453,
        y: 325,
        left_down: 1,
        right_down: 0,
        middle_down: 0,
        event_count: 17,
        last_message: 0x0201,
        last_wparam: 1,
      },
      control: {
        id: 66446,
        flags: 0x0201,
        type: 4,
        local_x: 453,
        local_y: 325,
      },
    });
    assert.deepEqual(
      result.snapshot.extensions.wasm.field_observation,
      {
        mode: 1,
        debug_fixture_used: 0,
        initialized: 1,
        has_ground: 1,
        has_my_human: 1,
        critical_error: 0,
        map: { x: 2101, y: 2101 },
        player: {
          id: 13001,
          name: "TKNATIVE",
          hp: 280,
          max_hp: 312,
          class_id: 0,
          attack_dest_id: 13002,
          title_progress_visible: 0,
          x: 2101.5,
          y: 2101.5,
          motion: 0,
          sent_motion: 0,
          moving: 0,
          progress_rate: 0,
          last_route_index: 0,
          max_route_index: 0,
          target_x: 2101,
          target_y: 2101,
          move_to_x: 2101.5,
          move_to_y: 2101.5,
          height: 4.25,
          want_height: 4.25,
          ground_height: 4.25,
          height_delta: 0,
          ground_mask: 1,
          ground_normal: { x: 0, y: 1, z: 0 },
        },
        mouse_over_human_id: 13002,
        visible_humans: {
          limit: 64,
          total: 2,
          captured: 2,
          entries: [
            {
              id: 13001,
              x: 2101.5,
              y: 2101.5,
              hp: 280,
              max_hp: 312,
              motion: 0,
              class_id: 0,
              title_progress_visible: 0,
            },
            {
              id: 13002,
              x: 2103.5,
              y: 2100.5,
              hp: 140,
              max_hp: 220,
              motion: 4,
              class_id: 1,
              title_progress_visible: 1,
            },
          ],
        },
        weather: {
          active: 0,
          rain_visible: 0,
          snow_visible: 0,
          snow2_visible: 0,
        },
        objects: {
          count: 117,
          failed: 0,
          checksum_failed: 0,
          sea: 1,
          tree: 5,
          house: 11,
          light: 3,
          generic: 97,
          last_mask_index: 17,
          static_draws: 83,
        },
        visuals: {
          total_draws: 236,
          terrain_draws: 64,
          ground_draws: 1,
          water_draws: 2,
          sky_draws: 1,
          human_draws: 2,
          object_draws: 83,
          effect_draws: 12,
          hud_draws: 71,
          hud_art_draws: 42,
        },
      },
    );
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("WASM snapshot records an intentionally absent pre-UI 3D latch", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  let presents = 0;
  const presentState = {
    sequence: 4,
    gameValid: 1,
    game: 1,
    sceneValid: 1,
    scene: 30001,
    threeDSequence: 9,
    threeDValid: 0,
    threeDFrameSerial: 0,
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    ...fakeClockExports(),
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_tick_client() {
      presentState.sequence += 1;
      presents += 1;
      return 1;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          return "data:image/png;base64,AA==";
        },
      };
    },
  };
  try {
    const result = await executeWasmTick({
      frameId: 8,
      maxPumps: 2,
      selector: "#canvas",
      timeMs: 100,
    });
    assert.deepEqual(result.snapshot.matrices, {
      world: null,
      view: null,
      projection: null,
    });
    assert.deepEqual(result.snapshot.render.three_d_state, {
      capture_point: "before_SetMatrixForUI",
      attempted: false,
      valid: false,
      sequence: 9,
      frame_serial: 8,
      source_frame_serial: 0,
      draw_serial: null,
      draw_serial_available: false,
    });
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("WASM snapshot rejects a non-finite pre-UI 3D matrix value", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  let presents = 0;
  const presentState = {
    sequence: 1,
    gameValid: 1,
    game: 7,
    sceneValid: 1,
    scene: 30004,
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    ...fakeClockExports(),
    _wyd_compare_3d_state_matrix_value(index) {
      return index === 47 ? Number.NaN : 0;
    },
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_tick_client() {
      presentState.sequence += 1;
      presents += 1;
      return 1;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          throw new Error("PNG capture must not run after matrix failure");
        },
      };
    },
  };
  try {
    await assert.rejects(
      executeWasmTick({
        frameId: 1,
        maxPumps: 2,
        selector: "#canvas",
        timeMs: 0,
      }),
      /matrices contain a non-finite value/u,
    );
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("WASM frame rejects non-integer and nonzero gl_error_total", async (t) => {
  for (const [name, glErrorTotal, pattern] of [
    ["non-integer", "0", /must be an integer/u],
    ["nonzero", 1, /expected exactly 0/u],
  ]) {
    await t.test(name, async () => {
      const priorModule = globalThis.Module;
      const priorDocument = globalThis.document;
      let presents = 0;
      const presentState = {
        sequence: 0,
        gameValid: 1,
        game: 7,
        sceneValid: 1,
        scene: 30004,
      };
      globalThis.Module = {
        ...fakePresentStateExports(() => presentState),
        ...fakeClockExports(),
        _wyd_d3d9_present_calls() {
          return presents;
        },
        _wyd_d3d9_gl_error_total() {
          return glErrorTotal;
        },
        _wyd_tick_client() {
          presentState.sequence += 1;
          presents += 1;
          return 1;
        },
      };
      globalThis.document = {
        querySelector() {
          return {
            width: 800,
            height: 600,
            toDataURL() {
              throw new Error("PNG capture must not run after GL failure");
            },
          };
        },
      };
      try {
        await assert.rejects(
          executeWasmTick({
            frameId: 1,
            maxPumps: 2,
            selector: "#canvas",
            timeMs: 0,
          }),
          pattern,
        );
      } finally {
        globalThis.Module = priorModule;
        globalThis.document = priorDocument;
      }
    });
  }
});

test("WASM frame rejects an unavailable or approximate GDI font atlas", async (t) => {
  for (const [name, overrides, pattern] of [
    [
      "missing export",
      { _wyd_gdi_font_atlas_loaded: undefined },
      /GDI font-atlas export .* is unavailable/u,
    ],
    [
      "atlas not loaded",
      { _wyd_gdi_font_atlas_loaded: () => 0 },
      /mandatory GDI font atlas is not loaded/u,
    ],
    [
      "approximate fallback",
      { _wyd_gdi_font_atlas_fallback_calls: () => 1 },
      /used 1 approximate font fallbacks/u,
    ],
    [
      "invalid histogram extent",
      {
        _wyd_gdi_font_atlas_last_alpha_histogram: (alpha) =>
          (alpha === 0 ? 47 : 0),
      },
      /alpha histogram does not match/u,
    ],
  ]) {
    await t.test(name, async () => {
      const priorModule = globalThis.Module;
      const priorDocument = globalThis.document;
      let presents = 0;
      let fontTextoutCalls = 17;
      const presentState = {
        sequence: 0,
        gameValid: 1,
        game: 7,
        sceneValid: 1,
        scene: 30004,
      };
      globalThis.Module = {
        ...fakePresentStateExports(() => presentState),
        ...fakeClockExports(),
        _wyd_d3d9_present_calls() {
          return presents;
        },
        _wyd_gdi_font_atlas_textout_calls() {
          return fontTextoutCalls;
        },
        _wyd_tick_client() {
          fontTextoutCalls += 1;
          presentState.sequence += 1;
          presents += 1;
          return 1;
        },
        ...overrides,
      };
      globalThis.document = {
        querySelector() {
          return {
            width: 800,
            height: 600,
            toDataURL() {
              throw new Error(
                "PNG capture must not run after a font-atlas failure",
              );
            },
          };
        },
      };
      try {
        await assert.rejects(
          executeWasmTick({
            frameId: 1,
            maxPumps: 2,
            selector: "#canvas",
            timeMs: 0,
          }),
          pattern,
        );
      } finally {
        globalThis.Module = priorModule;
        globalThis.document = priorDocument;
      }
    });
  }
});

test("WASM frame does not attribute stale GDI atlas data to the current tick", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  let presents = 0;
  const presentState = {
    sequence: 0,
    gameValid: 1,
    game: 7,
    sceneValid: 1,
    scene: 30004,
  };
  const staleRead = () => {
    throw new Error("stale last-call atlas telemetry must not be read");
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    ...fakeClockExports(),
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_gdi_font_atlas_last_width: staleRead,
    _wyd_gdi_font_atlas_last_alpha_hash_lo: staleRead,
    _wyd_gdi_font_atlas_last_alpha_hash_hi: staleRead,
    _wyd_gdi_font_atlas_last_alpha_histogram: staleRead,
    _wyd_tick_client() {
      presentState.sequence += 1;
      presents += 1;
      return 1;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          return "data:image/png;base64,AA==";
        },
      };
    },
  };
  try {
    const result = await executeWasmTick({
      frameId: 1,
      maxPumps: 2,
      selector: "#canvas",
      timeMs: 0,
    });
    assert.deepEqual(
      result.snapshot.extensions.wasm.gdi_font_atlas,
      {
        loaded: 1,
        textout_calls: 17,
        textout_calls_before: 17,
        textout_calls_after: 17,
        textout_calls_delta: 0,
        fallback_calls: 0,
        last_valid: false,
        last_width: null,
        last_alpha_hash_lo: null,
        last_alpha_hash_hi: null,
        last_alpha_histogram: null,
      },
    );
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("a WASM tick with no Present is rejected", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  const presentState = {
    sequence: 4,
    gameValid: 0,
    game: 0,
    sceneValid: 0,
    scene: 0,
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    ...fakeClockExports(),
    pumps: 0,
    _wyd_d3d9_present_calls() {
      return 3;
    },
    _wyd_tick_client() {
      this.pumps += 1;
      return 0;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          return "data:image/png;base64,AA==";
        },
      };
    },
  };
  try {
    await assert.rejects(
      executeWasmTick({
        frameId: 1,
        maxPumps: 3,
        selector: "#canvas",
        timeMs: 0,
      }),
      /within 3 pumps/u,
    );
    assert.equal(globalThis.Module.pumps, 3);
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("WASM snapshot records a state transition inside the tick before Present", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  let presents = 0;
  let gameState = 1;
  let sceneType = 30001;
  const presentState = {
    sequence: 0,
    gameValid: 0,
    game: 0,
    sceneValid: 0,
    scene: 0,
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    ...fakeClockExports(),
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_get_game_state() {
      return gameState;
    },
    _wyd_get_scene_type() {
      return sceneType;
    },
    _wyd_tick_client() {
      gameState = 7;
      sceneType = 30004;
      presentState.gameValid = 1;
      presentState.game = gameState;
      presentState.sceneValid = 1;
      presentState.scene = sceneType;
      presentState.sequence += 1;
      presents += 1;
      return 1;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          return "data:image/png;base64,AA==";
        },
      };
    },
  };
  try {
    const result = await executeWasmTick({
      frameId: 1,
      maxPumps: 2,
      selector: "#canvas",
      timeMs: 0,
    });
    assert.deepEqual(result.snapshot.state, {
      game: 7,
      scene: 30004,
    });
    assert.equal(gameState, 7);
    assert.equal(sceneType, 30004);
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("WASM snapshot keeps the state latched at Present when the tick mutates it afterward", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  let presents = 0;
  let gameState = -1;
  let sceneType = null;
  const presentState = {
    sequence: 8,
    gameValid: 0,
    game: 0,
    sceneValid: 0,
    scene: 0,
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    ...fakeClockExports(),
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_tick_client() {
      presentState.gameValid = 1;
      presentState.game = gameState;
      presentState.sceneValid = sceneType === null ? 0 : 1;
      presentState.scene = sceneType ?? 0;
      presentState.sequence += 1;
      presents += 1;

      gameState = 7;
      sceneType = 30004;
      return 1;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          return "data:image/png;base64,AA==";
        },
      };
    },
  };
  try {
    const result = await executeWasmTick({
      frameId: 1,
      maxPumps: 2,
      selector: "#canvas",
      timeMs: 0,
    });
    assert.deepEqual(result.snapshot.state, {
      game: -1,
      scene: null,
    });
    assert.equal(gameState, 7);
    assert.equal(sceneType, 30004);
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});

test("a WASM pump that produces multiple Presents is rejected immediately", async () => {
  const priorModule = globalThis.Module;
  const priorDocument = globalThis.document;
  let presents = 4;
  const presentState = {
    sequence: 12,
    gameValid: 1,
    game: 7,
    sceneValid: 1,
    scene: 30004,
  };
  globalThis.Module = {
    ...fakePresentStateExports(() => presentState),
    ...fakeClockExports(),
    _wyd_d3d9_present_calls() {
      return presents;
    },
    _wyd_tick_client() {
      presentState.sequence += 2;
      presents += 2;
      return 0;
    },
  };
  globalThis.document = {
    querySelector() {
      return {
        width: 800,
        height: 600,
        toDataURL() {
          throw new Error("capture must not run");
        },
      };
    },
  };
  try {
    await assert.rejects(
      executeWasmTick({
        frameId: 1,
        maxPumps: 5,
        selector: "#canvas",
        timeMs: 0,
      }),
      /produced 2 Present calls during 1 pumps/u,
    );
  } finally {
    globalThis.Module = priorModule;
    globalThis.document = priorDocument;
  }
});
