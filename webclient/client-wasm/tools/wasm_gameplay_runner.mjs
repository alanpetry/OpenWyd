#!/usr/bin/env node

import crypto from "node:crypto";
import fs from "node:fs/promises";
import path from "node:path";
import process from "node:process";
import { pathToFileURL } from "node:url";
import playwrightPkg from "../../node_modules/playwright/index.js";
import { chromiumLaunchOptions } from "../../tools/playwright_portable_browser.mjs";
import {
  findGameplayScenario,
  GAMEPLAY_SCENARIOS,
  WASM_GAMEPLAY_CATALOG_SCHEMA,
  WASM_GAMEPLAY_CATALOG_VERSION,
} from "./wasm_gameplay_scenarios.mjs";

const { chromium } = playwrightPkg;

export const GAME_STATES = Object.freeze({
  FIELD: 0,
  SELECT_CHAR: 5,
  SELECT_SERVER: 7,
});

export const INPUT_MESSAGES = Object.freeze({
  KEY_DOWN: 0x100,
  KEY_UP: 0x101,
  CHAR: 0x102,
  MOUSE_MOVE: 0x200,
  LEFT_DOWN: 0x201,
  LEFT_UP: 0x202,
});

const REQUIRED_EXPORTS = Object.freeze([
  "_wyd_tick_client",
  "_wyd_shutdown_client",
  "_wyd_get_game_state",
  "_wyd_get_scene_type",
  "_wyd_debug_set_fake_time",
  "_wyd_debug_advance_fake_time",
  "_wyd_debug_selectserver_login",
  "_wyd_mouse_event",
  "_wyd_key_event",
  "_wyd_selchar_initialized",
  "_wyd_selchar_char_count",
  "_wyd_selchar_human_present",
  "_wyd_selchar_name",
  "_wyd_control_exists",
  "_wyd_control_visible",
  "_wyd_control_enabled",
  "_wyd_control_abs_x",
  "_wyd_control_abs_y",
  "_wyd_control_width",
  "_wyd_control_height",
  "_wyd_control_last_mouse_processed_type",
  "_wyd_control_last_mouse_processed_x",
  "_wyd_control_last_mouse_processed_y",
  "_wyd_field_debug_fixture_used",
  "_wyd_field_initialized",
  "_wyd_field_has_ground",
  "_wyd_field_has_my_human",
  "_wyd_field_critical_error",
  "_wyd_field_message_box_visible",
  "_wyd_field_message_box_message",
  "_wyd_field_myhuman_x",
  "_wyd_field_myhuman_y",
  "_wyd_field_myhuman_id",
  "_wyd_field_myhuman_attack_dest_id",
  "_wyd_field_mouse_over_human_id",
  "_wyd_field_visible_human_count",
  "_wyd_field_visible_human_limit",
  "_wyd_field_visible_human_id",
  "_wyd_field_visible_human_x",
  "_wyd_field_visible_human_y",
  "_wyd_field_myhuman_sent_motion",
  "_wyd_field_myhuman_last_route_index",
  "_wyd_field_myhuman_max_route_index",
  "_wyd_field_myhuman_target_x",
  "_wyd_field_myhuman_target_y",
  "_wyd_field_myhuman_move_to_x",
  "_wyd_field_myhuman_move_to_y",
  "_wyd_field_pick_at",
  "_wyd_field_last_pick_x",
  "_wyd_field_last_pick_z",
  "_wyd_socket_bytes_sent",
  "_wyd_socket_bytes_received",
  "_wyd_socket_last_sent_opcode",
  "_wyd_socket_last_recv_opcode",
  "_wyd_d3d9_gl_error_total",
  "_wyd_d3d9_present_calls",
]);

const DEFAULTS = Object.freeze({
  url: "http://127.0.0.1:8877/webclient/client-wasm/build/link/startup_harness.html",
  socketProxy: "ws://127.0.0.1:8282/",
  host: "127.0.0.1",
  account: "CMPWASM",
  password: "compare123",
  characterPassword: "1234",
  characterName: "HTWASM",
  artifactsRoot: "artifacts/openwyd_compare/wasm-gameplay",
  scenario: "city-portal",
  repeat: 1,
  tickMs: 100,
  yieldMs: 10,
  timeoutMs: 120000,
  selectCharMaxTicks: 600,
  fieldMaxTicks: 900,
  teleportMaxTicks: 160,
  portalMaxTicks: 360,
  movementMaxTicks: 120,
  interactionMaxTicks: 80,
  prepareChat: "",
  prepareChatCooldownTicks: 65,
  prepareChatMaxTicks: 180,
  prepareChatSettleTicks: 21,
  ringSize: 80,
  headless: true,
  stopAfterSelectChar: false,
});

export class GameplayFailure extends Error {
  constructor(code, message, details = {}, kind = "bug") {
    super(message);
    this.name = "GameplayFailure";
    this.code = code;
    this.details = details;
    this.kind = kind;
  }
}

function positiveInteger(value, fallback) {
  const parsed = Number.parseInt(value, 10);
  return Number.isFinite(parsed) && parsed > 0 ? parsed : fallback;
}

export function parseArguments(argv = process.argv.slice(2)) {
  const options = { ...DEFAULTS };
  const valued = new Map([
    ["--url", "url"],
    ["--socket-proxy", "socketProxy"],
    ["--host", "host"],
    ["--account", "account"],
    ["--password", "password"],
    ["--character-password", "characterPassword"],
    ["--character-name", "characterName"],
    ["--artifacts-root", "artifactsRoot"],
    ["--scenario", "scenario"],
    ["--prepare-chat", "prepareChat"],
  ]);
  const integerValued = new Map([
    ["--repeat", "repeat"],
    ["--tick-ms", "tickMs"],
    ["--yield-ms", "yieldMs"],
    ["--timeout-ms", "timeoutMs"],
    ["--select-char-max-ticks", "selectCharMaxTicks"],
    ["--field-max-ticks", "fieldMaxTicks"],
    ["--teleport-max-ticks", "teleportMaxTicks"],
    ["--portal-max-ticks", "portalMaxTicks"],
    ["--movement-max-ticks", "movementMaxTicks"],
    ["--interaction-max-ticks", "interactionMaxTicks"],
    ["--prepare-chat-max-ticks", "prepareChatMaxTicks"],
    ["--ring-size", "ringSize"],
  ]);

  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    if (argument === "--headed") {
      options.headless = false;
      continue;
    }
    if (argument === "--headless") {
      options.headless = true;
      continue;
    }
    if (argument === "--stop-after-selectchar") {
      options.stopAfterSelectChar = true;
      continue;
    }
    if (argument === "--help" || argument === "-h") {
      options.help = true;
      continue;
    }
    if (valued.has(argument) && argv[index + 1]) {
      options[valued.get(argument)] = argv[index + 1];
      index += 1;
      continue;
    }
    if (integerValued.has(argument) && argv[index + 1]) {
      const key = integerValued.get(argument);
      options[key] = positiveInteger(argv[index + 1], options[key]);
      index += 1;
      continue;
    }
    throw new Error(`unknown or incomplete argument: ${argument}`);
  }
  return options;
}

export function buildHarnessUrl(options = {}) {
  const merged = { ...DEFAULTS, ...options };
  const url = new URL(merged.url);
  url.searchParams.set("mode", "play");
  url.searchParams.set("screen", "selectserver");
  url.searchParams.set("state", String(GAME_STATES.SELECT_SERVER));
  url.searchParams.set("logical", "800x600");
  url.searchParams.set("fit", "contain");
  url.searchParams.set("fieldMode", "real");
  url.searchParams.set("socketProxy", merged.socketProxy);
  url.searchParams.set("host", merged.host);
  url.searchParams.set("account", merged.account);
  url.searchParams.set("password", merged.password);
  url.searchParams.set("autoboot", "1");
  url.searchParams.set("autostart", "0");
  url.searchParams.set("quiet", "1");
  return url.toString();
}

export function classifyFatalConsole(type, text, location = {}) {
  const normalizedType = String(type || "").toLowerCase();
  const normalizedText = String(text || "");
  const locationUrl = String(location?.url || "");
  if (normalizedType === "pageerror") return true;
  if (normalizedType !== "error") return false;
  return !/favicon\.ico/i.test(`${normalizedText} ${locationUrl}`);
}

export function selectionCandidatePoints(width = 800, height = 600) {
  const modelCenters = [
    [128, 380],
    [285, 380],
    [452, 380],
    [616, 380],
  ];
  const validatedTape = [
    [294, 325],
    [453, 325],
    [504, 281],
    [347, 281],
    [310, 382],
  ];
  const sequence = [...modelCenters, ...validatedTape];
  return Array.from({ length: 3 }, (_, pass) => (
    sequence.map(([x, y], tapeIndex) => ({
      x: Math.round((x / 800) * width),
      y: Math.round((y / 600) * height),
      pass: pass + 1,
      tapeIndex,
    }))
  )).flat().slice(0, 20);
}

export function groundCandidatePoints(width = 800, height = 600) {
  return [
    [0.70, 0.58], [0.62, 0.62], [0.78, 0.52], [0.55, 0.55],
    [0.34, 0.58], [0.26, 0.52], [0.48, 0.66], [0.82, 0.66],
  ].map(([x, y]) => ({
    x: Math.round(x * width),
    y: Math.round(y * height),
  }));
}

export function targetCandidatePoints(width = 800, height = 600) {
  const points = [];
  for (let y = 90; y <= 450; y += 45) {
    for (let x = 80; x <= 720; x += 40) {
      points.push({
        x: Math.round((x / 800) * width),
        y: Math.round((y / 600) * height),
      });
    }
  }
  return points;
}

export function movementObserved(before, after) {
  if (!before?.field || !after?.field || after.gameState !== GAME_STATES.FIELD) return false;
  const dx = Number(after.field.myHumanX) - Number(before.field.myHumanX);
  const dy = Number(after.field.myHumanY) - Number(before.field.myHumanY);
  return Number.isFinite(dx) && Number.isFinite(dy) && Math.hypot(dx, dy) >= 2;
}

export function movementRouteObserved(before, after, pick = null) {
  if (!before?.field || !after?.field || after.gameState !== GAME_STATES.FIELD) return false;
  const routeAdvanced = Number(after.field.maxRouteIndex) > Number(before.field.maxRouteIndex)
    || Number(after.field.lastRouteIndex) !== Number(before.field.lastRouteIndex);
  const becameActive = (
    Number(after.field.moving) === 1
    || Number(after.field.progressRate) > 0
  ) && (
    Number(before.field.moving) !== 1
    && !(Number(before.field.progressRate) > 0)
  );
  const targetMatchesPick = pick && [
    [after.field.targetX, after.field.targetY],
    [after.field.moveToX, after.field.moveToY],
  ].some(([x, y]) => (
    Number.isFinite(Number(x))
    && Number.isFinite(Number(y))
    && Math.hypot(Number(x) - Number(pick.worldX), Number(y) - Number(pick.worldY)) <= 3.5
  ));
  return routeAdvanced || becameActive || Boolean(targetMatchesPick);
}

export function targetInteractionObserved(before, after, targetId) {
  if (!after?.field || after.gameState !== GAME_STATES.FIELD) return false;
  const attackTargeted = Number(after.field.attackDestId) === Number(targetId);
  const packetSent = Number(after.socket?.bytesSent) > Number(before?.socket?.bytesSent);
  return attackTargeted && packetSent;
}

export function interactionTargets(snapshot) {
  const playerId = Number(snapshot?.field?.myHumanId || 0);
  const playerX = Number(snapshot?.field?.myHumanX);
  const playerY = Number(snapshot?.field?.myHumanY);
  return (snapshot?.field?.visibleHumans || [])
    .filter((human) => (
      Number(human?.id) > 0
      && Number(human.id) !== playerId
    ))
    .map((human) => ({
      ...human,
      distanceFromPlayer: [playerX, playerY, Number(human.x), Number(human.y)]
        .every(Number.isFinite)
        ? Math.hypot(Number(human.x) - playerX, Number(human.y) - playerY)
        : Number.POSITIVE_INFINITY,
    }))
    .sort((left, right) => (
      (Number(right.hp) > 0 ? 1 : 0) - (Number(left.hp) > 0 ? 1 : 0)
      ||
      left.distanceFromPlayer - right.distanceFromPlayer
      || Number(left.id) - Number(right.id)
    ));
}

export function targetHitCandidatePoints(projection, width = 800, height = 600) {
  if (!projection) return [];
  const offsetsX = [0, -8, 8, -16, 16];
  const offsetsY = [-18, -32, -46, -60, -74, -88, -4];
  const points = [];
  for (const dy of offsetsY) {
    for (const dx of offsetsX) {
      const x = Math.round(Number(projection.screenX) + dx);
      const y = Math.round(Number(projection.screenY) + dy);
      if (x > 0 && x < width - 1 && y > 0 && y < height - 1) {
        points.push({ x, y, dx, dy });
      }
    }
  }
  return points;
}

export function portalRegionContains(region, x, y) {
  return Number(x) >= Number(region.minX)
    && Number(x) <= Number(region.maxX)
    && Number(y) >= Number(region.minY)
    && Number(y) <= Number(region.maxY);
}

export function primaryMessageBox(snapshot) {
  return {
    id: 4617,
    visible: Number(snapshot?.field?.messageBoxVisible || 0),
    message: Number(snapshot?.field?.messageBoxMessage || 0),
  };
}

export function visibleControlCoversPoint(control, x, y) {
  if (
    !control
    || control.exists !== 1
    || control.visible !== 1
    || Number(control.width) <= 0
    || Number(control.height) <= 0
  ) {
    return false;
  }
  return Number(x) >= Number(control.x)
    && Number(x) < Number(control.x) + Number(control.width)
    && Number(y) >= Number(control.y)
    && Number(y) < Number(control.y) + Number(control.height);
}

export function portalPickIsSafe(pick, coveringControl = null) {
  return Boolean(pick)
    && Number(pick.screenY) > 100
    && !visibleControlCoversPoint(
      coveringControl,
      Number(pick.screenX),
      Number(pick.screenY),
    );
}

export function portalProjectionIsStable(
  candidate,
  postMovePick,
  targetX,
  targetY,
  region,
  coveringControl = null,
) {
  if (!candidate || !postMovePick) return false;
  const projectionDelta = Math.hypot(
    Number(postMovePick.worldX) - Number(candidate.worldX),
    Number(postMovePick.worldY) - Number(candidate.worldY),
  );
  const targetDistance = Math.hypot(
    Number(postMovePick.worldX) - Number(targetX),
    Number(postMovePick.worldY) - Number(targetY),
  );
  return Number.isFinite(projectionDelta)
    && projectionDelta <= 0.5
    && Number.isFinite(targetDistance)
    && targetDistance <= 3.5
    && portalRegionContains(region, postMovePick.worldX, postMovePick.worldY)
    && portalPickIsSafe(postMovePick, coveringControl);
}

export function coveredPortalPickAdjustment(
  pick,
  coveringControl,
  improvingVerticalDirection = -1,
) {
  if (!pick || !visibleControlCoversPoint(
    coveringControl,
    Number(pick.screenX),
    Number(pick.screenY),
  )) {
    return null;
  }
  const verticalDirection = Math.sign(Number(improvingVerticalDirection)) || -1;
  if (Number(pick.screenY) < 150) {
    return {
      dx: 0,
      dy: verticalDirection * 40,
      reason: "build-vertical-clearance-before-horizontal",
    };
  }
  const controlCenterX = Number(coveringControl.x) + Number(coveringControl.width) / 2;
  return {
    dx: controlCenterX < 400 ? 40 : -40,
    dy: 0,
    reason: "small-horizontal-step-off-visible-control",
  };
}

function routeTelemetry(snapshot) {
  const field = snapshot?.field || {};
  return {
    playerX: field.myHumanX,
    playerY: field.myHumanY,
    motion: field.motion,
    sentMotion: field.sentMotion,
    moving: field.moving,
    progressRate: field.progressRate,
    lastRouteIndex: field.lastRouteIndex,
    maxRouteIndex: field.maxRouteIndex,
    targetX: field.targetX,
    targetY: field.targetY,
    moveToX: field.moveToX,
    moveToY: field.moveToY,
  };
}

export function fieldReadinessProblems(snapshot) {
  const problems = [];
  if (snapshot?.gameState !== GAME_STATES.FIELD) problems.push("state-not-field");
  if (snapshot?.field?.debugFixtureUsed !== 0) problems.push("fixture-not-zero");
  if (snapshot?.field?.criticalError !== 0) problems.push("field-critical-error");
  if (snapshot?.field?.initialized !== 1) problems.push("field-not-initialized");
  if (snapshot?.field?.hasGround !== 1) problems.push("field-ground-missing");
  if (snapshot?.field?.hasMyHuman !== 1) problems.push("field-player-missing");
  return problems;
}

export function fieldReady(snapshot) {
  return fieldReadinessProblems(snapshot).length === 0;
}

export function teleportObserved(before, after, evidence = {}) {
  if (!before?.field || !after?.field || after.gameState !== GAME_STATES.FIELD) return false;
  const beforeX = Number(before.field.myHumanX);
  const beforeY = Number(before.field.myHumanY);
  const afterX = Number(after.field.myHumanX);
  const afterY = Number(after.field.myHumanY);
  const moved = [beforeX, beforeY, afterX, afterY].every(Number.isFinite)
    && Math.hypot(afterX - beforeX, afterY - beforeY) >= 8;
  const mapChanged = before.field.mapX !== after.field.mapX || before.field.mapY !== after.field.mapY;
  const protocolCompleted = evidence.useItemSent === true && evidence.serverActivityAfterUse === true;
  return moved || mapChanged || protocolCompleted;
}

export function shouldCapture(reason) {
  return reason === "checkpoint" || reason === "failure";
}

export function issueSignature(issue) {
  const stableCode = /^WASM-GP-\d{4}$/.test(issue.code || "") ? "" : (issue.code || "");
  return [
    issue.kind || "bug",
    stableCode,
    issue.stage || "",
    issue.gameState ?? "",
    issue.lastSentOpcode ?? "",
    issue.lastRecvOpcode ?? "",
  ].join("|");
}

export class GameplayCatalog {
  constructor(runId, startedAt = new Date().toISOString()) {
    this.document = {
      schema: WASM_GAMEPLAY_CATALOG_SCHEMA,
      schemaVersion: WASM_GAMEPLAY_CATALOG_VERSION,
      runId,
      startedAt,
      completedAt: null,
      runtime: {
        browserLaunches: 0,
        contextsCreated: 0,
        pageSessions: 0,
      },
      scenarios: [],
      issues: [],
    };
    this.issueBySignature = new Map();
    this.nextBugNumber = 1;
  }

  addIssue(issue) {
    const normalized = { occurrences: 1, ...issue };
    const signature = issueSignature(normalized);
    const existing = this.issueBySignature.get(signature);
    if (existing) {
      existing.occurrences += 1;
      return existing;
    }
    if (!normalized.code && normalized.kind !== "blocker") {
      normalized.code = `WASM-GP-${String(this.nextBugNumber).padStart(4, "0")}`;
      this.nextBugNumber += 1;
    }
    normalized.signature = issueSignature(normalized);
    this.document.issues.push(normalized);
    this.issueBySignature.set(normalized.signature, normalized);
    return normalized;
  }

  finish() {
    this.document.completedAt = new Date().toISOString();
    this.document.ok = this.document.scenarios.length > 0
      && this.document.scenarios.every((scenario) => scenario.ok === true)
      && this.document.issues.length === 0;
    return this.document;
  }
}

export async function tickWithYield(page, { tickMs = DEFAULTS.tickMs, yieldMs = DEFAULTS.yieldMs } = {}) {
  const tickResult = await page.evaluate((delta) => {
    if (delta > 0 && typeof Module._wyd_debug_advance_fake_time === "function") {
      Module._wyd_debug_advance_fake_time(delta >>> 0);
    }
    return Module._wyd_tick_client();
  }, tickMs);
  await page.waitForTimeout(yieldMs);
  return tickResult;
}

export async function readSnapshot(page) {
  return page.evaluate(() => {
    const M = window.Module || {};
    const call = (name, ...args) => (typeof M[name] === "function" ? M[name](...args) : null);
    const text = (name, ...args) => {
      const pointer = call(name, ...args);
      return pointer && typeof M.UTF8ToString === "function" ? M.UTF8ToString(pointer >>> 0) : "";
    };
    const control = (id) => ({
      id,
      exists: call("_wyd_control_exists", id),
      visible: call("_wyd_control_visible", id),
      enabled: call("_wyd_control_enabled", id),
      selectEnabled: call("_wyd_control_select_enabled", id),
      selected: call("_wyd_control_selected", id),
      x: call("_wyd_control_abs_x", id),
      y: call("_wyd_control_abs_y", id),
      width: call("_wyd_control_width", id),
      height: call("_wyd_control_height", id),
    });
    const gameState = call("_wyd_get_game_state");
    const visibleHumanCount = Math.max(
      0,
      Number(call("_wyd_field_visible_human_count") || 0),
    );
    const exportedVisibleHumanLimit = Number(call("_wyd_field_visible_human_limit"));
    const visibleHumanLimit = Math.max(0, Math.min(
      32,
      visibleHumanCount,
      Number.isFinite(exportedVisibleHumanLimit) && exportedVisibleHumanLimit > 0
        ? exportedVisibleHumanLimit
        : visibleHumanCount,
    ));
    const visibleHumans = [];
    for (let index = 0; index < visibleHumanLimit; index += 1) {
      const id = call("_wyd_field_visible_human_id", index);
      if (!id) continue;
      visibleHumans.push({
        index,
        id,
        x: call("_wyd_field_visible_human_x", index),
        y: call("_wyd_field_visible_human_y", index),
        hp: call("_wyd_field_visible_human_hp", index),
        maxHp: call("_wyd_field_visible_human_max_hp", index),
        motion: call("_wyd_field_visible_human_motion", index),
        classId: call("_wyd_field_visible_human_class_id", index),
      });
    }
    return {
      capturedAt: new Date().toISOString(),
      fakeTime: call("_wyd_debug_get_time"),
      gameState,
      stateName: text("_wyd_get_state_name", gameState),
      sceneType: call("_wyd_get_scene_type"),
      placeholder: call("_wyd_state_is_placeholder"),
      presentCalls: call("_wyd_d3d9_present_calls"),
      drawCalls: call("_wyd_d3d9_draw_calls"),
      glErrorTotal: call("_wyd_d3d9_gl_error_total"),
      glErrorLast: call("_wyd_d3d9_gl_error_last"),
      socket: {
        host: text("_wyd_socket_last_host"),
        proxyUrl: text("_wyd_socket_last_proxy_url"),
        port: call("_wyd_socket_last_port"),
        connectResult: call("_wyd_socket_last_connect_result"),
        lastError: call("_wyd_socket_last_error"),
        bytesSent: call("_wyd_socket_bytes_sent"),
        bytesReceived: call("_wyd_socket_bytes_received"),
        lastSentOpcode: call("_wyd_socket_last_sent_opcode"),
        lastRecvOpcode: call("_wyd_socket_last_recv_opcode"),
        callbacks: call("_wyd_socket_wasm_message_callbacks"),
        buffered: call("_wyd_socket_wasm_recv_buffered"),
      },
      selectChar: {
        initialized: call("_wyd_selchar_initialized"),
        charCount: call("_wyd_selchar_char_count"),
        humans: [0, 1, 2, 3].map((slot) => ({
          slot,
          present: call("_wyd_selchar_human_present", slot),
          name: text("_wyd_selchar_name", slot),
        })),
        detailPanel: control(1282),
        loginButton: control(4612),
        deleteButton: control(4615),
      },
      controls: {
        eventCount: call("_wyd_control_event_count"),
        lastEventId: call("_wyd_control_last_event_id"),
        lastEventType: call("_wyd_control_last_event_type"),
        lastMouseId: call("_wyd_control_last_mouse_processed_id"),
        lastMouseFlags: call("_wyd_control_last_mouse_processed_flags"),
        lastMouseType: call("_wyd_control_last_mouse_processed_type"),
        lastMouseX: call("_wyd_control_last_mouse_processed_x"),
        lastMouseY: call("_wyd_control_last_mouse_processed_y"),
      },
      field: {
        debugFixtureUsed: call("_wyd_field_debug_fixture_used"),
        initialized: call("_wyd_field_initialized"),
        hasGround: call("_wyd_field_has_ground"),
        hasMyHuman: call("_wyd_field_has_my_human"),
        criticalError: call("_wyd_field_critical_error"),
        messageBoxVisible: call("_wyd_field_message_box_visible"),
        messageBoxMessage: call("_wyd_field_message_box_message"),
        mapX: call("_wyd_field_map_x"),
        mapY: call("_wyd_field_map_y"),
        myHumanX: call("_wyd_field_myhuman_x"),
        myHumanY: call("_wyd_field_myhuman_y"),
        myHumanId: call("_wyd_field_myhuman_id"),
        myHumanName: text("_wyd_field_myhuman_name"),
        hp: call("_wyd_field_myhuman_hp"),
        maxHp: call("_wyd_field_myhuman_max_hp"),
        motion: call("_wyd_field_myhuman_motion"),
        sentMotion: call("_wyd_field_myhuman_sent_motion"),
        lastRouteIndex: call("_wyd_field_myhuman_last_route_index"),
        maxRouteIndex: call("_wyd_field_myhuman_max_route_index"),
        targetX: call("_wyd_field_myhuman_target_x"),
        targetY: call("_wyd_field_myhuman_target_y"),
        moveToX: call("_wyd_field_myhuman_move_to_x"),
        moveToY: call("_wyd_field_myhuman_move_to_y"),
        attackDestId: call("_wyd_field_myhuman_attack_dest_id"),
        mouseOverHumanId: call("_wyd_field_mouse_over_human_id"),
        moving: call("_wyd_field_myhuman_moving"),
        progressRate: call("_wyd_field_myhuman_progress_rate"),
        visibleHumanCount,
        visibleHumans,
        objectCount: call("_wyd_field_object_count"),
        totalDraws: call("_wyd_field_visual_total_draws"),
      },
    };
  });
}

function safeFilePart(value) {
  return String(value || "capture").replace(/[^a-z0-9_.-]+/gi, "-").replace(/^-+|-+$/g, "");
}

export class PersistentGameplayRunner {
  constructor(options = {}, dependencies = {}) {
    this.options = { ...DEFAULTS, ...options };
    this.browserType = dependencies.browserType || chromium;
    this.launchOptions = dependencies.launchOptions || chromiumLaunchOptions;
    this.browser = null;
    this.context = null;
    this.catalog = null;
    this.runDirectory = null;
    this.sessionNumber = 0;
  }

  async start(runId = null) {
    if (this.browser && this.context) return;
    const resolvedRunId = runId || `${new Date().toISOString().replace(/[:.]/g, "-")}-${crypto.randomUUID().slice(0, 8)}`;
    this.runDirectory = path.resolve(this.options.artifactsRoot, resolvedRunId);
    await fs.mkdir(this.runDirectory, { recursive: true });
    this.catalog = new GameplayCatalog(resolvedRunId);
    const launchOptions = this.launchOptions({
      headless: this.options.headless,
      args: [
        "--enable-webgl",
        "--ignore-gpu-blocklist",
        "--use-angle=swiftshader",
        "--enable-unsafe-swiftshader",
      ],
    });
    this.browser = await this.browserType.launch(launchOptions);
    this.catalog.document.runtime.browserLaunches += 1;
    this.context = await this.browser.newContext({
      viewport: { width: 800, height: 600 },
      deviceScaleFactor: 1,
    });
    this.catalog.document.runtime.contextsCreated += 1;
  }

  async close() {
    if (this.context) await this.context.close().catch(() => {});
    if (this.browser) await this.browser.close().catch(() => {});
    this.context = null;
    this.browser = null;
  }

  async writeProgress(stage, details = {}) {
    if (!this.runDirectory) return;
    await fs.writeFile(
      path.join(this.runDirectory, "progress.json"),
      `${JSON.stringify({
        schema: WASM_GAMEPLAY_CATALOG_SCHEMA,
        runId: this.catalog?.document?.runId || null,
        stage,
        updatedAt: new Date().toISOString(),
        ...details,
      }, null, 2)}\n`,
      "utf8",
    );
  }

  async capture(page, label, reason) {
    if (!shouldCapture(reason) || !page || page.isClosed()) return null;
    const filename = `${String(this.sessionNumber).padStart(2, "0")}-${safeFilePart(label)}.png`;
    const output = path.join(this.runDirectory, filename);
    await page.locator("#canvas").screenshot({ path: output });
    return output;
  }

  pushRing(session, snapshot) {
    session.ring.push(snapshot);
    while (session.ring.length > this.options.ringSize) session.ring.shift();
  }

  assertNoFatalEvents(session, stage) {
    if (session.fatalEvents.length === 0) return;
    throw new GameplayFailure(
      null,
      `fatal browser event during ${stage}: ${session.fatalEvents.at(-1).text}`,
      { stage, browserEvents: session.fatalEvents.slice(-20) },
    );
  }

  assertSnapshot(snapshot, stage) {
    if (snapshot.glErrorTotal !== null && snapshot.glErrorTotal !== 0) {
      throw new GameplayFailure(null, `WebGL error during ${stage}`, {
        stage,
        glErrorTotal: snapshot.glErrorTotal,
        glErrorLast: snapshot.glErrorLast,
      });
    }
    const socketError = Number(snapshot.socket?.lastError || 0);
    if (snapshot.socket?.bytesSent > 0 && socketError !== 0 && socketError !== 10035) {
      throw new GameplayFailure(null, `socket error ${socketError} during ${stage}`, {
        stage,
        socket: snapshot.socket,
      });
    }
    if (snapshot.gameState === GAME_STATES.FIELD) {
      if (snapshot.field.debugFixtureUsed !== 0) {
        throw new GameplayFailure(
          "WASM-GP-BLOCKER-FIELD-FIXTURE",
          "Field was entered with a WASM fixture instead of server data",
          { stage, field: snapshot.field },
          "blocker",
        );
      }
      if (snapshot.field.criticalError !== 0) {
        throw new GameplayFailure(null, "Field reported a critical error", {
          stage,
          field: snapshot.field,
        });
      }
    }
  }

  async tick(session, stage) {
    this.assertNoFatalEvents(session, stage);
    const tickResult = await tickWithYield(session.page, this.options);
    const snapshot = await readSnapshot(session.page);
    snapshot.tickResult = tickResult;
    snapshot.stage = stage;
    snapshot.logicalTick = ++session.logicalTick;
    if (session.lastPresent !== null && Number(snapshot.presentCalls) < Number(session.lastPresent)) {
      throw new GameplayFailure(null, "Present counter moved backwards", {
        stage,
        previous: session.lastPresent,
        current: snapshot.presentCalls,
      });
    }
    session.lastPresent = snapshot.presentCalls;
    this.assertSnapshot(snapshot, stage);
    this.pushRing(session, snapshot);
    this.assertNoFatalEvents(session, stage);
    return snapshot;
  }

  async tickUntil(session, predicate, maximumTicks, stage) {
    let snapshot = await readSnapshot(session.page);
    this.pushRing(session, snapshot);
    if (predicate(snapshot)) return snapshot;
    for (let index = 0; index < maximumTicks; index += 1) {
      snapshot = await this.tick(session, stage);
      if (predicate(snapshot)) return snapshot;
    }
    throw new GameplayFailure(null, `timeout waiting during ${stage}`, {
      stage,
      maximumTicks,
      lastSnapshot: snapshot,
    });
  }

  async dispatchMouse(session, message, x, y, wParam = 0, stage = "mouse-input") {
    await session.page.evaluate(({ message: msg, wParam: param, x: px, y: py }) => {
      return Module._wyd_mouse_event(msg, param, px, py, 0);
    }, { message, wParam, x, y });
    return this.tick(session, stage);
  }

  async clickClient(session, x, y, stage) {
    await this.dispatchMouse(
      session,
      INPUT_MESSAGES.MOUSE_MOVE,
      x,
      y,
      0,
      `${stage}:move`,
    );
    await this.dispatchMouse(
      session,
      INPUT_MESSAGES.LEFT_DOWN,
      x,
      y,
      1,
      `${stage}:down`,
    );
    return this.dispatchMouse(
      session,
      INPUT_MESSAGES.LEFT_UP,
      x,
      y,
      0,
      `${stage}:up`,
    );
  }

  async logicalToPagePoint(page, logicalX, logicalY) {
    return page.evaluate(({ logicalX: x, logicalY: y }) => {
      const canvas = document.getElementById("canvas");
      const rect = canvas.getBoundingClientRect();
      return {
        x: rect.left + (Number(x) * rect.width) / canvas.width,
        y: rect.top + (Number(y) * rect.height) / canvas.height,
      };
    }, { logicalX, logicalY });
  }

  async middleDragClient(session, startX, startY, endX, endY, stage) {
    const start = await this.logicalToPagePoint(session.page, startX, startY);
    const end = await this.logicalToPagePoint(session.page, endX, endY);
    await session.page.mouse.move(start.x, start.y);
    await this.tick(session, `${stage}:move`);
    await session.page.mouse.down({ button: "middle" });
    await this.tick(session, `${stage}:down`);
    await session.page.mouse.move(end.x, end.y, { steps: 8 });
    await this.tick(session, `${stage}:drag`);
    await session.page.mouse.up({ button: "middle" });
    return this.tick(session, `${stage}:up`);
  }

  async readControl(page, id) {
    return page.evaluate((controlId) => {
      const call = (name) => (
        typeof Module[name] === "function" ? Module[name](controlId) : null
      );
      return {
        id: controlId,
        exists: call("_wyd_control_exists"),
        visible: call("_wyd_control_visible"),
        enabled: call("_wyd_control_enabled"),
        x: call("_wyd_control_abs_x"),
        y: call("_wyd_control_abs_y"),
        width: call("_wyd_control_width"),
        height: call("_wyd_control_height"),
      };
    }, id);
  }

  async clickControl(session, id, stage) {
    const control = await this.readControl(session.page, id);
    if (
      control.exists !== 1
      || control.visible !== 1
      || control.enabled !== 1
      || control.width <= 0
      || control.height <= 0
    ) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-CONTROL-NOT-CLICKABLE",
        `official control ${id} is not clickable during ${stage}`,
        { stage, control },
        "blocker",
      );
    }
    const snapshot = await this.clickClient(
      session,
      Math.round(control.x + control.width / 2),
      Math.round(control.y + control.height / 2),
      stage,
    );
    return { control, snapshot };
  }

  async unlockCharacterAccount(session) {
    const dialogId = 66432;
    let dialog = await this.readControl(session.page, dialogId);
    if (dialog.visible !== 1) {
      return { required: false, unlocked: true };
    }
    const keypadIdByDigit = new Map([
      ["9", 66437],
      ["5", 66438],
      ["0", 66439],
      ["7", 66440],
      ["1", 66441],
      ["2", 66442],
      ["6", 66443],
      ["3", 66444],
      ["4", 66445],
      ["8", 66446],
    ]);
    const token = String(this.options.characterPassword || "");
    if (!/^\d{4,15}$/.test(token)) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-ACCOUNT-LOCK-TOKEN",
        "a 4-15 digit character password is required by the official account-lock dialog",
        { tokenLength: token.length },
        "blocker",
      );
    }
    const before = await readSnapshot(session.page);
    const clickedControls = [];
    for (const digit of token) {
      const controlId = keypadIdByDigit.get(digit);
      if (!controlId) {
        throw new GameplayFailure(
          "WASM-GP-BLOCKER-ACCOUNT-LOCK-KEYPAD",
          `digit ${digit} is not mapped in the deterministic official keypad`,
          { digit, tokenLength: token.length },
          "blocker",
        );
      }
      await this.clickControl(session, controlId, `account-lock:digit-${digit}`);
      clickedControls.push(controlId);
    }
    const confirmation = await this.clickControl(session, 66433, "account-lock:confirm");
    let snapshot = confirmation.snapshot;
    let passwordOpcodeSent = Number(snapshot.socket.lastSentOpcode) === 0xfde;
    let serverResponse = Number(snapshot.socket.lastRecvOpcode) === 0xfde
      && Number(snapshot.socket.bytesReceived) > Number(before.socket.bytesReceived);
    for (let index = 0; index < 40; index += 1) {
      snapshot = await this.tick(session, "account-lock:wait-server");
      dialog = await this.readControl(session.page, dialogId);
      if (Number(snapshot.socket.lastSentOpcode) === 0xfde) passwordOpcodeSent = true;
      if (
        Number(snapshot.socket.lastRecvOpcode) === 0xfde
        && Number(snapshot.socket.bytesReceived) > Number(before.socket.bytesReceived)
      ) {
        serverResponse = true;
      }
      if (index >= 8 && dialog.visible === 0 && passwordOpcodeSent && serverResponse) break;
    }
    if (dialog.visible !== 0 || !passwordOpcodeSent || !serverResponse) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-ACCOUNT-LOCK-REJECTED",
        "official character password did not receive a successful observable response",
        {
          clickedControls,
          dialog,
          passwordOpcodeSent,
          serverResponse,
          socketBefore: before.socket,
          socketAfter: snapshot.socket,
        },
        "blocker",
      );
    }
    return {
      required: true,
      unlocked: true,
      clickedControls,
      passwordOpcodeSent,
      bytesSentDelta: Number(snapshot.socket.bytesSent) - Number(before.socket.bytesSent),
      bytesReceivedDelta: Number(snapshot.socket.bytesReceived) - Number(before.socket.bytesReceived),
      lastSentOpcode: snapshot.socket.lastSentOpcode,
      lastRecvOpcode: snapshot.socket.lastRecvOpcode,
    };
  }

  async createSession() {
    if (!this.context) await this.start();
    const page = await this.context.newPage();
    this.sessionNumber += 1;
    this.catalog.document.runtime.pageSessions += 1;
    const session = {
      page,
      logicalTick: 0,
      ring: [],
      fatalEvents: [],
      browserEvents: [],
      lastPresent: null,
    };
    page.on("console", (message) => {
      const location = message.location();
      const event = {
        type: message.type(),
        text: message.text(),
        location: {
          url: location?.url || "",
          lineNumber: location?.lineNumber ?? null,
          columnNumber: location?.columnNumber ?? null,
        },
        at: new Date().toISOString(),
      };
      session.browserEvents.push(event);
      if (classifyFatalConsole(event.type, event.text, event.location)) session.fatalEvents.push(event);
    });
    page.on("pageerror", (error) => {
      const event = {
        type: "pageerror",
        text: error?.message || String(error),
        stack: error?.stack || "",
        at: new Date().toISOString(),
      };
      session.browserEvents.push(event);
      session.fatalEvents.push(event);
    });
    return session;
  }

  async initializeClient(session) {
    await session.page.goto(buildHarnessUrl(this.options), {
      waitUntil: "load",
      timeout: this.options.timeoutMs,
    });
    try {
      await session.page.waitForFunction(
        () => window.__runtimeReady === true,
        null,
        { timeout: this.options.timeoutMs },
      );
      this.assertNoFatalEvents(session, "runtime-initialization");
      await session.page.waitForFunction(
        () => typeof Module?._wyd_get_game_state === "function"
          && Module._wyd_get_game_state() === 7,
        null,
        { timeout: this.options.timeoutMs },
      );
      this.assertNoFatalEvents(session, "select-server-initialization");
    } catch (error) {
      this.assertNoFatalEvents(session, "runtime-initialization");
      throw error;
    }
    const availability = await session.page.evaluate((required) => {
      if (typeof window.stopAutoTick === "function") window.stopAutoTick();
      document.body.classList.remove("loading");
      const missing = required.filter((name) => typeof Module[name] !== "function");
      Module.wydSocketProxyUrl = document.getElementById("socket-proxy")?.value || Module.wydSocketProxyUrl;
      Module._wyd_set_field_mode?.(1);
      Module._wyd_debug_set_fake_time?.(10000);
      Module._wyd_compare_random_arm?.(0x4f575944);
      return {
        missing,
        gameState: Module._wyd_get_game_state?.(),
        fieldMode: Module._wyd_get_field_mode?.(),
      };
    }, REQUIRED_EXPORTS);
    if (availability.missing.length > 0) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-MISSING-EXPORTS",
        `required WASM exports are missing: ${availability.missing.join(", ")}`,
        availability,
        "blocker",
      );
    }
    if (availability.gameState !== GAME_STATES.SELECT_SERVER) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-INITIAL-STATE",
        "harness did not boot into SelectServer",
        availability,
        "blocker",
      );
    }
    for (let index = 0; index < 3; index += 1) {
      await this.tick(session, "select-server:warmup");
    }
  }

  async realLogin(session) {
    const result = await session.page.evaluate(({ account, password, host, socketProxy }) => {
      Module.wydSocketProxyUrl = socketProxy;
      const proxyInput = document.getElementById("socket-proxy");
      if (proxyInput) proxyInput.value = socketProxy;
      return Module.ccall(
        "wyd_debug_selectserver_login",
        "number",
        ["string", "string", "string"],
        [account, password, host],
      );
    }, {
      account: this.options.account,
      password: this.options.password,
      host: this.options.host,
      socketProxy: this.options.socketProxy,
    });
    if (result !== 1) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-LOGIN-DISPATCH",
        "official SelectServer login handler rejected the request",
        { result },
        "blocker",
      );
    }
    let snapshot = await this.tickUntil(
      session,
      (snapshot) => snapshot.gameState === GAME_STATES.SELECT_CHAR
        && snapshot.selectChar.initialized === 1,
      this.options.selectCharMaxTicks,
      "login:wait-select-char",
    );
    for (let index = 0; index < 8; index += 1) {
      snapshot = await this.tick(session, "login:stabilize-select-char");
      if (snapshot.gameState !== GAME_STATES.SELECT_CHAR) {
        throw new GameplayFailure(null, "SelectChar did not remain stable before input", {
          stabilizationTick: index + 1,
          snapshot,
        });
      }
    }
    return snapshot;
  }

  async selectCharacter(session) {
    let snapshot = await readSnapshot(session.page);
    const characters = snapshot.selectChar.humans.filter((human) => human.present === 1 && human.name);
    if (snapshot.selectChar.charCount < 1 || characters.length < 1) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-SELECTCHAR-NO-CHARACTER",
        "the real account has no selectable character",
        { selectChar: snapshot.selectChar },
        "blocker",
      );
    }
    const canvas = await session.page.locator("#canvas").evaluate((element) => ({
      width: element.width,
      height: element.height,
    }));
    const attempts = [];
    for (const point of selectionCandidatePoints(canvas.width, canvas.height)) {
      if (snapshot.gameState !== GAME_STATES.SELECT_CHAR) break;
      await this.writeProgress("select-character:hit-test", {
        attempt: attempts.length + 1,
        maximumAttempts: 20,
        point,
      });
      snapshot = await this.clickClient(session, point.x, point.y, "select-char:hit-test");
      const selected = snapshot.selectChar.detailPanel.visible === 1
        && snapshot.selectChar.loginButton.visible === 1;
      attempts.push({
        ...point,
        selected,
        deleteVisible: snapshot.selectChar.deleteButton.visible,
        panelVisible: snapshot.selectChar.detailPanel.visible,
        lastMouseId: snapshot.controls.lastMouseId,
      });
      if (selected) {
        return { snapshot, point, attempts };
      }
    }
    throw new GameplayFailure(
      "WASM-GP-BLOCKER-SELECTCHAR-HIT-TARGET",
      "no character hit target could be selected through the official mouse handler",
      {
        characters,
        attempts,
        finalSelectChar: snapshot.selectChar,
        missingActionExport: "_wyd_selchar_select/_wyd_selchar_login (intentionally not added by this runner)",
      },
      "blocker",
    );
  }

  async enterField(session, selection) {
    let snapshot = selection.snapshot;
    for (let index = 0; index < 40; index += 1) {
      if (
        snapshot.selectChar.loginButton.exists === 1
        && snapshot.selectChar.loginButton.visible === 1
        && snapshot.selectChar.loginButton.enabled === 1
        && snapshot.selectChar.loginButton.width > 0
        && snapshot.selectChar.loginButton.height > 0
      ) break;
      snapshot = await this.tick(session, "select-char:wait-login-control");
    }
    const button = snapshot.selectChar.loginButton;
    if (
      button.exists !== 1
      || button.visible !== 1
      || button.enabled !== 1
      || button.width <= 0
      || button.height <= 0
    ) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-SELECTCHAR-LOGIN-CONTROL",
        "official character-login control 4612 is not clickable",
        { button, selectionPoint: selection.point },
        "blocker",
      );
    }
    await this.clickClient(
      session,
      Math.round(button.x + button.width / 2),
      Math.round(button.y + button.height / 2),
      "select-char:login-control-4612",
    );
    snapshot = await this.tickUntil(
      session,
      fieldReady,
      this.options.fieldMaxTicks,
      "field:wait-real-server-entry",
    );
    const problems = fieldReadinessProblems(snapshot);
    if (problems.length > 0) {
      throw new GameplayFailure(null, "Field did not satisfy real-server invariants", {
        problems,
        snapshot,
      });
    }
    return snapshot;
  }

  async sendFieldChatCommand(session, command, fieldSnapshot) {
    const normalizedCommand = String(command || "").trim();
    if (
      normalizedCommand.length === 0
      || normalizedCommand.length > 96
      || !/^[\x20-\x7e]+$/.test(normalizedCommand)
    ) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-PREPARE-CHAT-INPUT",
        "prepare-chat must contain 1..96 printable ASCII characters",
        { commandLength: normalizedCommand.length },
        "blocker",
      );
    }

    const teleportMatch = /^\/gm\s+\/teleport\s+(\d{1,4})\s+(\d{1,4})$/i.exec(
      normalizedCommand,
    );
    const expectedDestination = teleportMatch
      ? { x: Number(teleportMatch[1]), y: Number(teleportMatch[2]) }
      : null;
    let snapshot = fieldSnapshot;
    for (let index = 0; index < this.options.prepareChatCooldownTicks; index += 1) {
      snapshot = await this.tick(session, "prepare-chat:wait-field-input");
    }

    const beforeInput = snapshot;
    const characters = [
      0x0d,
      ...Array.from(normalizedCommand, (character) => character.charCodeAt(0)),
      0x0d,
    ];
    const inputResults = await session.page.evaluate(
      ({ message, codes }) => codes.map(
        (code) => Module._wyd_key_event(message, code, 0),
      ),
      { message: INPUT_MESSAGES.CHAR, codes: characters },
    );

    const evidence = {
      command: normalizedCommand,
      inputPath: "WM_CHAR/_wyd_key_event",
      cooldownTicks: this.options.prepareChatCooldownTicks,
      expectedDestination,
      inputResults,
      bytesSentBefore: Number(beforeInput.socket?.bytesSent || 0),
      bytesSentAfter: null,
      opcodesSent: [],
      opcodesReceived: [],
      destinationObserved: false,
      completionTicks: 0,
      settleTicks: 0,
      before: {
        fakeTime: beforeInput.fakeTime,
        gameState: beforeInput.gameState,
        x: beforeInput.field?.myHumanX,
        y: beforeInput.field?.myHumanY,
      },
      after: null,
    };
    const observe = (current) => {
      const sent = Number(current.socket?.lastSentOpcode || 0);
      const received = Number(current.socket?.lastRecvOpcode || 0);
      if (sent > 0 && evidence.opcodesSent.at(-1) !== sent) {
        evidence.opcodesSent.push(sent);
      }
      if (received > 0 && evidence.opcodesReceived.at(-1) !== received) {
        evidence.opcodesReceived.push(received);
      }
      if (expectedDestination && fieldReady(current)) {
        evidence.destinationObserved = Math.hypot(
          Number(current.field.myHumanX) - expectedDestination.x,
          Number(current.field.myHumanY) - expectedDestination.y,
        ) <= 12;
      }
      const packetObserved = Number(current.socket?.bytesSent || 0) > evidence.bytesSentBefore;
      return expectedDestination ? evidence.destinationObserved : packetObserved;
    };

    let complete = false;
    for (
      let index = 0;
      index < this.options.prepareChatMaxTicks && !complete;
      index += 1
    ) {
      snapshot = await this.tick(session, "prepare-chat:wait-server");
      evidence.completionTicks = index + 1;
      complete = observe(snapshot);
    }
    if (complete && expectedDestination) {
      for (let index = 0; index < this.options.prepareChatSettleTicks; index += 1) {
        snapshot = await this.tick(session, "prepare-chat:settle-destination");
        evidence.settleTicks = index + 1;
        observe(snapshot);
      }
    }
    evidence.bytesSentAfter = Number(snapshot.socket?.bytesSent || 0);
    evidence.after = {
      fakeTime: snapshot.fakeTime,
      gameState: snapshot.gameState,
      x: snapshot.field?.myHumanX,
      y: snapshot.field?.myHumanY,
    };
    if (!complete) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-PREPARE-CHAT-NOT-OBSERVED",
        expectedDestination
          ? "official chat command did not reach the requested server destination"
          : "official chat input did not produce an outgoing packet",
        evidence,
        "blocker",
      );
    }
    return { snapshot, evidence };
  }

  async prepareSafeGroundClick(session, fieldSnapshot) {
    const canvas = await session.page.locator("#canvas").evaluate((element) => ({
      width: element.width,
      height: element.height,
    }));
    const attempts = [];
    let currentSnapshot = fieldSnapshot;
    // Field readiness precedes the first usable camera projection by a few
    // frames on a real login. Advance normal ticks instead of treating that
    // short camera-settle window as a missing-ground failure.
    for (let cameraAttempt = 0; cameraAttempt < 24; cameraAttempt += 1) {
      for (const point of groundCandidatePoints(canvas.width, canvas.height)) {
        const candidate = await this.readGroundPickAt(
          session.page,
          point.x,
          point.y,
          currentSnapshot.field.myHumanX,
          currentSnapshot.field.myHumanY,
        );
        if (
          !candidate
          || Number(candidate.distance) < 6
          || Number(candidate.distance) > 80
          || Number(candidate.screenY) <= 100
        ) {
          attempts.push({
            cameraAttempt,
            point,
            candidate,
            safe: false,
            reason: "invalid-or-distant-pick",
          });
          continue;
        }
        const moveSnapshot = await this.dispatchMouse(
          session,
          INPUT_MESSAGES.MOUSE_MOVE,
          candidate.screenX,
          candidate.screenY,
          0,
          "ground-click:stabilize-move",
        );
        const stablePick = await this.readGroundPickAt(
          session.page,
          candidate.screenX,
          candidate.screenY,
          moveSnapshot.field.myHumanX,
          moveSnapshot.field.myHumanY,
        );
        const controlInspection = await this.inspectMovedPointControl(
          session,
          moveSnapshot,
          candidate,
        );
        const projectionDelta = stablePick ? Math.hypot(
          Number(stablePick.worldX) - Number(candidate.worldX),
          Number(stablePick.worldY) - Number(candidate.worldY),
        ) : null;
        const safe = Boolean(stablePick)
          && Number(stablePick.distance) >= 6
          && Number(stablePick.distance) <= 80
          && Number.isFinite(projectionDelta)
          && projectionDelta <= 0.75
          && !controlInspection.coveringControl;
        attempts.push({
          cameraAttempt,
          point,
          candidate,
          stablePick,
          projectionDelta,
          coveringControl: controlInspection.coveringControl,
          safe,
        });
        if (safe) {
          return {
            pick: stablePick,
            moveSnapshot,
            attempts,
          };
        }
      }
      currentSnapshot = await this.tick(session, "ground-click:wait-camera");
    }
    return { pick: null, moveSnapshot: null, attempts };
  }

  async runGroundClickMoveScenario(session, scenario, fieldSnapshot) {
    const entryCapture = await this.capture(
      session.page,
      `${scenario.id}-field-entry`,
      "checkpoint",
    );
    const prepared = await this.prepareSafeGroundClick(session, fieldSnapshot);
    if (!prepared.pick) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-GROUND-PICK",
        "no stable terrain point outside the official UI could be picked",
        { field: fieldSnapshot.field, attempts: prepared.attempts },
        "blocker",
      );
    }

    const before = prepared.moveSnapshot;
    const evidence = {
      fixtureFree: Number(before.field.debugFixtureUsed) === 0,
      routeObserved: false,
      positionObserved: false,
      actionOpcodeObserved: false,
      actionAcknowledged: false,
      opcodesSent: [],
      bytesSentBefore: Number(before.socket.bytesSent),
      routeBefore: routeTelemetry(before),
      routeAfter: null,
      pick: prepared.pick,
      pickAttempts: prepared.attempts,
    };
    let previousBytesSent = Number(before.socket.bytesSent);
    const observe = (snapshot) => {
      evidence.fixtureFree = evidence.fixtureFree
        && Number(snapshot.field.debugFixtureUsed) === 0;
      evidence.routeObserved = evidence.routeObserved
        || movementRouteObserved(before, snapshot, prepared.pick);
      evidence.positionObserved = evidence.positionObserved
        || movementObserved(before, snapshot);
      const bytesSent = Number(snapshot.socket.bytesSent);
      const bytesSentDelta = bytesSent - Number(evidence.bytesSentBefore);
      if (Number.isFinite(bytesSent) && bytesSent > previousBytesSent) {
        const opcode = Number(snapshot.socket.lastSentOpcode);
        if (opcode > 0 && evidence.opcodesSent.at(-1) !== opcode) {
          evidence.opcodesSent.push(opcode);
        }
        if (opcode === 0x36c) evidence.actionOpcodeObserved = true;
        previousBytesSent = bytesSent;
      }
      // A movement packet is 52 bytes. The original client can immediately
      // append the 16-byte village update (0x291), masking 0x36C as the
      // last-sent opcode in this frame. The server's 0x36C acknowledgement,
      // combined with that outbound byte delta and the proven route, closes
      // the same protocol round trip without guessing from visuals.
      if (
        Number(snapshot.socket.lastRecvOpcode) === 0x36c
        && Number.isFinite(bytesSentDelta)
        && bytesSentDelta >= 52
      ) {
        evidence.actionAcknowledged = true;
      }
      evidence.routeAfter = routeTelemetry(snapshot);
      return evidence.fixtureFree
        && evidence.routeObserved
        && evidence.positionObserved
        && (evidence.actionOpcodeObserved || evidence.actionAcknowledged);
    };

    let snapshot = await this.dispatchMouse(
      session,
      INPUT_MESSAGES.LEFT_DOWN,
      prepared.pick.screenX,
      prepared.pick.screenY,
      1,
      "ground-click:down",
    );
    let complete = observe(snapshot);
    let completionSnapshot = complete ? snapshot : null;
    snapshot = await this.dispatchMouse(
      session,
      INPUT_MESSAGES.LEFT_UP,
      prepared.pick.screenX,
      prepared.pick.screenY,
      0,
      "ground-click:up",
    );
    if (observe(snapshot)) {
      complete = true;
      completionSnapshot = snapshot;
    }
    for (
      let index = 0;
      index < this.options.movementMaxTicks && !complete;
      index += 1
    ) {
      snapshot = await this.tick(session, "ground-click:wait-movement");
      complete = observe(snapshot);
      if (complete) completionSnapshot = snapshot;
    }
    if (!complete) {
      throw new GameplayFailure(
        null,
        "official terrain click did not prove route, movement, and MSG_Action (876)",
        { before, after: snapshot, evidence },
      );
    }
    const completionCapture = await this.capture(
      session.page,
      `${scenario.id}-movement-observed`,
      "checkpoint",
    );
    return {
      ok: true,
      scenarioId: scenario.id,
      entryCapture,
      completionCapture,
      logicalTicks: session.logicalTick,
      before,
      after: completionSnapshot,
      evidence,
    };
  }

  async findOfficialHumanHit(session, target, tickBudget) {
    const projection = await this.findPortalGroundPick(
      session.page,
      target.x,
      target.y,
    );
    if (!projection || Number(projection.distance) > 5) {
      return { projection, hit: null, attempts: [], ticksUsed: 0 };
    }
    const canvas = await session.page.locator("#canvas").evaluate((element) => ({
      width: element.width,
      height: element.height,
    }));
    const attempts = [];
    let ticksUsed = 0;
    for (const point of targetHitCandidatePoints(projection, canvas.width, canvas.height)) {
      if (ticksUsed >= tickBudget) break;
      const snapshot = await this.dispatchMouse(
        session,
        INPUT_MESSAGES.MOUSE_MOVE,
        point.x,
        point.y,
        0,
        `target-interaction:hit-test-${target.id}`,
      );
      ticksUsed += 1;
      const mouseOverHumanId = Number(snapshot.field.mouseOverHumanId);
      attempts.push({ ...point, mouseOverHumanId });
      if (mouseOverHumanId === Number(target.id)) {
        return {
          projection,
          hit: { point, snapshot },
          attempts,
          ticksUsed,
        };
      }
    }
    return { projection, hit: null, attempts, ticksUsed };
  }

  async runTargetInteractionScenario(session, scenario, fieldSnapshot) {
    const entryCapture = await this.capture(
      session.page,
      `${scenario.id}-field-entry`,
      "checkpoint",
    );
    let targetSnapshot = fieldSnapshot;
    const nearbyTargets = (snapshot) => interactionTargets(snapshot).filter(
      (target) => Number.isFinite(target.distanceFromPlayer)
        && target.distanceFromPlayer <= 80,
    );
    let targets = nearbyTargets(targetSnapshot);
    let discoveryTicks = 0;
    const discoveryLimit = Math.min(
      60,
      Math.max(1, Math.floor(this.options.interactionMaxTicks / 2)),
    );
    while (targets.length === 0 && discoveryTicks < discoveryLimit) {
      targetSnapshot = await this.tick(
        session,
        "target-interaction:wait-visible-human",
      );
      discoveryTicks += 1;
      targets = nearbyTargets(targetSnapshot);
    }
    if (targets.length === 0) {
      return {
        ok: true,
        skipped: true,
        skipReason: "no-visible-human-other-than-player",
        scenarioId: scenario.id,
        entryCapture,
        logicalTicks: session.logicalTick,
        snapshot: targetSnapshot,
        evidence: {
          fixtureFree: Number(targetSnapshot.field.debugFixtureUsed) === 0,
          visibleHumanCount: Number(targetSnapshot.field.visibleHumanCount),
          playerId: Number(targetSnapshot.field.myHumanId),
          discoveryTicks,
        },
      };
    }

    let ticksRemaining = Math.max(
      0,
      this.options.interactionMaxTicks - discoveryTicks,
    );
    const attempts = [];
    for (const target of targets.slice(0, 8)) {
      if (ticksRemaining <= 0) break;
      const located = await this.findOfficialHumanHit(
        session,
        target,
        ticksRemaining,
      );
      ticksRemaining -= located.ticksUsed;
      const targetAttempt = {
        target,
        projection: located.projection,
        hitAttempts: located.attempts,
        hitPoint: located.hit?.point || null,
        attackDestObserved: false,
        interactionOpcodeObserved: false,
        attackOpcodeObserved: false,
        opcodesSent: [],
      };
      attempts.push(targetAttempt);
      if (!located.hit) continue;

      const before = located.hit.snapshot;
      let previousBytesSent = Number(before.socket.bytesSent);
      const observe = (snapshot) => {
        if (Number(snapshot.field.debugFixtureUsed) !== 0) return false;
        if (Number(snapshot.field.attackDestId) === Number(target.id)) {
          targetAttempt.attackDestObserved = true;
        }
        const bytesSent = Number(snapshot.socket.bytesSent);
        if (Number.isFinite(bytesSent) && bytesSent > previousBytesSent) {
          const opcode = Number(snapshot.socket.lastSentOpcode);
          if (opcode > 0 && targetAttempt.opcodesSent.at(-1) !== opcode) {
            targetAttempt.opcodesSent.push(opcode);
          }
          if ([0x36c, 0x2cb, 0x39d, 0x39e].includes(opcode)) {
            targetAttempt.interactionOpcodeObserved = true;
          }
          if ([0x39d, 0x39e].includes(opcode)) {
            targetAttempt.attackOpcodeObserved = true;
          }
          previousBytesSent = bytesSent;
        }
        return targetInteractionObserved(before, snapshot, target.id)
          && targetAttempt.interactionOpcodeObserved;
      };

      let snapshot = await this.dispatchMouse(
        session,
        INPUT_MESSAGES.LEFT_DOWN,
        located.hit.point.x,
        located.hit.point.y,
        1,
        `target-interaction:${target.id}:down`,
      );
      ticksRemaining -= 1;
      let complete = observe(snapshot);
      let completionSnapshot = complete ? snapshot : null;
      snapshot = await this.dispatchMouse(
        session,
        INPUT_MESSAGES.LEFT_UP,
        located.hit.point.x,
        located.hit.point.y,
        0,
        `target-interaction:${target.id}:up`,
      );
      ticksRemaining -= 1;
      if (observe(snapshot)) {
        complete = true;
        completionSnapshot = snapshot;
      }
      const waitTicks = Math.min(20, Math.max(0, ticksRemaining));
      for (let index = 0; index < waitTicks && !complete; index += 1) {
        snapshot = await this.tick(
          session,
          `target-interaction:${target.id}:wait`,
        );
        ticksRemaining -= 1;
        complete = observe(snapshot);
        if (complete) completionSnapshot = snapshot;
      }
      targetAttempt.after = snapshot;
      if (complete) {
        const completionCapture = await this.capture(
          session.page,
          `${scenario.id}-observed`,
          "checkpoint",
        );
        return {
          ok: true,
          scenarioId: scenario.id,
          entryCapture,
          completionCapture,
          logicalTicks: session.logicalTick,
          target,
          before,
          after: completionSnapshot,
          evidence: {
            fixtureFree: true,
            officialHitTestId: Number(target.id),
            attackDestId: Number(completionSnapshot.field.attackDestId),
            attempts,
          },
        };
      }
    }
    throw new GameplayFailure(
      null,
      "visible humans existed, but official hit-test/click did not prove an attack target and action opcode",
      {
        playerId: targetSnapshot.field.myHumanId,
        targets,
        attempts,
        discoveryTicks,
        interactionMaxTicks: this.options.interactionMaxTicks,
      },
    );
  }

  async runTeleportScenario(session, scenario, fieldSnapshot) {
    if (
      this.options.characterName
      && fieldSnapshot.field.myHumanName !== this.options.characterName
    ) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-UNEXPECTED-CHARACTER",
        `teleport scenario requires ${this.options.characterName}, entered ${fieldSnapshot.field.myHumanName || "(unknown)"}`,
        {
          expectedCharacter: this.options.characterName,
          actualCharacter: fieldSnapshot.field.myHumanName,
          field: fieldSnapshot.field,
        },
        "blocker",
      );
    }
    const fieldCapture = await this.capture(session.page, `${scenario.id}-field-entry`, "checkpoint");
    const before = fieldSnapshot;
    const evidence = {
      delayStartSent: false,
      useItemSent: false,
      serverActivityAfterUse: false,
      opcodesSent: [],
      opcodesReceived: [],
      bytesSentBefore: before.socket.bytesSent,
      bytesReceivedBefore: before.socket.bytesReceived,
      bytesReceivedAtUseItem: null,
    };
    await session.page.evaluate(({ keyDown, key }) => Module._wyd_key_event(keyDown, key, 0), {
      keyDown: INPUT_MESSAGES.KEY_DOWN,
      key: scenario.trigger.virtualKey,
    });
    let snapshot = await this.tick(session, "teleport:f11-down");
    await session.page.evaluate(({ keyUp, key }) => Module._wyd_key_event(keyUp, key, 0), {
      keyUp: INPUT_MESSAGES.KEY_UP,
      key: scenario.trigger.virtualKey,
    });
    snapshot = await this.tick(session, "teleport:f11-up");

    let completion = null;
    for (let index = 0; index < this.options.teleportMaxTicks; index += 1) {
      const sent = Number(snapshot.socket.lastSentOpcode);
      const received = Number(snapshot.socket.lastRecvOpcode);
      if (Number.isFinite(sent) && sent > 0 && evidence.opcodesSent.at(-1) !== sent) evidence.opcodesSent.push(sent);
      if (Number.isFinite(received) && received > 0 && evidence.opcodesReceived.at(-1) !== received) {
        evidence.opcodesReceived.push(received);
      }
      if (sent === scenario.protocol.delayStartOpcode) evidence.delayStartSent = true;
      if (sent === scenario.protocol.useItemOpcode && !evidence.useItemSent) {
        evidence.useItemSent = true;
        evidence.bytesReceivedAtUseItem = snapshot.socket.bytesReceived;
      }
      if (
        evidence.useItemSent
        && Number(snapshot.socket.bytesReceived) > Number(evidence.bytesReceivedAtUseItem)
      ) {
        evidence.serverActivityAfterUse = true;
      }
      if (teleportObserved(before, snapshot, evidence)) {
        completion = snapshot;
        break;
      }
      snapshot = await this.tick(session, "teleport:wait-completion");
    }

    if (!completion) {
      const triggerObserved = evidence.delayStartSent || evidence.useItemSent;
      if (!triggerObserved) {
        throw new GameplayFailure(
          "WASM-GP-BLOCKER-TELEPORT-NO-TRIGGER",
          "F11 reached the official Field key handler but no teleport item trigger was observable",
          {
            evidence,
            before,
            after: snapshot,
            likelyRequirement: "real account inventory item with EF_VOLATILE=11",
          },
          "blocker",
        );
      }
      throw new GameplayFailure(null, "official teleport sequence did not complete", {
        evidence,
        before,
        after: snapshot,
      });
    }
    const completionCapture = await this.capture(
      session.page,
      `${scenario.id}-teleport-complete`,
      "checkpoint",
    );
    return {
      ok: true,
      scenarioId: scenario.id,
      fieldCapture,
      completionCapture,
      logicalTicks: session.logicalTick,
      before,
      after: completion,
      evidence,
    };
  }

  async findPortalGroundPick(page, targetX, targetY) {
    return page.evaluate(({ targetX: worldX, targetY: worldY }) => {
      const testPoint = (x, y) => {
        const valid = Module._wyd_field_pick_at(x, y);
        if (!valid) return null;
        const pickX = Number(Module._wyd_field_last_pick_x());
        const pickY = Number(Module._wyd_field_last_pick_z());
        if (!Number.isFinite(pickX) || !Number.isFinite(pickY)) return null;
        return {
          screenX: x,
          screenY: y,
          worldX: pickX,
          worldY: pickY,
          distance: Math.hypot(pickX - worldX, pickY - worldY),
        };
      };
      let best = null;
      for (let y = 60; y <= 500; y += 15) {
        for (let x = 40; x <= 760; x += 20) {
          const candidate = testPoint(x, y);
          if (candidate && (!best || candidate.distance < best.distance)) best = candidate;
        }
      }
      if (!best) return null;
      const coarse = best;
      for (let y = Math.max(1, coarse.screenY - 20); y <= Math.min(598, coarse.screenY + 20); y += 2) {
        for (let x = Math.max(1, coarse.screenX - 25); x <= Math.min(798, coarse.screenX + 25); x += 2) {
          const candidate = testPoint(x, y);
          if (candidate && candidate.distance < best.distance) best = candidate;
        }
      }
      return best;
    }, { targetX, targetY });
  }

  async readGroundPickAt(page, screenX, screenY, targetX, targetY) {
    return page.evaluate(({
      screenX: x,
      screenY: y,
      targetX: worldX,
      targetY: worldY,
    }) => {
      if (!Module._wyd_field_pick_at(x, y)) return null;
      const pickX = Number(Module._wyd_field_last_pick_x());
      const pickY = Number(Module._wyd_field_last_pick_z());
      if (!Number.isFinite(pickX) || !Number.isFinite(pickY)) return null;
      return {
        screenX: x,
        screenY: y,
        worldX: pickX,
        worldY: pickY,
        distance: Math.hypot(pickX - worldX, pickY - worldY),
      };
    }, { screenX, screenY, targetX, targetY });
  }

  async inspectMovedPointControl(session, snapshot, pick) {
    const processedByCurrentMove = Number(snapshot?.controls?.lastMouseFlags)
      === INPUT_MESSAGES.MOUSE_MOVE;
    const processedControl = processedByCurrentMove
      && Number(snapshot?.controls?.lastMouseId) > 0
      ? await this.readControl(session.page, snapshot.controls.lastMouseId)
      : null;
    const coveringControl = visibleControlCoversPoint(
      processedControl,
      pick?.screenX,
      pick?.screenY,
    ) ? processedControl : null;
    return {
      processedByCurrentMove,
      processedControl,
      coveringControl,
    };
  }

  async inspectPortalPick(session, pick, stage) {
    if (!pick) {
      return {
        pick: null,
        snapshot: await readSnapshot(session.page),
        processedByCurrentMove: false,
        processedControl: null,
        coveringControl: null,
        safe: false,
      };
    }
    const snapshot = await this.dispatchMouse(
      session,
      INPUT_MESSAGES.MOUSE_MOVE,
      pick.screenX,
      pick.screenY,
      0,
      stage,
    );
    const controlInspection = await this.inspectMovedPointControl(
      session,
      snapshot,
      pick,
    );
    return {
      pick,
      snapshot,
      ...controlInspection,
      safe: portalPickIsSafe(pick, controlInspection.coveringControl),
    };
  }

  async clickStablePortal(
    session,
    initialPick,
    targetX,
    targetY,
    region,
    stage,
  ) {
    const maximumAttempts = 5;
    const evidence = [];
    let candidate = initialPick;
    for (let attempt = 1; attempt <= maximumAttempts && candidate; attempt += 1) {
      const moveSnapshot = await this.dispatchMouse(
        session,
        INPUT_MESSAGES.MOUSE_MOVE,
        candidate.screenX,
        candidate.screenY,
        0,
        `${stage}:stabilize-${attempt}:move`,
      );
      const postMovePick = await this.readGroundPickAt(
        session.page,
        candidate.screenX,
        candidate.screenY,
        targetX,
        targetY,
      );
      const controlInspection = await this.inspectMovedPointControl(
        session,
        moveSnapshot,
        candidate,
      );
      const projectionDelta = postMovePick ? Math.hypot(
        Number(postMovePick.worldX) - Number(candidate.worldX),
        Number(postMovePick.worldY) - Number(candidate.worldY),
      ) : null;
      const stable = portalProjectionIsStable(
        candidate,
        postMovePick,
        targetX,
        targetY,
        region,
        controlInspection.coveringControl,
      );
      evidence.push({
        attempt,
        candidate,
        postMovePick,
        projectionDelta,
        processedByCurrentMove: controlInspection.processedByCurrentMove,
        processedControl: controlInspection.processedControl,
        coveringControl: controlInspection.coveringControl,
        stable,
        routeAfterMove: routeTelemetry(moveSnapshot),
      });
      if (stable) {
        const downSnapshot = await this.dispatchMouse(
          session,
          INPUT_MESSAGES.LEFT_DOWN,
          candidate.screenX,
          candidate.screenY,
          1,
          `${stage}:down`,
        );
        const snapshot = await this.dispatchMouse(
          session,
          INPUT_MESSAGES.LEFT_UP,
          candidate.screenX,
          candidate.screenY,
          0,
          `${stage}:up`,
        );
        return {
          pick: postMovePick,
          snapshot,
          moveSnapshot,
          downSnapshot,
          evidence,
        };
      }
      candidate = await this.findPortalGroundPick(
        session.page,
        targetX,
        targetY,
      );
    }
    throw new GameplayFailure(
      "WASM-GP-BLOCKER-CITY-PORTAL-UNSTABLE-PICK",
      "portal projection did not stabilize after MOVE + tick",
      {
        targetX,
        targetY,
        targetRegion: region,
        stabilityEvidence: evidence,
        lastCandidate: candidate,
      },
      "blocker",
    );
  }

  async prepareSafePortalPick(session, targetX, targetY) {
    const maximumDrags = 14;
    const evidence = [];
    let pick = await this.findPortalGroundPick(session.page, targetX, targetY);
    let inspection = await this.inspectPortalPick(
      session,
      pick,
      "city-portal:pick-probe-0",
    );
    evidence.push({
      attempt: 0,
      pick,
      processedByCurrentMove: inspection.processedByCurrentMove,
      processedControl: inspection.processedControl,
      coveringControl: inspection.coveringControl,
      safe: inspection.safe,
      route: routeTelemetry(inspection.snapshot),
    });
    if (pick && pick.distance <= 3.5 && inspection.safe) {
      return { pick, inspection, evidence };
    }

    let drag = { dx: 100, dy: 40, reason: "smoke-baseline" };
    let lastUsablePick = pick && pick.distance <= 3.5 ? pick : null;
    const horizontalDrags = [100, -200, 200, -100];
    let horizontalDragIndex = 0;
    let lastImprovingVerticalDirection = -1;
    for (let attempt = 1; attempt <= maximumDrags; attempt += 1) {
      const beforeDrag = inspection.snapshot;
      const previousUsablePick = lastUsablePick;
      const afterDrag = await this.middleDragClient(
        session,
        400,
        300,
        400 + drag.dx,
        300 + drag.dy,
        `city-portal:camera-${attempt}`,
      );
      pick = await this.findPortalGroundPick(session.page, targetX, targetY);
      inspection = await this.inspectPortalPick(
        session,
        pick,
        `city-portal:pick-probe-${attempt}`,
      );
      const usablePick = pick && pick.distance <= 3.5 ? pick : null;
      evidence.push({
        attempt,
        drag,
        pick,
        processedByCurrentMove: inspection.processedByCurrentMove,
        processedControl: inspection.processedControl,
        coveringControl: inspection.coveringControl,
        safe: Boolean(usablePick) && inspection.safe,
        routeBeforeDrag: routeTelemetry(beforeDrag),
        routeAfterDrag: routeTelemetry(afterDrag),
        routeAfterProbe: routeTelemetry(inspection.snapshot),
      });
      if (usablePick && inspection.safe) {
        return { pick: usablePick, inspection, evidence };
      }

      if (usablePick && Number(usablePick.screenY) > 100 && inspection.coveringControl) {
        drag = coveredPortalPickAdjustment(
          usablePick,
          inspection.coveringControl,
          lastImprovingVerticalDirection,
        );
        if (drag?.dy === 0) horizontalDragIndex += 1;
      } else {
        const previousY = Number(previousUsablePick?.screenY);
        const currentY = Number(usablePick?.screenY);
        const verticalImproved = Number.isFinite(previousY)
          && Number.isFinite(currentY)
          && currentY > previousY + 0.5;
        const currentDirection = Math.sign(drag.dy) || 1;
        if (drag.dy !== 0 && verticalImproved) {
          lastImprovingVerticalDirection = currentDirection;
        }
        if (!usablePick || (drag.dy !== 0 && !verticalImproved)) {
          drag = {
            dx: 0,
            dy: -currentDirection * Math.max(80, Math.abs(drag.dy) * 2),
            reason: usablePick
              ? "reverse-non-improving-vertical-drag"
              : "recover-lost-projection",
          };
        } else {
          drag = {
            dx: 0,
            dy: currentDirection * 40,
            reason: "continue-improving-vertical-drag",
          };
        }
      }
      if (!drag) {
        drag = {
          dx: horizontalDrags[horizontalDragIndex % horizontalDrags.length],
          dy: 0,
          reason: "fallback-horizontal-step-off-visible-control",
        };
        horizontalDragIndex += 1;
      }
      if (usablePick) lastUsablePick = usablePick;
    }
    return { pick: null, inspection, evidence };
  }

  async runCityPortalScenario(session, scenario, fieldSnapshot) {
    const region = scenario.trigger.targetRegion;
    const targetX = 2117.5;
    const targetY = 2101.5;
    const entryCapture = await this.capture(
      session.page,
      `${scenario.id}-field-entry`,
      "checkpoint",
    );
    const nativeMovementTape = [
      [760, 500],
      [760, 102],
      [720, 107],
      [661, 151],
      [592, 203],
      [538, 244],
    ];
    const tapeEvidence = [];
    let tapeSnapshot = fieldSnapshot;
    for (let index = 0; index < nativeMovementTape.length; index += 1) {
      const [screenX, screenY] = nativeMovementTape[index];
      tapeSnapshot = await this.clickClient(
        session,
        screenX,
        screenY,
        `city-portal:native-tape-${index + 1}`,
      );
      for (let waitTick = 0; waitTick < 12; waitTick += 1) {
        tapeSnapshot = await this.tick(session, `city-portal:native-tape-${index + 1}:wait`);
      }
      tapeEvidence.push({
        index: index + 1,
        screenX,
        screenY,
        playerX: tapeSnapshot.field.myHumanX,
        playerY: tapeSnapshot.field.myHumanY,
      });
    }
    const routeBeforeCamera = routeTelemetry(tapeSnapshot);
    const preparedPick = await this.prepareSafePortalPick(session, targetX, targetY);
    let pick = preparedPick.pick;
    if (!pick || pick.distance > 3.5 || !preparedPick.inspection.safe) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-CITY-PORTAL-PICK",
        "camera adjustment could not expose the city portal below y=100 outside visible UI",
        {
          targetX,
          targetY,
          pick,
          tapeEvidence,
          cameraEvidence: preparedPick.evidence,
          routeBeforeCamera,
          field: fieldSnapshot.field,
        },
        "blocker",
      );
    }
    const routeBeforeClick = routeTelemetry(preparedPick.inspection.snapshot);
    await this.writeProgress("city-portal:move", {
      pick,
      targetRegion: region,
      coveringControl: preparedPick.inspection.coveringControl,
      cameraEvidence: preparedPick.evidence,
      routeBeforeCamera,
      routeBeforeClick,
    });
    let stableClick;
    try {
      stableClick = await this.clickStablePortal(
        session,
        pick,
        targetX,
        targetY,
        region,
        "city-portal:ground-click",
      );
    } catch (error) {
      if (error instanceof GameplayFailure) {
        error.details = {
          ...error.details,
          initialPick: pick,
          tapeEvidence,
          cameraEvidence: preparedPick.evidence,
          routeBeforeCamera,
          routeBeforeClick,
        };
      }
      throw error;
    }
    pick = stableClick.pick;
    const stabilityEvidence = stableClick.evidence;
    let snapshot = stableClick.snapshot;
    const routeAfterClick = routeTelemetry(snapshot);
    await this.writeProgress("city-portal:route", {
      pick,
      targetRegion: region,
      stabilityEvidence,
      routeBeforeClick,
      routeAfterClick,
    });
    let regionReached = portalRegionContains(
      region,
      snapshot.field.myHumanX,
      snapshot.field.myHumanY,
    );
    let popup = primaryMessageBox(snapshot);
    for (
      let index = 0;
      index < this.options.portalMaxTicks
        && (!regionReached || popup.visible !== 1 || popup.message !== 16);
      index += 1
    ) {
      snapshot = await this.tick(session, "city-portal:wait-arrival");
      regionReached = portalRegionContains(
        region,
        snapshot.field.myHumanX,
        snapshot.field.myHumanY,
      );
      popup = primaryMessageBox(snapshot);
    }
    if (!regionReached) {
      throw new GameplayFailure(
        "WASM-GP-BLOCKER-CITY-PORTAL-NOT-REACHED",
        "official ground click did not reach the city-portal cells",
        {
          pick,
          tapeEvidence,
          cameraEvidence: preparedPick.evidence,
          stabilityEvidence,
          targetRegion: region,
          routeBeforeCamera,
          routeBeforeClick,
          routeAfterClick,
          routeFinal: routeTelemetry(snapshot),
          field: snapshot.field,
          popup,
        },
        "blocker",
      );
    }
    if (popup.visible !== 1 || popup.message !== 16) {
      throw new GameplayFailure(null, "city-portal cells did not open the official confirmation popup", {
        pick,
        cameraEvidence: preparedPick.evidence,
        stabilityEvidence,
        targetRegion: region,
        routeBeforeCamera,
        routeBeforeClick,
        routeAfterClick,
        field: snapshot.field,
        popup,
      });
    }
    const beforeConfirm = snapshot;
    await this.writeProgress("city-portal:confirm", {
      field: snapshot.field,
      popup,
    });
    await session.page.evaluate(() => Module._wyd_key_event(0x102, 0x0d, 0));
    snapshot = await this.tick(session, "city-portal:confirm-enter");
    const evidence = {
      regionReached: true,
      popupVisible: true,
      requestTeleportSent: false,
      field2Observed: false,
      destinationObserved: false,
      opcodesSent: [],
      opcodesReceived: [],
    };
    let completion = null;
    for (let index = 0; index < this.options.portalMaxTicks; index += 1) {
      const sent = Number(snapshot.socket.lastSentOpcode);
      const received = Number(snapshot.socket.lastRecvOpcode);
      if (sent > 0 && evidence.opcodesSent.at(-1) !== sent) evidence.opcodesSent.push(sent);
      if (received > 0 && evidence.opcodesReceived.at(-1) !== received) evidence.opcodesReceived.push(received);
      if (sent === scenario.protocol.requestTeleportOpcode) evidence.requestTeleportSent = true;
      if (snapshot.gameState === scenario.protocol.field2State) evidence.field2Observed = true;
      if (
        Math.hypot(
          Number(snapshot.field.myHumanX) - scenario.protocol.expectedDestination.x,
          Number(snapshot.field.myHumanY) - scenario.protocol.expectedDestination.y,
        ) <= 12
        || Math.hypot(
          Number(snapshot.field.myHumanX) - Number(beforeConfirm.field.myHumanX),
          Number(snapshot.field.myHumanY) - Number(beforeConfirm.field.myHumanY),
        ) > 100
      ) {
        evidence.destinationObserved = true;
      }
      if (
        evidence.requestTeleportSent
        && (evidence.field2Observed || evidence.destinationObserved)
      ) {
        completion = snapshot;
        break;
      }
      snapshot = await this.tick(session, "city-portal:wait-teleport");
    }
    if (!evidence.requestTeleportSent) {
      throw new GameplayFailure(null, "portal confirmation did not send _MSG_ReqTeleport (656)", {
        pick,
        stabilityEvidence,
        beforeConfirm,
        after: snapshot,
        evidence,
      });
    }
    if (!completion) {
      throw new GameplayFailure(null, "_MSG_ReqTeleport was sent but FIELD2/destination was not observed", {
        pick,
        stabilityEvidence,
        beforeConfirm,
        after: snapshot,
        evidence,
      });
    }
    const completionCapture = await this.capture(
      session.page,
      `${scenario.id}-complete`,
      "checkpoint",
    );
    return {
      ok: true,
      scenarioId: scenario.id,
      entryCapture,
      completionCapture,
      logicalTicks: session.logicalTick,
      tapeEvidence,
      cameraEvidence: preparedPick.evidence,
      stabilityEvidence,
      pick,
      routeBeforeCamera,
      routeBeforeClick,
      routeAfterClick,
      beforeConfirm,
      after: completion,
      evidence,
    };
  }

  async runOne(scenario, iteration) {
    const session = await this.createSession();
    let stage = "initialize";
    try {
      await this.writeProgress(stage, { scenarioId: scenario.id, iteration });
      await this.initializeClient(session);
      stage = "real-login";
      await this.writeProgress(stage, { scenarioId: scenario.id, iteration });
      const stableSelectChar = await this.realLogin(session);
      if (this.options.stopAfterSelectChar) {
        const checkpoint = await this.capture(
          session.page,
          `${scenario.id}-selectchar-stable`,
          "checkpoint",
        );
        return {
          ok: true,
          iteration,
          scenarioId: scenario.id,
          stoppedAfter: "selectchar-stable",
          logicalTicks: session.logicalTick,
          checkpoint,
          snapshot: stableSelectChar,
        };
      }
      stage = "account-lock";
      await this.writeProgress(stage, { scenarioId: scenario.id, iteration });
      const accountLock = await this.unlockCharacterAccount(session);
      stage = "select-character";
      await this.writeProgress(stage, { scenarioId: scenario.id, iteration });
      const selection = await this.selectCharacter(session);
      stage = "enter-field";
      await this.writeProgress(stage, { scenarioId: scenario.id, iteration });
      let fieldSnapshot = await this.enterField(session, selection);
      let fieldPreparation = null;
      if (this.options.prepareChat) {
        stage = "prepare-chat";
        await this.writeProgress(stage, {
          scenarioId: scenario.id,
          iteration,
          command: this.options.prepareChat,
        });
        fieldPreparation = await this.sendFieldChatCommand(
          session,
          this.options.prepareChat,
          fieldSnapshot,
        );
        fieldSnapshot = fieldPreparation.snapshot;
      }
      stage = scenario.id;
      await this.writeProgress(stage, { scenarioId: scenario.id, iteration });
      let result;
      switch (scenario.id) {
        case "city-portal":
          result = await this.runCityPortalScenario(session, scenario, fieldSnapshot);
          break;
        case "teleport-f11":
          result = await this.runTeleportScenario(session, scenario, fieldSnapshot);
          break;
        case "ground-click-move":
          result = await this.runGroundClickMoveScenario(session, scenario, fieldSnapshot);
          break;
        case "target-interaction":
          result = await this.runTargetInteractionScenario(session, scenario, fieldSnapshot);
          break;
        default:
          throw new GameplayFailure(
            "WASM-GP-BLOCKER-SCENARIO-DISPATCH",
            `gameplay scenario '${scenario.id}' has no runner`,
            { scenarioId: scenario.id },
            "blocker",
          );
      }
      await this.writeProgress("completed", { scenarioId: scenario.id, iteration, ok: true });
      return {
        iteration,
        accountLock,
        ...(fieldPreparation ? { fieldPreparation: fieldPreparation.evidence } : {}),
        ...result,
      };
    } catch (error) {
      const failure = error instanceof GameplayFailure
        ? error
        : new GameplayFailure(null, error?.stack || error?.message || String(error), { stage });
      const snapshot = session.page.isClosed() ? null : await readSnapshot(session.page).catch(() => null);
      const failureCapture = await this.capture(
        session.page,
        `${scenario.id}-${stage}-failure`,
        "failure",
      ).catch(() => null);
      const failureDirectory = path.join(
        this.runDirectory,
        `${String(this.sessionNumber).padStart(2, "0")}-${safeFilePart(scenario.id)}-failure`,
      );
      await fs.mkdir(failureDirectory, { recursive: true });
      await fs.writeFile(
        path.join(failureDirectory, "ring-buffer.json"),
        `${JSON.stringify(session.ring, null, 2)}\n`,
        "utf8",
      );
      await fs.writeFile(
        path.join(failureDirectory, "browser-events.json"),
        `${JSON.stringify(session.browserEvents, null, 2)}\n`,
        "utf8",
      );
      const issue = this.catalog.addIssue({
        kind: failure.kind,
        code: failure.code,
        stage,
        message: failure.message,
        details: failure.details,
        gameState: snapshot?.gameState,
        lastSentOpcode: snapshot?.socket?.lastSentOpcode,
        lastRecvOpcode: snapshot?.socket?.lastRecvOpcode,
        failureCapture,
        ringBuffer: path.join(failureDirectory, "ring-buffer.json"),
        browserEvents: path.join(failureDirectory, "browser-events.json"),
      });
      await this.writeProgress("failed", {
        scenarioId: scenario.id,
        iteration,
        failedStage: stage,
        issueCode: issue.code,
      });
      return {
        ok: false,
        iteration,
        scenarioId: scenario.id,
        stage,
        issueCode: issue.code,
        message: failure.message,
        failureCapture,
        lastSnapshot: snapshot,
      };
    } finally {
      if (!session.page.isClosed()) {
        await session.page.evaluate(() => Module._wyd_shutdown_client?.()).catch(() => {});
        await session.page.close().catch(() => {});
      }
    }
  }

  async runCampaign() {
    const scenario = findGameplayScenario(this.options.scenario);
    if (!scenario) {
      throw new Error(`unknown scenario '${this.options.scenario}'; available: ${GAMEPLAY_SCENARIOS.map((item) => item.id).join(", ")}`);
    }
    await this.start();
    for (let iteration = 1; iteration <= this.options.repeat; iteration += 1) {
      const result = await this.runOne(scenario, iteration);
      this.catalog.document.scenarios.push(result);
    }
    const document = this.catalog.finish();
    const catalogPath = path.join(this.runDirectory, "wasm-gp-catalog.json");
    await fs.writeFile(catalogPath, `${JSON.stringify(document, null, 2)}\n`, "utf8");
    return { document, catalogPath, runDirectory: this.runDirectory };
  }
}

export function usage() {
  return [
    "WASM gameplay runner (real TMSrv flow)",
    "",
    "node webclient/client-wasm/tools/wasm_gameplay_runner.mjs [options]",
    "",
    "  --url URL                     startup_harness.html URL",
    "  --socket-proxy URL            transparent WebSocket-to-TCP proxy",
    "  --host HOST                   TMSrv host passed to the official handler",
    "  --account ACCOUNT             real test account",
    "  --password PASSWORD           real test password",
    "  --scenario city-portal        gameplay scenario",
    "  --prepare-chat COMMAND         send through the official Field chat before the scenario",
    "  --prepare-chat-max-ticks N     server-observation timeout after chat input",
    "  --repeat N                    sessions in one Chromium/context",
    "  --headed                      show Chromium",
    "  --artifacts-root PATH         ignored WASM-GP artifacts directory",
  ].join("\n");
}

async function main() {
  const options = parseArguments();
  if (options.help) {
    process.stdout.write(`${usage()}\n`);
    return 0;
  }
  const runner = new PersistentGameplayRunner(options);
  try {
    const result = await runner.runCampaign();
    process.stdout.write(`${JSON.stringify({
      ok: result.document.ok,
      schema: result.document.schema,
      runId: result.document.runId,
      scenarios: result.document.scenarios.map((scenario) => ({
        id: scenario.scenarioId,
        ok: scenario.ok,
        stage: scenario.stage || null,
        issueCode: scenario.issueCode || null,
      })),
      issues: result.document.issues.map((issue) => ({
        code: issue.code,
        kind: issue.kind,
        stage: issue.stage,
        message: issue.message,
      })),
      catalogPath: result.catalogPath,
    }, null, 2)}\n`);
    return result.document.ok ? 0 : 1;
  } finally {
    await runner.close();
  }
}

const invokedPath = process.argv[1] ? pathToFileURL(path.resolve(process.argv[1])).href : "";
if (import.meta.url === invokedPath) {
  main().then(
    (code) => {
      process.exitCode = code;
    },
    (error) => {
      process.stderr.write(`${error?.stack || error}\n`);
      process.exitCode = 1;
    },
  );
}
