// gaze_worker.js
// Dedicated ES Module Web Worker driving ONNX Runtime Web against the shared C++ WASM core.

import * as ort from "./ort/ort.wasm.min.mjs";
import createGazeWorkerCore from "./gaze_worker_core.mjs";

let coreModule = null;
let coreCtx = 0;

let detectorSession = null;
let landmarkSession = null;
let eyeStateSession = null;
let gazeSession = null;

const EYE_32_FLOATS = 3 * 32 * 32;
const EYE_60_FLOATS = 3 * 60 * 60;
const EYE_CROP_BYTES = 60 * 60 * 3;
const YUNET_SCORE_THRESH = 0.25;
const YUNET_NMS_THRESH = 0.3;

// PixelFormat constants matching src/core/raw_frame.hpp
const PF_BGRA8 = 3;
const PF_RGBA8 = 4;
const PF_NV12 = 6;
const PF_I420 = 7;

// ColorRange constants matching src/core/raw_frame.hpp
const CR_FULL = 0;
const CR_VIDEO_BT601 = 1;
const CR_VIDEO_BT709 = 2;

// Reusable staging buffers to avoid per-model Float32Array heap allocations
let yunetStaging = new Float32Array(0);
const lmStaging = new Float32Array(EYE_60_FLOATS);
const eye32Staging = new Float32Array(EYE_32_FLOATS);
const adasLeftStaging = new Float32Array(EYE_60_FLOATS);
const adasRightStaging = new Float32Array(EYE_60_FLOATS);
const headAnglesStaging = new Float32Array(3);

let fallbackCanvas = null;
let fallbackCtx = null;

async function disposeSessions() {
  const sessions = [detectorSession, landmarkSession, eyeStateSession, gazeSession];
  detectorSession = null;
  landmarkSession = null;
  eyeStateSession = null;
  gazeSession = null;
  for (const s of sessions) {
    if (s && typeof s.release === "function") {
      try {
        await s.release();
      } catch (_) {}
    }
  }
}

function getHeapF32Slice(ptrBytes, floatCount) {
  const idx = ptrBytes >>> 2;
  return coreModule.HEAPF32.subarray(idx, idx + floatCount);
}

function copyF32ToWasm(srcFloatArray, dstPtrBytes) {
  const idx = dstPtrBytes >>> 2;
  coreModule.HEAPF32.set(srcFloatArray, idx);
}

function mapVideoFrameColorRange(vf) {
  const cs = vf.colorSpace;
  if (!cs || cs.fullRange !== false) {
    return CR_FULL;
  }
  return cs.matrix === "bt709" ? CR_VIDEO_BT709 : CR_VIDEO_BT601;
}

async function ingestVideoFrameIntoWasm(vf) {
  const w = (vf.displayWidth || vf.codedWidth) | 0;
  const h = (vf.displayHeight || vf.codedHeight) | 0;
  if (w <= 0 || h <= 0) {
    return null;
  }

  const fmt = vf.format;
  const colorRange = mapVideoFrameColorRange(vf);

  if (fmt === "NV12" || fmt === "NV12A" || fmt === "I420" || fmt === "I420A" || fmt === "BGRA" || fmt === "BGRX" || fmt === "RGBA" || fmt === "RGBX") {
    const allocBytes = vf.allocationSize();
    const dstPtr = coreModule._gaze_core_alloc_raw_input(coreCtx, allocBytes);
    if (!dstPtr) {
      return null;
    }
    const dstView = coreModule.HEAPU8.subarray(dstPtr, dstPtr + allocBytes);
    const layout = await vf.copyTo(dstView);
    const s0 = layout && layout[0] ? (layout[0].stride | 0) : 0;
    const s1 = layout && layout[1] ? (layout[1].stride | 0) : 0;
    const s2 = layout && layout[2] ? (layout[2].stride | 0) : 0;
    const off1 = layout && layout[1] ? (layout[1].offset | 0) : 0;
    const off2 = layout && layout[2] ? (layout[2].offset | 0) : 0;

    let pixelFormat = PF_RGBA8;
    if (fmt === "NV12" || fmt === "NV12A") {
      pixelFormat = PF_NV12;
    } else if (fmt === "I420" || fmt === "I420A") {
      pixelFormat = PF_I420;
    } else if (fmt === "BGRA" || fmt === "BGRX") {
      pixelFormat = PF_BGRA8;
    }
    return {
      width: w,
      height: h,
      pixelFormat,
      colorRange,
      stride0: s0,
      stride1: s1,
      stride2: s2,
      plane1Offset: off1,
      plane2Offset: off2,
    };
  }

  // Generic OffscreenCanvas fallback for exotic VideoPixelFormats
  if (typeof OffscreenCanvas !== "undefined") {
    if (!fallbackCanvas) {
      fallbackCanvas = new OffscreenCanvas(w, h);
      fallbackCtx = fallbackCanvas.getContext("2d", { willReadFrequently: true });
    }
    if (fallbackCanvas.width !== w || fallbackCanvas.height !== h) {
      fallbackCanvas.width = w;
      fallbackCanvas.height = h;
    }
    fallbackCtx.drawImage(vf, 0, 0, w, h);
    const imgData = fallbackCtx.getImageData(0, 0, w, h);
    const byteLen = imgData.data.byteLength;
    const dstPtr = coreModule._gaze_core_alloc_raw_input(coreCtx, byteLen);
    if (!dstPtr) {
      return null;
    }
    coreModule.HEAPU8.set(imgData.data, dstPtr);
    return {
      width: w,
      height: h,
      pixelFormat: PF_RGBA8,
      colorRange: CR_FULL,
      stride0: w * 4,
      stride1: 0,
      stride2: 0,
      plane1Offset: 0,
      plane2Offset: 0,
    };
  }

  return null;
}

async function runYuNetStep() {
  const inPtr = coreModule._gaze_core_get_yunet_input_ptr(coreCtx);
  const inLen = coreModule._gaze_core_get_yunet_input_len(coreCtx);
  const yunetW = coreModule._gaze_core_get_yunet_width(coreCtx);
  const yunetH = coreModule._gaze_core_get_yunet_height(coreCtx);
  const isNhwc = coreModule._gaze_core_get_yunet_is_nhwc(coreCtx) !== 0;

  if (!inPtr || inLen <= 0) {
    return false;
  }

  if (yunetStaging.length !== inLen) {
    yunetStaging = new Float32Array(inLen);
  }
  yunetStaging.set(getHeapF32Slice(inPtr, inLen));

  const shape = isNhwc ? [1, yunetH, yunetW, 3] : [1, 3, yunetH, yunetW];
  const inputTensor = new ort.Tensor("float32", yunetStaging, shape);
  const results = await detectorSession.run({
    [detectorSession.inputNames[0]]: inputTensor,
  });

  for (let s = 0; s < 3; s++) {
    const clsOut = results[detectorSession.outputNames[s]];
    const objOut = results[detectorSession.outputNames[3 + s]];
    const bboxOut = results[detectorSession.outputNames[6 + s]];
    const kpsOut = results[detectorSession.outputNames[9 + s]];

    if (!clsOut || !objOut || !bboxOut || !kpsOut) {
      return false;
    }

    const clsPtr = coreModule._gaze_core_alloc_yunet_stride_buffer(coreCtx, s, 0, clsOut.data.length);
    const objPtr = coreModule._gaze_core_alloc_yunet_stride_buffer(coreCtx, s, 1, objOut.data.length);
    const bboxPtr = coreModule._gaze_core_alloc_yunet_stride_buffer(coreCtx, s, 2, bboxOut.data.length);
    const kpsPtr = coreModule._gaze_core_alloc_yunet_stride_buffer(coreCtx, s, 3, kpsOut.data.length);

    copyF32ToWasm(clsOut.data, clsPtr);
    copyF32ToWasm(objOut.data, objPtr);
    copyF32ToWasm(bboxOut.data, bboxPtr);
    copyF32ToWasm(kpsOut.data, kpsPtr);
  }

  return coreModule._gaze_core_finish_yunet(coreCtx, YUNET_SCORE_THRESH, YUNET_NMS_THRESH) !== 0;
}

async function runLandmarksAndPoseStep() {
  if (coreModule._gaze_core_prepare_landmarks(coreCtx) === 0) {
    return { status: 0, landmarkMs: 0.0, pnpMs: 0.0 };
  }
  const lmInPtr = coreModule._gaze_core_get_landmark_input_ptr(coreCtx);
  lmStaging.set(getHeapF32Slice(lmInPtr, EYE_60_FLOATS));
  const lmTensor = new ort.Tensor("float32", lmStaging, [1, 3, 60, 60]);
  const tLmStart = performance.now();
  const lmResults = await landmarkSession.run({
    [landmarkSession.inputNames[0]]: lmTensor,
  });
  const landmarkMs = performance.now() - tLmStart;

  const lmOut = lmResults[landmarkSession.outputNames[0]];
  const tPnpStart = performance.now();
  let status = 0;
  if (!lmOut || !lmOut.data || lmOut.data.length === 0) {
    status = coreModule._gaze_core_finish_landmarks(coreCtx, 0);
  } else {
    const outPtr = coreModule._gaze_core_alloc_landmark_output(coreCtx, lmOut.data.length);
    copyF32ToWasm(lmOut.data, outPtr);
    status = coreModule._gaze_core_finish_landmarks(coreCtx, lmOut.data.length);
  }
  const pnpMs = performance.now() - tPnpStart;
  return { status, landmarkMs, pnpMs };
}

async function runEyeStateSingle(ptrBytes) {
  eye32Staging.set(getHeapF32Slice(ptrBytes, EYE_32_FLOATS));
  const tensor = new ort.Tensor("float32", eye32Staging, [1, 3, 32, 32]);
  const res = await eyeStateSession.run({
    [eyeStateSession.inputNames[0]]: tensor,
  });
  const out = res[eyeStateSession.outputNames[0]];
  return out && out.data ? out.data : null;
}

async function runGazeEstimation() {
  const leftPtr = coreModule._gaze_core_get_adas_left_eye_60_ptr(coreCtx);
  const rightPtr = coreModule._gaze_core_get_adas_right_eye_60_ptr(coreCtx);
  const anglesPtr = coreModule._gaze_core_get_head_angles_ptr(coreCtx);

  adasLeftStaging.set(getHeapF32Slice(leftPtr, EYE_60_FLOATS));
  adasRightStaging.set(getHeapF32Slice(rightPtr, EYE_60_FLOATS));
  headAnglesStaging.set(getHeapF32Slice(anglesPtr, 3));

  const leftT = new ort.Tensor("float32", adasLeftStaging, [1, 3, 60, 60]);
  const rightT = new ort.Tensor("float32", adasRightStaging, [1, 3, 60, 60]);
  const headT = new ort.Tensor("float32", headAnglesStaging, [1, 3]);

  const feeds = {
    [gazeSession.inputNames[0]]: leftT,
    [gazeSession.inputNames[1]]: rightT,
    [gazeSession.inputNames[2]]: headT,
  };
  const res = await gazeSession.run(feeds);
  const out = res[gazeSession.outputNames[0]];
  return out && out.data ? out.data : null;
}

async function handleInit(msg) {
  await disposeSessions();

  const ortBaseUrl = new URL("./ort/", import.meta.url).href;
  ort.env.wasm.wasmPaths = ortBaseUrl;
  ort.env.wasm.numThreads =
    typeof SharedArrayBuffer !== "undefined" && self.crossOriginIsolated
      ? Math.min(2, navigator.hardwareConcurrency || 1)
      : 1;

  if (!coreModule) {
    coreModule = await createGazeWorkerCore();
  }
  if (coreCtx) {
    coreModule._gaze_core_destroy(coreCtx);
    coreCtx = 0;
  }
  coreCtx = coreModule._gaze_core_create();

  const sessionOpts = { executionProviders: ["wasm"] };
  const [det, ldm, eye, gaz] = await Promise.all([
    ort.InferenceSession.create(new Uint8Array(msg.yunet), sessionOpts),
    ort.InferenceSession.create(new Uint8Array(msg.landmarks), sessionOpts),
    ort.InferenceSession.create(new Uint8Array(msg.eyeState), sessionOpts),
    ort.InferenceSession.create(new Uint8Array(msg.gaze), sessionOpts),
  ]);

  detectorSession = det;
  landmarkSession = ldm;
  eyeStateSession = eye;
  gazeSession = gaz;

  // Match YuNet expected spatial dimensions if reported by ORT metadata.
  let yunetW = 640;
  let yunetH = 640;
  let isNhwc = false;
  try {
    const meta = detectorSession.inputMetadata?.[detectorSession.inputNames[0]];
    const dims = meta?.dimensions;
    if (Array.isArray(dims) && dims.length === 4) {
      if (dims[1] === 3 && dims[2] > 0 && dims[3] > 0) {
        isNhwc = false;
        yunetH = dims[2];
        yunetW = dims[3];
      } else if (dims[3] === 3 && dims[1] > 0 && dims[2] > 0) {
        isNhwc = true;
        yunetH = dims[1];
        yunetW = dims[2];
      }
    }
  } catch (_) {}

  coreModule._gaze_core_configure_yunet(coreCtx, yunetW, yunetH, isNhwc ? 1 : 0);
  self.postMessage({ type: "ready" });
}

function postFrameError(msg, message) {
  self.postMessage({
    type: "error",
    frameToken: msg && msg.frameToken ? msg.frameToken : 0,
    message,
  });
}

async function handleFrame(msg) {
  if (!coreModule || !coreCtx || !detectorSession || !landmarkSession || !eyeStateSession || !gazeSession) {
    if (msg.videoFrame) {
      try { msg.videoFrame.close(); } catch (_) {}
    }
    postFrameError(msg, "Gaze worker sessions are not initialized");
    return;
  }

  const tTotalStart = performance.now();
  let desc = null;

  if (msg.videoFrame) {
    const vf = msg.videoFrame;
    try {
      desc = await ingestVideoFrameIntoWasm(vf);
    } finally {
      try { vf.close(); } catch (_) {}
    }
    if (!desc) {
      postFrameError(msg, "Failed to ingest VideoFrame into WASM core");
      return;
    }
  } else {
    const rawBuf = msg.buffer;
    if (!rawBuf) {
      postFrameError(msg, "Missing raw frame buffer");
      return;
    }
    const rawView = new Uint8Array(rawBuf);
    const rawPtr = coreModule._gaze_core_alloc_raw_input(coreCtx, rawView.byteLength);
    if (!rawPtr) {
      postFrameError(msg, "Failed to allocate WASM raw frame buffer");
      return;
    }
    coreModule.HEAPU8.set(rawView, rawPtr);
    desc = {
      width: msg.width | 0,
      height: msg.height | 0,
      pixelFormat: (msg.pixelFormat | 0) > 0 ? (msg.pixelFormat | 0) : PF_RGBA8,
      colorRange: msg.colorRange | 0,
      stride0: msg.stride0 | 0,
      stride1: msg.stride1 | 0,
      stride2: msg.stride2 | 0,
      plane1Offset: msg.plane1Offset | 0,
      plane2Offset: msg.plane2Offset | 0,
    };
  }

  const tBeginStart = performance.now();
  const debugOutputs = msg.debugOutputsRequested ? 1 : 0;
  const previewReqW = (msg.debugPreviewWidth | 0) > 0 ? (msg.debugPreviewWidth | 0) : 320;
  const previewReqH = (msg.debugPreviewHeight | 0) > 0 ? (msg.debugPreviewHeight | 0) : 240;
  if (coreModule._gaze_core_set_tracking_config) {
    const hystDeg = Number.isFinite(msg.rollHintHysteresisDeg) ? msg.rollHintHysteresisDeg : 1.0;
    const roiMin = Number.isFinite(msg.trackingRoiLmRatioMin) ? msg.trackingRoiLmRatioMin : 0.55;
    const roiMax = Number.isFinite(msg.trackingRoiLmRatioMax) ? msg.trackingRoiLmRatioMax : 1.15;
    coreModule._gaze_core_set_tracking_config(coreCtx, hystDeg, roiMin, roiMax);
  }
  const beginStatus = coreModule._gaze_core_begin_frame(
    coreCtx,
    desc.width,
    desc.height,
    desc.pixelFormat,
    desc.colorRange,
    desc.stride0,
    desc.stride1,
    desc.stride2,
    desc.plane1Offset,
    desc.plane2Offset,
    msg.timestamp,
    msg.focalLengthPx,
    msg.cameraRollDeg,
    msg.autoRollEnabled ? 1 : 0,
    msg.rollHintRad,
    debugOutputs,
    previewReqW,
    previewReqH
  );
  const rollPrewarpMs = performance.now() - tBeginStart;

  if (beginStatus < 0) {
    postFrameError(msg, `Invalid frame dimensions or layout (width=${desc.width}, height=${desc.height}, format=${desc.pixelFormat})`);
    return;
  }

  let faceYunetMs = 0.0;
  let landmarkAdasMs = 0.0;
  let pnpSolveMs = 0.0;
  let eyeCropWarpMs = 0.0;
  let eyeStateMs = 0.0;
  let gazeDirectionMs = 0.0;
  let unrollMs = 0.0;

  let faceOk = beginStatus === 0;
  if (beginStatus === 1) {
    const tFaceStart = performance.now();
    faceOk = await runYuNetStep();
    faceYunetMs = performance.now() - tFaceStart;
  }

  let poseStatus = 0;
  if (faceOk) {
    const lmStep = await runLandmarksAndPoseStep();
    poseStatus = lmStep.status;
    landmarkAdasMs = lmStep.landmarkMs;
    pnpSolveMs = lmStep.pnpMs;

    if (poseStatus === 2) {
      const tRetryFace = performance.now();
      faceOk = await runYuNetStep();
      faceYunetMs = performance.now() - tRetryFace;
      if (faceOk) {
        const retryStep = await runLandmarksAndPoseStep();
        poseStatus = retryStep.status;
        landmarkAdasMs = retryStep.landmarkMs;
        pnpSolveMs = retryStep.pnpMs;
      } else {
        poseStatus = 0;
      }
    }
  }

  if (poseStatus === 1) {
    const tCropStart = performance.now();
    const prepOk = coreModule._gaze_core_prepare_eyes_and_gaze(coreCtx) !== 0;
    eyeCropWarpMs = performance.now() - tCropStart;

    if (prepOk) {
      const tEyeStart = performance.now();
      const leftEyeOut = await runEyeStateSingle(
        coreModule._gaze_core_get_left_eye_32_ptr(coreCtx)
      );
      const rightEyeOut = await runEyeStateSingle(
        coreModule._gaze_core_get_right_eye_32_ptr(coreCtx)
      );
      eyeStateMs = performance.now() - tEyeStart;

      const tGazeStart = performance.now();
      const gazeOut = await runGazeEstimation();
      gazeDirectionMs = performance.now() - tGazeStart;

      let leftLen = 0;
      let rightLen = 0;
      if (leftEyeOut) {
        leftLen = leftEyeOut.length;
        const leftPtr = coreModule._gaze_core_alloc_eye_state_output(coreCtx, 0, leftLen);
        copyF32ToWasm(leftEyeOut, leftPtr);
      }
      if (rightEyeOut) {
        rightLen = rightEyeOut.length;
        const rightPtr = coreModule._gaze_core_alloc_eye_state_output(coreCtx, 1, rightLen);
        copyF32ToWasm(rightEyeOut, rightPtr);
      }

      let gazeLen = 0;
      if (gazeOut) {
        gazeLen = gazeOut.length;
        const gazePtr = coreModule._gaze_core_alloc_gaze_output(coreCtx, gazeLen);
        copyF32ToWasm(gazeOut, gazePtr);
      }

      const tUnrollStart = performance.now();
      coreModule._gaze_core_finish_frame(coreCtx, 1, leftLen, rightLen, gazeLen);
      unrollMs = performance.now() - tUnrollStart;
    } else {
      coreModule._gaze_core_finish_no_face(coreCtx);
    }
  } else {
    coreModule._gaze_core_finish_no_face(coreCtx);
  }

  const totalPipelineMs = performance.now() - tTotalStart;

  const pktLen = coreModule._gaze_core_get_packet_len();
  const pktPtr = coreModule._gaze_core_get_packet_ptr(coreCtx);
  const packet = new Float32Array(getHeapF32Slice(pktPtr, pktLen));
  packet[114] = rollPrewarpMs;
  packet[115] = faceYunetMs;
  packet[116] = landmarkAdasMs;
  packet[117] = pnpSolveMs;
  packet[118] = eyeCropWarpMs;
  packet[119] = eyeStateMs;
  packet[120] = gazeDirectionMs;
  packet[121] = unrollMs;
  packet[122] = totalPipelineMs;

  const transferList = [packet.buffer];
  let previewRgb = null;
  let previewW = 0;
  let previewH = 0;
  if (debugOutputs !== 0) {
    const prevPtr = coreModule._gaze_core_get_preview_rgb_ptr(coreCtx);
    if (prevPtr) {
      previewW = coreModule._gaze_core_get_preview_width(coreCtx);
      previewH = coreModule._gaze_core_get_preview_height(coreCtx);
      const prevBytes = previewW * previewH * 3;
      previewRgb = new Uint8Array(coreModule.HEAPU8.subarray(prevPtr, prevPtr + prevBytes));
      transferList.push(previewRgb.buffer);
    }
  }

  let leftEyeRgb = null;
  let rightEyeRgb = null;
  if (debugOutputs !== 0 && coreModule._gaze_core_has_crops(coreCtx) !== 0) {
    const lPtr = coreModule._gaze_core_get_left_eye_crop_ptr(coreCtx);
    const rPtr = coreModule._gaze_core_get_right_eye_crop_ptr(coreCtx);
    if (lPtr && rPtr) {
      leftEyeRgb = new Uint8Array(coreModule.HEAPU8.subarray(lPtr, lPtr + EYE_CROP_BYTES));
      rightEyeRgb = new Uint8Array(coreModule.HEAPU8.subarray(rPtr, rPtr + EYE_CROP_BYTES));
      transferList.push(leftEyeRgb.buffer, rightEyeRgb.buffer);
    }
  }

  self.postMessage(
    {
      type: "result",
      frameToken: msg.frameToken || 0,
      timestamp: msg.timestamp,
      packet,
      previewRgb,
      previewW,
      previewH,
      leftEyeRgb,
      rightEyeRgb,
    },
    transferList
  );
}

self.onmessage = async (event) => {
  const msg = event.data;
  if (!msg || !msg.type) return;

  try {
    if (msg.type === "init") {
      await handleInit(msg);
    } else if (msg.type === "frame") {
      await handleFrame(msg);
    } else if (msg.type === "reset") {
      if (coreModule && coreCtx) {
        coreModule._gaze_core_reset(coreCtx);
      }
    } else if (msg.type === "destroy") {
      await disposeSessions();
      if (coreModule && coreCtx) {
        coreModule._gaze_core_destroy(coreCtx);
        coreCtx = 0;
      }
    }
  } catch (err) {
    if (msg.videoFrame) {
      try { msg.videoFrame.close(); } catch (_) {}
    }
    self.postMessage({
      type: "error",
      frameToken: msg.frameToken || 0,
      message: err && err.message ? err.message : String(err),
    });
  }
};
