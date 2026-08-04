#!/usr/bin/env node

import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import playwrightPkg from "../../node_modules/playwright/index.js";
import { chromiumLaunchOptions } from "../../tools/playwright_portable_browser.mjs";

const { chromium } = playwrightPkg;
const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../../..");
const baseUrl = process.argv[2] ||
  "http://127.0.0.1:8877/webclient/client-wasm/build/link/startup_harness.html";
const outputDir = path.resolve(
  process.env.OPENWYD_OFFLINE_HD_OUTPUT ||
  path.join(repoRoot, "webclient/client-wasm/build/reports/optimized-offline-hd-compare"),
);
const width = Number.parseInt(process.env.OPENWYD_OFFLINE_HD_WIDTH || "3840", 10);
const height = Number.parseInt(process.env.OPENWYD_OFFLINE_HD_HEIGHT || "2160", 10);
const scenarioPath = process.env.OPENWYD_OFFLINE_HD_SCENARIO
  ? path.resolve(process.env.OPENWYD_OFFLINE_HD_SCENARIO)
  : "";
const scenarioFrame = Number.parseInt(
  process.env.OPENWYD_OFFLINE_HD_SCENARIO_FRAME || "0",
  10,
);
const terrainBatchEnabled =
  process.env.OPENWYD_OFFLINE_HD_TERRAIN_BATCH !== "0";
const compareTerrainBatch =
  process.env.OPENWYD_OFFLINE_HD_COMPARE_TERRAIN_BATCH === "1";
const actorMaterialsEnabled =
  process.env.OPENWYD_ACTOR_MATERIALS !== "0";
const compareActorMaterials =
  process.env.OPENWYD_COMPARE_ACTOR_MATERIALS === "1";
const scenarioBytes = scenarioPath ? [...fs.readFileSync(scenarioPath)] : null;
const profileDir = process.env.OPENWYD_OFFLINE_HD_PROFILE
  ? path.resolve(process.env.OPENWYD_OFFLINE_HD_PROFILE)
  : fs.mkdtempSync(path.join(os.tmpdir(), "openwyd-offline-hd-"));
fs.mkdirSync(profileDir, { recursive: true });
fs.mkdirSync(outputDir, { recursive: true });

const result = {
  ok: false,
  baseUrl,
  viewport: { width, height, dpr: 1 },
  captures: {},
  errors: [],
};

const context = await chromium.launchPersistentContext(profileDir, {
  ...chromiumLaunchOptions({ headless: true }),
  headless: true,
  viewport: { width, height },
  deviceScaleFactor: 1,
});
for (const page of context.pages()) await page.close();

async function capture(
  label,
  enabled,
  batchEnabled = terrainBatchEnabled,
  actorMaterials = actorMaterialsEnabled,
) {
  const page = await context.newPage();
  const errors = [];
  page.on("console", message => {
    if (message.type() === "error") errors.push(message.text());
  });
  page.on("pageerror", error => errors.push(error.message));
  const url = new URL(baseUrl);
  for (const [key, value] of Object.entries({
    mode: "play",
    renderer: "native-webgl2",
    displayMode: "optimized",
    quality: "quality",
    uiScale: "100",
    fps: "60",
    state: "0",
    fieldMode: "real",
    tickMs: "16",
    autoboot: "0",
    autostart: "0",
    quiet: "1",
  })) url.searchParams.set(key, value);
  await page.goto(url.toString(), { waitUntil: "load", timeout: 240000 });
  await page.waitForFunction(() => window.__runtimeReady === true, null, { timeout: 240000 });
  const telemetry = await page.evaluate(({
    flag,
    scenarioBytes,
    scenarioFrame,
    terrainBatchEnabled,
    actorMaterialsEnabled,
  }) => {
    window.stopAutoTick?.();
    document.body.classList.remove("loading");
    document.querySelector(".display-controls")?.style.setProperty("display", "none", "important");
    Module.print = () => {};
    Module.printErr = () => {};
    Module._wyd_d3d9_set_optimized_offline_hd_enabled(flag);
    Module._wyd_d3d9_set_native_terrain_batch_enabled(
      terrainBatchEnabled ? 1 : 0,
    );
    Module._wyd_d3d9_set_optimized_actor_materials_enabled(
      actorMaterialsEnabled ? 1 : 0,
    );
    Module._wyd_debug_set_fake_time?.(0);
    Module._wyd_compare_random_arm?.(0x4f50454e);
    if (Module._wyd_boot_client(0) !== 1) throw new Error("boot failed");
    if (scenarioBytes) {
      const data = Uint8Array.from(scenarioBytes);
      const pointer = Module._malloc(data.length);
      Module.HEAPU8.set(data, pointer);
      const loaded = Module._wyd_lab_load_scenario(pointer, data.length);
      Module._free(pointer);
      if (!loaded || !Module._wyd_lab_show(scenarioFrame)) {
        throw new Error("Lab scenario was rejected");
      }
      for (let index = 0; index < scenarioFrame + 32; index += 1) {
        if (Module._wyd_tick_client() < 0) throw new Error("scenario tick failed");
        if (!Module._wyd_lab_is_pending()) break;
      }
      if (Module._wyd_lab_is_pending()) {
        throw new Error("Lab scenario did not reach its requested frame");
      }
    } else {
      Module._wyd_set_field_mode(1);
      Module._wyd_set_game_state(0);
      for (let index = 0; index < 63; index += 1) {
        Module._wyd_debug_advance_fake_time?.(16);
        Module._wyd_tick_client();
      }
    }
    return {
      enabled: Module._wyd_d3d9_optimized_offline_hd_enabled(),
      loaded: Module._wyd_d3d9_optimized_offline_hd_loaded(),
      rejected: Module._wyd_d3d9_optimized_offline_hd_rejected(),
      sourcePixels: Module._wyd_d3d9_optimized_offline_hd_source_pixels(),
      physicalPixels: Module._wyd_d3d9_optimized_offline_hd_physical_pixels(),
      samples: Array.from(
        { length: Module._wyd_d3d9_optimized_offline_hd_sample_count() },
        (_, index) => Module.UTF8ToString(Module._wyd_d3d9_optimized_offline_hd_sample(index)),
      ),
      drawnTexturePaths: Array.from(
        { length: Module._wyd_d3d9_drawn_texture_path_count() },
        (_, index) => Module.UTF8ToString(Module._wyd_d3d9_drawn_texture_path(index)),
      ),
      nativeCommands: Module._wyd_native_renderer_last_command_count(),
      nativeFallbacks: Module._wyd_native_renderer_last_fallback_draws(),
      terrainBatchEnabled: Module._wyd_d3d9_native_terrain_batch_enabled(),
      terrainBatchQuads: Module._wyd_d3d9_native_terrain_batch_quads(),
      terrainGpuBatches: Module._wyd_d3d9_native_terrain_gpu_batches(),
      terrainUploadedVertices: Module._wyd_d3d9_native_terrain_uploaded_vertices(),
      actorMaterialsEnabled: Module._wyd_d3d9_optimized_actor_materials_enabled(),
      actorMaterialsLoaded: Module._wyd_d3d9_optimized_actor_materials_loaded(),
      actorMaterialsRejected: Module._wyd_d3d9_optimized_actor_materials_rejected(),
      glErrors: Module._wyd_d3d9_gl_error_total(),
      frameTime: Module._wyd_debug_get_time(),
      camera: [
        Module._wyd_debug_camera_x(),
        Module._wyd_debug_camera_y(),
        Module._wyd_debug_camera_z(),
        Module._wyd_debug_camera_h(),
        Module._wyd_debug_camera_v(),
      ],
    };
  }, {
    flag: enabled ? 1 : 0,
    scenarioBytes,
    scenarioFrame,
    terrainBatchEnabled: batchEnabled,
    actorMaterialsEnabled: actorMaterials,
  });
  const full = path.join(outputDir, `${label}-full.png`);
  await page.locator("#canvas").screenshot({ path: full });
  await page.close();
  result.errors.push(...errors.map(error => `${label}: ${error}`));
  return {
    full: path.relative(repoRoot, full).replaceAll("\\", "/"),
    telemetry,
  };
}

try {
  result.captures.off = compareActorMaterials
    ? await capture("actor-materials-off", true, terrainBatchEnabled, false)
    : compareTerrainBatch
      ? await capture("terrain-batch-off", true, false)
      : await capture("offline-hd-off", false);
  result.captures.on = compareActorMaterials
    ? await capture("actor-materials-on", true, terrainBatchEnabled, true)
    : compareTerrainBatch
      ? await capture("terrain-batch-on", true, true)
      : await capture("offline-hd-on", true);
  const off = result.captures.off.telemetry;
  const on = result.captures.on.telemetry;
  const commonChecks = result.errors.length === 0 &&
      off.glErrors === 0 && on.glErrors === 0 &&
      off.nativeFallbacks === 0 && on.nativeFallbacks === 0 &&
      off.frameTime === on.frameTime &&
      JSON.stringify(off.camera) === JSON.stringify(on.camera);
  result.ok = compareActorMaterials
    ? commonChecks &&
      off.enabled === 1 && on.enabled === 1 &&
      off.loaded > 0 && on.loaded === off.loaded &&
      off.actorMaterialsEnabled === 0 && off.actorMaterialsLoaded === 0 &&
      on.actorMaterialsEnabled === 1 && on.actorMaterialsLoaded > 0 &&
      on.actorMaterialsRejected === 0
    : compareTerrainBatch
    ? commonChecks &&
      off.enabled === 1 && on.enabled === 1 &&
      off.loaded > 0 && on.loaded === off.loaded &&
      off.terrainBatchEnabled === 0 && off.terrainBatchQuads === 0 &&
      on.terrainBatchEnabled === 1 && on.terrainBatchQuads > 0
    : commonChecks &&
      off.enabled === 0 && off.loaded === 0 &&
      on.enabled === 1 && on.loaded > 0 && on.rejected === 0 &&
      on.physicalPixels === on.sourcePixels * 16;
} catch (error) {
  result.errors.push(error?.stack || error?.message || String(error));
} finally {
  await context.close();
  fs.writeFileSync(path.join(outputDir, "report.json"), `${JSON.stringify(result, null, 2)}\n`);
}

console.log(JSON.stringify(result, null, 2));
process.exit(result.ok ? 0 : 1);
