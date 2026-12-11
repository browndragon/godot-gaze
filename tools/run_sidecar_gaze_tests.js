#!/usr/bin/env node
// tools/run_sidecar_gaze_tests.js
// Verifies real 4-model Web Worker ONNX inference, eye-openness signal separation,
// directional/dissociated gaze invariants, CSS logical-pixel display/mouse contracts,
// and zero external network requests.

const path = require("path");
const { launchWebTestHarness, sleep, SIDECAR_TEST_PORTS } = require("./web_test_harness");

const TARGET_URL = `http://localhost:${SIDECAR_TEST_PORTS.serverPort}/tests/test_sidecar_gaze.html`;

function assert(cond, msg) {
  if (!cond) {
    throw new Error(`Assertion Failed: ${msg}`);
  }
}

function isAllowedUrl(url) {
  return (
    url.startsWith(`http://localhost:${SIDECAR_TEST_PORTS.serverPort}/`) ||
    url.startsWith(`http://127.0.0.1:${SIDECAR_TEST_PORTS.serverPort}/`) ||
    url.startsWith("data:") ||
    url.startsWith("blob:")
  );
}

async function evalAsync(sendCommand, expression) {
  const res = await sendCommand("Runtime.evaluate", {
    expression,
    awaitPromise: true,
    returnByValue: true,
  });
  if (res.exceptionDetails) {
    const desc =
      res.exceptionDetails.exception?.description ||
      res.exceptionDetails.text ||
      "Unknown runtime exception";
    throw new Error(`Runtime evaluation failed: ${desc}`);
  }
  return res.result ? res.result.value : undefined;
}

async function run() {
  let harness;
  const externalRequests = [];
  const runtimeExceptions = [];

  try {
    harness = await launchWebTestHarness({
      cdpPort: SIDECAR_TEST_PORTS.cdpPort,
      serverPort: SIDECAR_TEST_PORTS.serverPort,
      targetUrl: TARGET_URL,
      timeoutMs: 60000,
      serveFile: (urlPath) => {
        let filePath = "";
        let contentType = "application/octet-stream";

        if (urlPath === "/tests/test_sidecar_gaze.html") {
          filePath = path.join(__dirname, "../tests/test_sidecar_gaze.html");
          contentType = "text/html";
        } else if (urlPath.startsWith("/bin/web/")) {
          const rel = urlPath.slice("/bin/web/".length);
          filePath = path.join(__dirname, "../project/addons/godot-gaze/bin/web", rel);
          if (urlPath.endsWith(".js") || urlPath.endsWith(".mjs")) {
            contentType = "application/javascript";
          } else if (urlPath.endsWith(".wasm")) {
            contentType = "application/wasm";
          }
        } else if (urlPath.startsWith("/models/")) {
          const rel = urlPath.slice("/models/".length);
          filePath = path.join(__dirname, "../project/addons/godot-gaze/models", rel);
          contentType = "application/octet-stream";
        } else if (urlPath.startsWith("/tests/resources/")) {
          const rel = urlPath.slice("/tests/resources/".length);
          filePath = path.join(__dirname, "../tests/resources", rel);
          contentType = urlPath.endsWith(".png") ? "image/png" : "image/jpeg";
        }

        return { filePath, contentType };
      },
    });

    const { ws, sendCommand, responsePromises } = harness;

    ws.onmessage = (event) => {
      const msg = JSON.parse(event.data);
      if (msg.id && responsePromises[msg.id]) {
        if (msg.error) {
          responsePromises[msg.id].reject(msg.error);
        } else {
          responsePromises[msg.id].resolve(msg.result);
        }
        delete responsePromises[msg.id];
      } else if (msg.method === "Network.requestWillBeSent") {
        const reqUrl = msg.params?.request?.url || "";
        if (reqUrl && !isAllowedUrl(reqUrl)) {
          externalRequests.push(reqUrl);
        }
      } else if (msg.method === "Runtime.consoleAPICalled") {
        const args = msg.params.args
          .map((arg) => (arg.value !== undefined ? arg.value : arg.description || ""))
          .join(" ");
        console.log(`[BROWSER CONSOLE] ${args}`);
      } else if (msg.method === "Runtime.exceptionThrown") {
        const desc =
          msg.params.exceptionDetails.exception?.description ||
          msg.params.exceptionDetails.text ||
          "";
        console.error("[BROWSER EXCEPTION]", desc);
        runtimeExceptions.push(desc);
      }
    };

    await sendCommand("Runtime.enable");
    await sendCommand("Page.enable");
    await sendCommand("Network.enable");

    console.log(`[TestRunner] Navigating to ${TARGET_URL}...`);
    await sendCommand("Page.navigate", { url: TARGET_URL });

    // Wait for page script + 4-model Worker initialization
    await sleep(1500);
    await evalAsync(sendCommand, "window.initPromise");
    console.log("[TestRunner] 4-model ORT Web Worker initialized with self-hosted assets.");

    // 1. Directional & Dissociated Gaze Invariants (real 4-model inference)
    console.log("\n--- 1. Real 4-Model Directional & Dissociated Gaze Invariants ---");
    const directionalFixtures = [
      "self_center.jpg",
      "self_left_left.jpg",
      "self_right_right.jpg",
      "self_top_top.jpg",
      "self_down_down.jpg",
      "self_nosetop_eyesdown.jpg",
      "self_noseleft_eyesright.jpg",
    ];
    const dirResults = {};
    for (const imgName of directionalFixtures) {
      const r = await evalAsync(sendCommand, `window.runFixture("${imgName}")`);
      assert(r && r.faceDetected, `${imgName}: face must be detected`);
      assert(r.gazeSuccess, `${imgName}: gaze estimation must succeed`);
      assert(r.landmarks.length === 35, `${imgName}: expected 35 landmarks, got ${r.landmarks.length}`);
      for (const lm of r.landmarks) {
        assert(Number.isFinite(lm.x) && Number.isFinite(lm.y), `${imgName}: non-finite landmark`);
      }
      assert(
        r.headPos.z <= -100.0 && r.headPos.z >= -2500.0,
        `${imgName}: headPos.z=${r.headPos.z} outside realistic [-2500, -100] mm`
      );
      dirResults[imgName] = r;
      console.log(
        `  ${imgName}: NosePx=(${r.nosePx.x.toFixed(1)}, ${r.nosePx.y.toFixed(1)}), ` +
          `EyePx=(${r.eyePx.x.toFixed(1)}, ${r.eyePx.y.toFixed(1)}), ` +
          `HeadZ=${r.headPos.z.toFixed(1)}mm, ${r.totalMs.toFixed(1)}ms`
      );
    }

    assert(
      dirResults["self_left_left.jpg"].nosePx.x < dirResults["self_center.jpg"].nosePx.x - 30.0,
      "Nose yaw left invariant violated"
    );
    assert(
      dirResults["self_right_right.jpg"].nosePx.x > dirResults["self_center.jpg"].nosePx.x + 30.0,
      "Nose yaw right invariant violated"
    );
    assert(
      dirResults["self_top_top.jpg"].nosePx.y < dirResults["self_down_down.jpg"].nosePx.y - 20.0,
      "Nose pitch invariant violated"
    );
    assert(
      dirResults["self_top_top.jpg"].eyePx.y < dirResults["self_down_down.jpg"].eyePx.y - 15.0,
      "Eye pitch invariant violated"
    );
    assert(
      dirResults["self_noseleft_eyesright.jpg"].eyePx.x > dirResults["self_noseleft_eyesright.jpg"].nosePx.x + 50.0,
      "Dissociated gaze yaw invariant violated"
    );
    assert(
      dirResults["self_nosetop_eyesdown.jpg"].eyePx.y > dirResults["self_nosetop_eyesdown.jpg"].nosePx.y + 50.0,
      "Dissociated gaze pitch invariant violated"
    );

    // Verify temporal ROI tracking on sequential frame
    const seqFrame = await evalAsync(sendCommand, `window.runFixture("self_center.jpg", { reset: false })`);
    assert(seqFrame.faceDetected && seqFrame.isTemporalTracking, "Sequential frame must transition to TRACKING mode");
    console.log("  Sequential TRACKING frame verified.");

    // Verify landmarkAdasMs and pnpSolveMs are independently measured (not hardcoded 0.85/0.15)
    const lmTotal = dirResults["self_center.jpg"].landmarkAdasMs + dirResults["self_center.jpg"].pnpSolveMs;
    assert(lmTotal > 0, "Expected positive landmark + PnP timing");
    const lmRatio = dirResults["self_center.jpg"].landmarkAdasMs / lmTotal;
    assert(
      Math.abs(lmRatio - 0.85) > 1e-4,
      `landmarkAdasMs/lmTotal ratio (${lmRatio}) appears hardcoded at 0.85/0.15`
    );

    // Verify invalid frame submission does not permanently deadlock workerBusy
    const invalidRecover = await evalAsync(
      sendCommand,
      `(async function() {
        var settled = false;
        var errMsg = "";
        var p = window.gazeBridge.submitFrame(new Uint8Array(4), 0, 0, 1.5, { pixelFormat: 4, transfer: true })
          .then(function(res) { settled = true; return res; })
          .catch(function(err) { settled = true; errMsg = err && err.message ? err.message : String(err); return null; });
        var timeout = new Promise(function(resolve) { setTimeout(function() { resolve("TIMEOUT"); }, 2000); });
        var race = await Promise.race([p, timeout]);
        return {
          settled: settled,
          timedOut: race === "TIMEOUT",
          workerBusy: window.gazeBridge.workerBusy,
          errMsg: errMsg
        };
      })()`
    );
    assert(
      !invalidRecover.timedOut && invalidRecover.settled && !invalidRecover.workerBusy,
      `Invalid frame submission deadlocked workerBusy: ${JSON.stringify(invalidRecover)}`
    );
    const postErrorValid = await evalAsync(sendCommand, `window.runFixture("self_center.jpg")`);
    assert(postErrorValid && postErrorValid.faceDetected && postErrorValid.gazeSuccess, "Valid frame must succeed after invalid frame error");


    // 2. Eye Openness Signal Separation (Strict TDD bounds)
    console.log("\n--- 2. Eye Openness Signal Separation ---");
    const openBoth = await evalAsync(sendCommand, `window.runFixture("eyes_both_open.jpg")`);
    const closedBoth = await evalAsync(sendCommand, `window.runFixture("eyes_both_wink.jpg")`);
    const leftWink = await evalAsync(sendCommand, `window.runFixture("eyes_anatomical_left_wink.jpg")`);
    await evalAsync(sendCommand, `window.runFixture("eyes_anatomical_right_wink.jpg", { simTimeSec: 1.0 })`);
    const rightWink = await evalAsync(sendCommand, `window.runFixture("eyes_anatomical_right_wink.jpg", { reset: false, simTimeSec: 1.033 })`);

    console.log(`  eyes_both_open:            L=${openBoth.leftOpen.toFixed(3)}, R=${openBoth.rightOpen.toFixed(3)}`);
    console.log(`  eyes_both_wink:            L=${closedBoth.leftOpen.toFixed(3)}, R=${closedBoth.rightOpen.toFixed(3)}`);
    console.log(`  eyes_anatomical_left_wink: L=${leftWink.leftOpen.toFixed(3)}, R=${leftWink.rightOpen.toFixed(3)}`);
    console.log(`  eyes_anatomical_right_wink:L=${rightWink.leftOpen.toFixed(3)}, R=${rightWink.rightOpen.toFixed(3)}`);

    assert(openBoth.leftOpen >= 0.70 && openBoth.rightOpen >= 0.70, "Both eyes open must be >= 0.70");
    assert(closedBoth.leftOpen <= 0.20 && closedBoth.rightOpen <= 0.20, "Both eyes closed must be <= 0.20");
    assert(
      leftWink.leftOpen <= 0.20 && leftWink.rightOpen >= 0.70 && leftWink.rightOpen - leftWink.leftOpen >= 0.50,
      "Left wink signal separation failed"
    );
    assert(
      rightWink.rightOpen <= 0.20 && rightWink.leftOpen >= 0.70 && rightWink.leftOpen - rightWink.rightOpen >= 0.50,
      "Right wink signal separation failed"
    );

    // 3. On-demand debug preview & eye-crop buffers (size + throttle interval)
    console.log("\n--- 3. On-Demand Debug Outputs, Custom Preview Size & Throttle ---");
    const withMedia = await evalAsync(
      sendCommand,
      `window.runFixture("self_center.jpg", { debugOutputsRequested: true })`
    );
    assert(withMedia.hasPreview && withMedia.previewW === 320 && withMedia.previewH === 213 && withMedia.previewLen === 320 * 213 * 3, "Expected aspect-preserving 320x213 RGB preview buffer for 1440x960 fixture");
    assert(withMedia.hasCrops && withMedia.leftCropLen === 10800 && withMedia.rightCropLen === 10800, "Expected 60x60 RGB eye crops");

    const vfRes = await evalAsync(
      sendCommand,
      `window.runVideoFrameFixture("self_center.jpg", { debugOutputsRequested: true })`
    );
    if (!vfRes.unsupported) {
      assert(vfRes.faceDetected && vfRes.gazeSuccess, "VideoFrame zero-copy path must detect face and gaze");
      assert(vfRes.hasPreview && vfRes.previewW === 320 && vfRes.previewH === 213 && vfRes.previewLen === 320 * 213 * 3, "VideoFrame path must emit aspect-preserving 320x213 RGB debug preview");
      assert(vfRes.hasCrops && vfRes.leftCropLen === 10800 && vfRes.rightCropLen === 10800, "VideoFrame path must emit eye crops");
      console.log("  WebCodecs VideoFrame zero-copy path verified.");
    }

    const customMedia = await evalAsync(
      sendCommand,
      `window.runFixture("self_center.jpg", { debugOutputsRequested: true, debugPreviewWidth: 160, debugPreviewHeight: 120 })`
    );
    assert(customMedia.hasPreview && customMedia.previewW === 160 && customMedia.previewH === 107 && customMedia.previewLen === 160 * 107 * 3, "Expected aspect-preserving 160x107 RGB preview buffer for 1440x960 fixture");
    assert(customMedia.hasCrops && customMedia.leftCropLen === 10800 && customMedia.rightCropLen === 10800, "Expected 60x60 BGR eye crops with custom preview size");

    const withoutMedia = await evalAsync(
      sendCommand,
      `window.runFixture("self_center.jpg", { debugOutputsRequested: false })`
    );
    assert(!withoutMedia.hasPreview && !withoutMedia.hasCrops, "Preview and crop buffers must be omitted when debugOutputsRequested is false");

    const throttle1 = await evalAsync(
      sendCommand,
      `window.runFixture("self_center.jpg", { debugOutputsRequested: true, debugImageThrottleInterval: 2 })`
    );
    assert(throttle1.hasPreview && throttle1.hasCrops, "1st frame after enabling debug outputs with throttle=2 must emit");
    const throttle2 = await evalAsync(
      sendCommand,
      `window.runFixture("self_center.jpg", { reset: false, debugOutputsRequested: true, debugImageThrottleInterval: 2 })`
    );
    assert(!throttle2.hasPreview && !throttle2.hasCrops, "2nd frame with throttle=2 must skip debug outputs");
    const throttle3 = await evalAsync(
      sendCommand,
      `window.runFixture("self_center.jpg", { reset: false, debugOutputsRequested: true, debugImageThrottleInterval: 2 })`
    );
    assert(throttle3.hasPreview && throttle3.hasCrops, "3rd frame with throttle=2 must emit debug outputs");

    // 4. CSS Logical-Pixel (lpix) Geometry & Live Pointer Listeners
    console.log("\n--- 4. CSS Logical-Pixel Window Geometry, DPR Invariance & Pointer Listeners ---");
    const listRes = await fetch(`http://127.0.0.1:${SIDECAR_TEST_PORTS.cdpPort}/json/list`);
    const tabsList = await listRes.json();
    const activeTab = tabsList.find((t) => t.type === "page");
    const { windowId } = await sendCommand("Browser.getWindowForTarget", { targetId: activeTab.id });

    await sendCommand("Browser.setWindowBounds", {
      windowId,
      bounds: { left: 100, top: 200, width: 800, height: 600, windowState: "normal" },
    });
    await sleep(500);
    const rect1 = await evalAsync(sendCommand, "window.getCanvasRectCss()");

    await sendCommand("Browser.setWindowBounds", {
      windowId,
      bounds: { left: 250, top: 100, width: 800, height: 600, windowState: "normal" },
    });
    await sleep(500);
    const rect2 = await evalAsync(sendCommand, "window.getCanvasRectCss()");

    const deltaX = rect2.x - rect1.x;
    const deltaY = rect2.y - rect1.y;
    assert(
      Math.abs(deltaX - 150) <= 2 && Math.abs(deltaY - -100) <= 2,
      `Window displacement must be in CSS lpix (expected dx=150, dy=-100; got dx=${deltaX}, dy=${deltaY})`
    );

    await sendCommand("Browser.setWindowBounds", {
      windowId,
      bounds: { left: 250, top: 100, width: 1024, height: 768, windowState: "normal" },
    });
    await sleep(500);
    const rect3 = await evalAsync(sendCommand, "window.getCanvasRectCss()");
    assert(
      Math.abs(rect3.x - rect2.x) <= 2 && Math.abs(rect3.y - rect2.y) <= 2,
      `Resize must preserve canvas origin (got ${rect3.x},${rect3.y} vs ${rect2.x},${rect2.y})`
    );

    // Dynamic canvas aspect ratios
    const aspects = [
      { w: 1280, h: 720 },
      { w: 1680, h: 720 },
      { w: 1024, h: 768 },
      { w: 450, h: 800 },
    ];
    for (const a of aspects) {
      const rAspect = await evalAsync(
        sendCommand,
        `(function(){
          var c = document.getElementById('canvas');
          c.width = ${a.w}; c.height = ${a.h};
          c.style.width = '${a.w}px'; c.style.height = '${a.h}px';
          return window.getCanvasRectCss();
        })()`
      );
      assert(rAspect.width === a.w && rAspect.height === a.h, `Canvas aspect ${a.w}x${a.h} mismatch: ${JSON.stringify(rAspect)}`);
    }

    // DPR invariance across 1.0, 2.0, 3.0 (CSS lpix must NOT scale with DPR)
    await evalAsync(
      sendCommand,
      `(Object.defineProperty(window, 'devicePixelRatio', { get: function(){ return 1.0; }, configurable: true }), true)`
    );
    const baseDprRect = await evalAsync(sendCommand, "window.getCanvasRectCss()");
    for (const dpr of [2.0, 3.0]) {
      await evalAsync(
        sendCommand,
        `(Object.defineProperty(window, 'devicePixelRatio', { get: function(){ return ${dpr}; }, configurable: true }), true)`
      );
      const r = await evalAsync(sendCommand, "window.getCanvasRectCss()");
      assert(
        r.x === baseDprRect.x && r.y === baseDprRect.y && r.width === baseDprRect.width && r.height === baseDprRect.height,
        `DPR=${dpr} must not alter CSS lpix rect (base=${JSON.stringify(baseDprRect)}, got=${JSON.stringify(r)})`
      );
    }

    // Live PointerEvent listeners -> window.__gaze_last_mouse_x/y/buttons
    const ptrProbe = await evalAsync(sendCommand, "window.runPointerProbe()");
    assert(
      Math.abs(ptrProbe.afterMove.x - ptrProbe.afterMove.expectedX) <= 1 &&
        Math.abs(ptrProbe.afterMove.y - ptrProbe.afterMove.expectedY) <= 1 &&
        ptrProbe.afterMove.buttons === 0,
      `Pointer move probe failed: ${JSON.stringify(ptrProbe.afterMove)}`
    );
    assert(
      Math.abs(ptrProbe.afterDown.x - ptrProbe.afterDown.expectedX) <= 1 &&
        Math.abs(ptrProbe.afterDown.y - ptrProbe.afterDown.expectedY) <= 1 &&
        ptrProbe.afterDown.buttons === 1,
      `Pointer down probe failed: ${JSON.stringify(ptrProbe.afterDown)}`
    );
    assert(ptrProbe.afterUpButtons === 0, `Pointer up must clear buttons, got ${ptrProbe.afterUpButtons}`);
    assert(ptrProbe.afterBlurButtons === 0, `Window blur must clear buttons, got ${ptrProbe.afterBlurButtons}`);

    // Cross-origin SecurityError and Fullscreen fallbacks
    await evalAsync(
      sendCommand,
      `(function(){
        Object.defineProperty(window, 'screenX', { get: function(){ throw new DOMException('SecurityError','SecurityError'); } });
        Object.defineProperty(window, 'screenLeft', { get: function(){ throw new DOMException('SecurityError','SecurityError'); } });
        Object.defineProperty(window, 'screenY', { get: function(){ throw new DOMException('SecurityError','SecurityError'); } });
        Object.defineProperty(window, 'screenTop', { get: function(){ throw new DOMException('SecurityError','SecurityError'); } });
      })()`
    );
    const secRect = await evalAsync(sendCommand, "window.getCanvasRectCss()");
    assert(Number.isFinite(secRect.x) && Number.isFinite(secRect.y), "SecurityError fallback returned non-finite coords");

    await evalAsync(
      sendCommand,
      `Object.defineProperty(document, 'fullscreenElement', { get: function(){ return document.getElementById('canvas'); }, configurable: true })`
    );
    const fsRect = await evalAsync(sendCommand, "window.getCanvasRectCss()");
    assert(fsRect.x === 0 && fsRect.y === 0, `Fullscreen must return (0,0), got (${fsRect.x},${fsRect.y})`);

    // Zero external network requests & zero runtime exceptions
    assert(
      externalRequests.length === 0,
      `Disallowed external network requests detected (CDN violation): ${externalRequests.join(", ")}`
    );
    assert(
      runtimeExceptions.length === 0,
      `Uncaught browser runtime exceptions detected: ${runtimeExceptions.join(" | ")}`
    );

    console.log("\n=== ALL REAL 4-MODEL WEB WORKER PARITY & LPIX GEOMETRY TESTS PASSED! ===");
    harness.cleanup();
    process.exit(0);
  } catch (err) {
    console.error("[TestRunner] Test run failed with error:", err);
    if (harness) harness.cleanup();
    process.exit(1);
  }
}

run();
