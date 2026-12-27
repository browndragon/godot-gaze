// gaze_bridge.js
// Thin main-thread lifecycle, camera capture, and CSS logical-pixel mouse bridge
// forwarding frames to the dedicated gaze_worker.js Web Worker.

(function () {
  if (window.gazeBridge) {
    return;
  }

  const currentScript = document.currentScript;
  const bridgeScriptUrl =
    currentScript && currentScript.src
      ? currentScript.src
      : new URL("./web/gaze_bridge.js", window.location.href).href;
  const workerScriptUrl = new URL("./gaze_worker.js", bridgeScriptUrl).href;

  function getCanvasElement() {
    return (
      document.getElementById("canvas") ||
      document.querySelector("canvas#canvas") ||
      document.querySelector("canvas")
    );
  }

  function getCanvasScreenRect() {
    const canvas = getCanvasElement();
    const rect = canvas ? canvas.getBoundingClientRect() : { left: 0, top: 0, width: window.innerWidth || 0, height: window.innerHeight || 0 };

    const isFullscreen = !!(
      document.fullscreenElement ||
      document.webkitFullscreenElement ||
      document.mozFullScreenElement ||
      document.msFullscreenElement ||
      (window.innerWidth &&
        window.screen &&
        window.innerWidth === window.screen.width &&
        window.innerHeight === window.screen.height)
    );

    if (isFullscreen) {
      return {
        x: 0,
        y: 0,
        width: Math.round(rect.width || window.innerWidth || 0),
        height: Math.round(rect.height || window.innerHeight || 0),
      };
    }

    let winLeft = 0;
    let winTop = 0;
    try {
      const sx = window.screenLeft !== undefined ? window.screenLeft : window.screenX;
      const sy = window.screenTop !== undefined ? window.screenTop : window.screenY;
      winLeft = Number.isFinite(sx) ? sx : 0;
      winTop = Number.isFinite(sy) ? sy : 0;
    } catch (_) {
      winLeft = 0;
      winTop = 0;
    }

    let borderOffset = 0;
    let chromeOffset = 0;
    try {
      if (window.outerWidth && window.innerWidth) {
        borderOffset = Math.max(0, (window.outerWidth - window.innerWidth) / 2);
      }
      if (window.outerHeight && window.innerHeight) {
        chromeOffset = Math.max(0, window.outerHeight - window.innerHeight - borderOffset);
      }
    } catch (_) {}

    return {
      x: Math.round(winLeft + borderOffset + rect.left),
      y: Math.round(winTop + chromeOffset + rect.top),
      width: Math.round(rect.width),
      height: Math.round(rect.height),
    };
  }

  function mapDomButtonsToGodotMask(domButtons) {
    let mask = 0;
    if (domButtons & 1) mask |= 1; // Left
    if (domButtons & 2) mask |= 2; // Right
    if (domButtons & 4) mask |= 4; // Middle
    return mask;
  }

  const gazeBridge = {
    worker: null,
    modelsReady: false,
    modelsInitializing: false,
    workerBusy: false,
    cameraActive: false,
    desiredWidth: 640,
    desiredHeight: 480,
    stream: null,
    video: null,
    captureCanvas: null,
    captureCtx: null,
    _trackReader: null,
    rafId: 0,
    frameSeq: 0,

    flags: {
      debugOutputsRequested: false,
      debugPreviewWidth: 320,
      debugPreviewHeight: 240,
      debugImageThrottleInterval: 1,
      cameraRollDeg: 0.0,
      autoRollEnabled: true,
      rollHintRad: 0.0,
      focalLengthPx: -1.0,
      rollHintHysteresisDeg: 1.0,
      trackingRoiLmRatioMin: 0.55,
      trackingRoiLmRatioMax: 1.15,
    },
    debugFrameSeq: 0,

    _pendingInitResolve: null,
    _pendingInitReject: null,
    _pendingStartCamera: null,
    _frameWaiters: new Map(),
    _listenersAttached: false,

    _onPointerEvent: null,
    _onWindowBlur: null,

    _attachPointerListeners: function () {
      if (this._listenersAttached) return;
      this._listenersAttached = true;

      this._onPointerEvent = function (e) {
        const canvas = getCanvasElement();
        const domRect = canvas ? canvas.getBoundingClientRect() : { left: 0, top: 0 };
        const screenRect = getCanvasScreenRect();
        window.__gaze_last_mouse_x = screenRect.x + (e.clientX - domRect.left);
        window.__gaze_last_mouse_y = screenRect.y + (e.clientY - domRect.top);
        if (typeof e.buttons === "number") {
          window.__gaze_last_mouse_buttons = mapDomButtonsToGodotMask(e.buttons);
        }
      };

      this._onWindowBlur = function () {
        window.__gaze_last_mouse_buttons = 0;
      };

      window.addEventListener("pointermove", this._onPointerEvent, { passive: true });
      window.addEventListener("pointerdown", this._onPointerEvent, { passive: true });
      window.addEventListener("pointerup", this._onPointerEvent, { passive: true });
      window.addEventListener("blur", this._onWindowBlur, { passive: true });
    },

    _detachPointerListeners: function () {
      if (!this._listenersAttached) return;
      this._listenersAttached = false;
      if (this._onPointerEvent) {
        window.removeEventListener("pointermove", this._onPointerEvent);
        window.removeEventListener("pointerdown", this._onPointerEvent);
        window.removeEventListener("pointerup", this._onPointerEvent);
      }
      if (this._onWindowBlur) {
        window.removeEventListener("blur", this._onWindowBlur);
      }
      this._onPointerEvent = null;
      this._onWindowBlur = null;
    },

    _ensureWorker: function () {
      if (this.worker) return this.worker;

      const worker = new Worker(workerScriptUrl, { type: "module" });
      const self = this;

      worker.onmessage = function (event) {
        const msg = event.data;
        if (!msg || !msg.type) return;

        if (msg.type === "ready") {
          self.modelsInitializing = false;
          self.modelsReady = true;
          if (self._pendingInitResolve) {
            self._pendingInitResolve();
            self._pendingInitResolve = null;
            self._pendingInitReject = null;
          }
          if (window.godotGaze && window.godotGaze.on_ready) {
            window.godotGaze.on_ready(self);
          }
          if (self._pendingStartCamera) {
            const pending = self._pendingStartCamera;
            self._pendingStartCamera = null;
            self.startCamera(pending.width, pending.height);
          } else if (window.__gaze_pending_camera) {
            const pending = window.__gaze_pending_camera;
            delete window.__gaze_pending_camera;
            self.startCamera(pending.width, pending.height);
          }
          return;
        }

        if (msg.type === "result") {
          self.workerBusy = false;
          window.__gaze_latest_result = msg;
          if (window.godotGaze && window.godotGaze.feed_gaze) {
            window.godotGaze.feed_gaze();
          }
          const token = msg.frameToken || 0;
          const waiter = self._frameWaiters.get(token);
          if (waiter) {
            self._frameWaiters.delete(token);
            waiter.resolve(msg);
          }
          return;
        }

        if (msg.type === "error") {
          self.workerBusy = false;
          self.modelsInitializing = false;
          const err = new Error(msg.message || "Gaze Worker error");
          if (self._pendingInitReject) {
            self._pendingInitReject(err);
            self._pendingInitResolve = null;
            self._pendingInitReject = null;
          }
          const token = msg.frameToken || 0;
          const waiter = self._frameWaiters.get(token);
          if (waiter) {
            self._frameWaiters.delete(token);
            waiter.reject(err);
          }
          if (window.godotGaze && window.godotGaze.on_error) {
            window.godotGaze.on_error(err.message);
          }
        }
      };

      worker.onerror = function (err) {
        self.workerBusy = false;
        self.modelsInitializing = false;
        const message = err && err.message ? err.message : "Worker script error";
        const workerErr = new Error(message);
        if (self._pendingInitReject) {
          self._pendingInitReject(workerErr);
          self._pendingInitResolve = null;
          self._pendingInitReject = null;
        }
        for (const [, waiter] of self._frameWaiters.entries()) {
          waiter.reject(workerErr);
        }
        self._frameWaiters.clear();
        if (window.godotGaze && window.godotGaze.on_error) {
          window.godotGaze.on_error(message);
        }
      };

      this.worker = worker;
      return worker;
    },

    getCanvasScreenRect,

    initModels: function (yunetU8, landmarksU8, eyeStateU8, gazeU8) {
      this._attachPointerListeners();
      this.modelsReady = false;
      this.modelsInitializing = true;

      const worker = this._ensureWorker();
      const yunetBuf = new Uint8Array(yunetU8);
      const lmBuf = new Uint8Array(landmarksU8);
      const eyeBuf = new Uint8Array(eyeStateU8);
      const gazeBuf = new Uint8Array(gazeU8);

      const self = this;
      return new Promise(function (resolve, reject) {
        self._pendingInitResolve = resolve;
        self._pendingInitReject = reject;
        worker.postMessage(
          {
            type: "init",
            yunet: yunetBuf.buffer,
            landmarks: lmBuf.buffer,
            eyeState: eyeBuf.buffer,
            gaze: gazeBuf.buffer,
          },
          [yunetBuf.buffer, lmBuf.buffer, eyeBuf.buffer, gazeBuf.buffer]
        );
      });
    },

    setFlags: function (partialFlags) {
      if (!partialFlags || typeof partialFlags !== "object") return;
      if (partialFlags.debugOutputsRequested !== undefined) {
        const nextReq = !!partialFlags.debugOutputsRequested;
        if (!nextReq) {
          this.debugFrameSeq = 0;
        }
        this.flags.debugOutputsRequested = nextReq;
      }
      if (partialFlags.debugPreviewWidth !== undefined) {
        const w = Number(partialFlags.debugPreviewWidth) | 0;
        if (w > 0) this.flags.debugPreviewWidth = w;
      }
      if (partialFlags.debugPreviewHeight !== undefined) {
        const h = Number(partialFlags.debugPreviewHeight) | 0;
        if (h > 0) this.flags.debugPreviewHeight = h;
      }
      if (partialFlags.debugImageThrottleInterval !== undefined) {
        const t = Number(partialFlags.debugImageThrottleInterval) | 0;
        if (t >= 1) this.flags.debugImageThrottleInterval = t;
      }
      if (partialFlags.cameraRollDeg !== undefined) {
        this.flags.cameraRollDeg = Number(partialFlags.cameraRollDeg) || 0.0;
      }
      if (partialFlags.autoRollEnabled !== undefined) {
        this.flags.autoRollEnabled = !!partialFlags.autoRollEnabled;
      }
      if (partialFlags.rollHintRad !== undefined) {
        this.flags.rollHintRad = Number(partialFlags.rollHintRad) || 0.0;
      }
      if (partialFlags.focalLengthPx !== undefined) {
        this.flags.focalLengthPx = Number(partialFlags.focalLengthPx);
      }
      if (partialFlags.rollHintHysteresisDeg !== undefined) {
        const h = Number(partialFlags.rollHintHysteresisDeg);
        if (Number.isFinite(h) && h >= 0.0) this.flags.rollHintHysteresisDeg = h;
      }
      if (partialFlags.trackingRoiLmRatioMin !== undefined) {
        const lo = Number(partialFlags.trackingRoiLmRatioMin);
        if (Number.isFinite(lo) && lo > 0.0) this.flags.trackingRoiLmRatioMin = lo;
      }
      if (partialFlags.trackingRoiLmRatioMax !== undefined) {
        const hi = Number(partialFlags.trackingRoiLmRatioMax);
        if (Number.isFinite(hi) && hi > 0.0) this.flags.trackingRoiLmRatioMax = hi;
      }
    },

    _nextDebugEmit: function () {
      const debugRequested =
        this.flags.debugOutputsRequested ||
        !!(window.godotGaze && window.godotGaze.debugOutputsRequested);
      const throttle = this.flags.debugImageThrottleInterval >= 1 ? this.flags.debugImageThrottleInterval : 1;
      let emitDebugOutputs = false;
      if (debugRequested) {
        emitDebugOutputs = (this.debugFrameSeq % throttle) === 0;
        this.debugFrameSeq++;
      } else {
        this.debugFrameSeq = 0;
      }
      return emitDebugOutputs;
    },

    submitFrame: function (pixelU8, width, height, timestampSec, opts) {
      this._attachPointerListeners();
      if (!this.worker || !this.modelsReady) {
        return Promise.reject(new Error("Gaze worker not initialized"));
      }
      if (this.workerBusy) {
        return Promise.resolve(null);
      }

      opts = opts || {};
      this.workerBusy = true;
      const token = ++this.frameSeq;
      const canDirectTransfer =
        !!opts.transfer &&
        pixelU8 &&
        pixelU8.buffer instanceof ArrayBuffer &&
        pixelU8.byteOffset === 0 &&
        pixelU8.byteLength === pixelU8.buffer.byteLength;
      const transferBuf = canDirectTransfer ? pixelU8.buffer : new Uint8Array(pixelU8).buffer;
      const ts = Number.isFinite(timestampSec) ? timestampSec : performance.now() / 1000.0;
      const emitDebugOutputs = this._nextDebugEmit();

      const self = this;
      const promise = new Promise(function (resolve, reject) {
        self._frameWaiters.set(token, { resolve, reject });
      });

      this.worker.postMessage(
        {
          type: "frame",
          frameToken: token,
          buffer: transferBuf,
          width: width | 0,
          height: height | 0,
          pixelFormat: (opts.pixelFormat | 0) > 0 ? (opts.pixelFormat | 0) : 4,
          colorRange: opts.colorRange | 0,
          stride0: opts.stride0 | 0,
          stride1: opts.stride1 | 0,
          stride2: opts.stride2 | 0,
          plane1Offset: opts.plane1Offset | 0,
          plane2Offset: opts.plane2Offset | 0,
          timestamp: ts,
          focalLengthPx: this.flags.focalLengthPx,
          cameraRollDeg: this.flags.cameraRollDeg,
          autoRollEnabled: this.flags.autoRollEnabled,
          rollHintRad: this.flags.rollHintRad,
          debugOutputsRequested: emitDebugOutputs,
          debugPreviewWidth: this.flags.debugPreviewWidth | 0,
          debugPreviewHeight: this.flags.debugPreviewHeight | 0,
          rollHintHysteresisDeg: this.flags.rollHintHysteresisDeg,
          trackingRoiLmRatioMin: this.flags.trackingRoiLmRatioMin,
          trackingRoiLmRatioMax: this.flags.trackingRoiLmRatioMax,
        },
        [transferBuf]
      );

      return promise;
    },

    submitVideoFrame: function (videoFrame, timestampSec) {
      this._attachPointerListeners();
      if (!videoFrame) {
        return Promise.resolve(null);
      }
      if (!this.worker || !this.modelsReady) {
        try { videoFrame.close(); } catch (_) {}
        return Promise.reject(new Error("Gaze worker not initialized"));
      }
      if (this.workerBusy) {
        try { videoFrame.close(); } catch (_) {}
        return Promise.resolve(null);
      }

      this.workerBusy = true;
      const token = ++this.frameSeq;
      const ts = Number.isFinite(timestampSec) ? timestampSec : performance.now() / 1000.0;
      const emitDebugOutputs = this._nextDebugEmit();

      const self = this;
      const promise = new Promise(function (resolve, reject) {
        self._frameWaiters.set(token, { resolve, reject });
      });

      try {
        this.worker.postMessage(
          {
            type: "frame",
            frameToken: token,
            videoFrame,
            timestamp: ts,
            focalLengthPx: this.flags.focalLengthPx,
            cameraRollDeg: this.flags.cameraRollDeg,
            autoRollEnabled: this.flags.autoRollEnabled,
            rollHintRad: this.flags.rollHintRad,
            debugOutputsRequested: emitDebugOutputs,
            debugPreviewWidth: this.flags.debugPreviewWidth | 0,
            debugPreviewHeight: this.flags.debugPreviewHeight | 0,
            rollHintHysteresisDeg: this.flags.rollHintHysteresisDeg,
            trackingRoiLmRatioMin: this.flags.trackingRoiLmRatioMin,
            trackingRoiLmRatioMax: this.flags.trackingRoiLmRatioMax,
          },
          [videoFrame]
        );
      } catch (err) {
        this.workerBusy = false;
        this._frameWaiters.delete(token);
        try { videoFrame.close(); } catch (_) {}
        return Promise.reject(err);
      }

      return promise;
    },

    startCamera: function (width, height) {
      this._attachPointerListeners();
      this.desiredWidth = width || 640;
      this.desiredHeight = height || 480;

      if (this.cameraActive) {
        return;
      }
      if (!this.modelsReady && this.modelsInitializing) {
        this._pendingStartCamera = { width: this.desiredWidth, height: this.desiredHeight };
        return;
      }
      if (!navigator.mediaDevices || !navigator.mediaDevices.getUserMedia) {
        if (window.godotGaze && window.godotGaze.on_permission) {
          window.godotGaze.on_permission(false, "NotAllowedError");
        }
        return;
      }

      this.cameraActive = true;
      const self = this;

      navigator.mediaDevices
        .getUserMedia({
          video: {
            width: self.desiredWidth,
            height: self.desiredHeight,
            facingMode: "user",
          },
        })
        .then(function (stream) {
          if (!self.cameraActive) {
            stream.getTracks().forEach(function (t) { t.stop(); });
            return;
          }
          self.stream = stream;
          if (window.godotGaze && window.godotGaze.on_permission) {
            window.godotGaze.on_permission(true, "");
          }

          const tracks = stream.getVideoTracks ? stream.getVideoTracks() : [];
          const videoTrack = tracks.length > 0 ? tracks[0] : null;
          if (typeof MediaStreamTrackProcessor !== "undefined" && videoTrack) {
            const processor = new MediaStreamTrackProcessor({ track: videoTrack });
            const reader = processor.readable.getReader();
            self._trackReader = reader;

            (async function readVideoFrames() {
              try {
                while (self.cameraActive) {
                  const res = await reader.read();
                  if (!res || res.done || !res.value) {
                    break;
                  }
                  const vf = res.value;
                  if (!self.cameraActive || !self.modelsReady || self.workerBusy) {
                    try { vf.close(); } catch (_) {}
                    continue;
                  }
                  self.submitVideoFrame(vf, performance.now() / 1000.0).catch(function () {});
                }
              } catch (_) {}
            })();
            return;
          }

          self.video = document.createElement("video");
          self.video.width = self.desiredWidth;
          self.video.height = self.desiredHeight;
          self.video.autoplay = true;
          self.video.playsInline = true;
          self.video.muted = true;
          self.video.style.display = "none";
          self.video.srcObject = stream;
          document.body.appendChild(self.video);
          self.video.play();

          self.captureCanvas = document.createElement("canvas");
          self.captureCtx = self.captureCanvas.getContext("2d", { willReadFrequently: true });

          function pumpFrame() {
            if (!self.cameraActive) return;
            if (
              self.modelsReady &&
              !self.workerBusy &&
              self.video &&
              !self.video.paused &&
              !self.video.ended &&
              self.video.videoWidth > 0 &&
              self.video.videoHeight > 0
            ) {
              const w = self.video.videoWidth;
              const h = self.video.videoHeight;
              if (self.captureCanvas.width !== w || self.captureCanvas.height !== h) {
                self.captureCanvas.width = w;
                self.captureCanvas.height = h;
              }
              self.captureCtx.drawImage(self.video, 0, 0, w, h);
              const imgData = self.captureCtx.getImageData(0, 0, w, h);
              self.submitFrame(imgData.data, w, h, performance.now() / 1000.0, {
                pixelFormat: 4,
                transfer: true,
              }).catch(function () {});
            }
            self.rafId = requestAnimationFrame(pumpFrame);
          }

          self.rafId = requestAnimationFrame(pumpFrame);
        })
        .catch(function (err) {
          self.cameraActive = false;
          if (window.godotGaze && window.godotGaze.on_permission) {
            window.godotGaze.on_permission(false, err && err.name ? String(err.name) : "");
          }
          if (window.godotGaze && window.godotGaze.on_error) {
            window.godotGaze.on_error(err && err.message ? err.message : String(err));
          }
        });
    },

    stopCamera: function () {
      this.cameraActive = false;
      this._pendingStartCamera = null;
      if (this._trackReader) {
        try { this._trackReader.cancel().catch(function () {}); } catch (_) {}
        this._trackReader = null;
      }
      if (this.rafId) {
        cancelAnimationFrame(this.rafId);
        this.rafId = 0;
      }
      if (this.stream) {
        this.stream.getTracks().forEach(function (track) { track.stop(); });
        this.stream = null;
      }
      if (this.video) {
        this.video.remove();
        this.video = null;
      }
      this.captureCanvas = null;
      this.captureCtx = null;
    },

    reset: function () {
      if (this.worker) {
        this.worker.postMessage({ type: "reset" });
      }
    },

    destroy: function () {
      this.stopCamera();
      this._detachPointerListeners();
      for (const [, waiter] of this._frameWaiters.entries()) {
        waiter.reject(new Error("GazeBridge destroyed"));
      }
      this._frameWaiters.clear();
      if (this.worker) {
        this.worker.postMessage({ type: "destroy" });
        this.worker.terminate();
        this.worker = null;
      }
      this.modelsReady = false;
      this.modelsInitializing = false;
      this.workerBusy = false;
      if (window.gazeBridge === this) {
        delete window.gazeBridge;
      }
    },
  };

  gazeBridge._attachPointerListeners();
  window.gazeBridge = gazeBridge;

  if (window.__gaze_pending_models) {
    const pendingModels = window.__gaze_pending_models;
    delete window.__gaze_pending_models;
    gazeBridge
      .initModels(
        pendingModels.yunet,
        pendingModels.landmarks,
        pendingModels.eyeState,
        pendingModels.gaze
      )
      .catch(function (err) {
        if (window.godotGaze && window.godotGaze.on_error) {
          window.godotGaze.on_error(err && err.message ? err.message : String(err));
        }
      });
  }
  if (window.__gaze_pending_camera) {
    const pendingCam = window.__gaze_pending_camera;
    delete window.__gaze_pending_camera;
    gazeBridge.startCamera(pendingCam.width, pendingCam.height);
  }
})();
