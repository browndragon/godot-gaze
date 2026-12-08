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

function disposeSessions() {
  detectorSession = null;
  landmarkSession = null;
  eyeStateSession = null;
  gazeSession = null;
}

function getHeapF32Slice(ptrBytes, floatCount) {
  const idx = ptrBytes >>> 2;
  return coreModule.HEAPF32.subarray(idx, idx + floatCount);
}

function copyF32ToWasm(srcFloatArray, dstPtrBytes) {
  const idx = dstPtrBytes >>> 2;
  coreModule.HEAPF32.set(srcFloatArray, idx);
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

  const shape = isNhwc ? [1, yunetH, yunetW, 3] : [1, 3, yunetH, yunetW];
  const tensorCopy = new Float32Array(getHeapF32Slice(inPtr, inLen));
  const inputTensor = new ort.Tensor("float32", tensorCopy, shape);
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
    return 0;
  }
  const lmInPtr = coreModule._gaze_core_get_landmark_input_ptr(coreCtx);
  const lmCopy = new Float32Array(getHeapF32Slice(lmInPtr, EYE_60_FLOATS));
  const lmTensor = new ort.Tensor("float32", lmCopy, [1, 3, 60, 60]);
  const lmResults = await landmarkSession.run({
    [landmarkSession.inputNames[0]]: lmTensor,
  });
  const lmOut = lmResults[landmarkSession.outputNames[0]];
  if (!lmOut || !lmOut.data || lmOut.data.length === 0) {
    return coreModule._gaze_core_finish_landmarks(coreCtx, 0);
  }
  const outPtr = coreModule._gaze_core_alloc_landmark_output(coreCtx, lmOut.data.length);
  copyF32ToWasm(lmOut.data, outPtr);
  return coreModule._gaze_core_finish_landmarks(coreCtx, lmOut.data.length);
}

async function runEyeStateSingle(ptrBytes) {
  const cropCopy = new Float32Array(getHeapF32Slice(ptrBytes, EYE_32_FLOATS));
  const tensor = new ort.Tensor("float32", cropCopy, [1, 3, 32, 32]);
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

  const leftCopy = new Float32Array(getHeapF32Slice(leftPtr, EYE_60_FLOATS));
  const rightCopy = new Float32Array(getHeapF32Slice(rightPtr, EYE_60_FLOATS));
  const anglesCopy = new Float32Array(getHeapF32Slice(anglesPtr, 3));

  const leftT = new ort.Tensor("float32", leftCopy, [1, 3, 60, 60]);
  const rightT = new ort.Tensor("float32", rightCopy, [1, 3, 60, 60]);
  const headT = new ort.Tensor("float32", anglesCopy, [1, 3]);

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
  disposeSessions();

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

async function handleFrame(msg) {
  if (!coreModule || !coreCtx || !detectorSession || !landmarkSession || !eyeStateSession || !gazeSession) {
    return;
  }

  const tTotalStart = performance.now();
  const width = msg.width | 0;
  const height = msg.height | 0;
  const rgba = new Uint8Array(msg.rgba);
  const rgbaPtr = coreModule._gaze_core_alloc_rgba(coreCtx, width, height);
  if (!rgbaPtr) {
    return;
  }
  coreModule.HEAPU8.set(rgba, rgbaPtr);

  const tBeginStart = performance.now();
  const debugOutputs = msg.debugOutputsRequested ? 1 : 0;
  const previewReqW = (msg.debugPreviewWidth | 0) > 0 ? (msg.debugPreviewWidth | 0) : 320;
  const previewReqH = (msg.debugPreviewHeight | 0) > 0 ? (msg.debugPreviewHeight | 0) : 240;
  const beginStatus = coreModule._gaze_core_begin_frame(
    coreCtx,
    width,
    height,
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
    const tLmStart = performance.now();
    poseStatus = await runLandmarksAndPoseStep();
    const lmTotalMs = performance.now() - tLmStart;
    landmarkAdasMs = lmTotalMs * 0.85;
    pnpSolveMs = lmTotalMs * 0.15;

    if (poseStatus === 2) {
      const tRetryFace = performance.now();
      faceOk = await runYuNetStep();
      faceYunetMs = performance.now() - tRetryFace;
      if (faceOk) {
        const tRetryLm = performance.now();
        poseStatus = await runLandmarksAndPoseStep();
        const retryLmMs = performance.now() - tRetryLm;
        landmarkAdasMs = retryLmMs * 0.85;
        pnpSolveMs = retryLmMs * 0.15;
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

  let leftEyeBgr = null;
  let rightEyeBgr = null;
  if (debugOutputs !== 0 && coreModule._gaze_core_has_crops(coreCtx) !== 0) {
    const lPtr = coreModule._gaze_core_get_left_eye_crop_ptr(coreCtx);
    const rPtr = coreModule._gaze_core_get_right_eye_crop_ptr(coreCtx);
    if (lPtr && rPtr) {
      leftEyeBgr = new Uint8Array(coreModule.HEAPU8.subarray(lPtr, lPtr + EYE_CROP_BYTES));
      rightEyeBgr = new Uint8Array(coreModule.HEAPU8.subarray(rPtr, rPtr + EYE_CROP_BYTES));
      transferList.push(leftEyeBgr.buffer, rightEyeBgr.buffer);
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
      leftEyeBgr,
      rightEyeBgr,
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
      disposeSessions();
      if (coreModule && coreCtx) {
        coreModule._gaze_core_destroy(coreCtx);
        coreCtx = 0;
      }
    }
  } catch (err) {
    self.postMessage({
      type: "error",
      frameToken: msg.frameToken || 0,
      message: err && err.message ? err.message : String(err),
    });
  }
};
