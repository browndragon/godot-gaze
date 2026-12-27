#pragma once

#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/classes/texture2d.hpp>
#include <godot_cpp/classes/image_texture.hpp>
#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/variant/rid.hpp>
#include <godot_cpp/templates/rid_owner.hpp>
#include "camera_interface.hpp"
#include "../core/camera_permission.hpp"
#include "../core/math_defs.hpp"
#include <memory>
#include <unordered_map>
#include <vector>

namespace godot {

/**
 * @class VisionServer
 * @brief Singleton server coordinating all platform camera configurations and image capture operations.
 *
 * VisionServer manages hardware camera feeds (Godot CameraFeed, WMF, or Web) using an RID-based resource model.
 * It provides double-buffered frame texture cache queries to GDScript client nodes.
 *
 * NOTE: The implementation of VisionServer is split across three layers:
 * - src/godot/vision_server.cpp : Handles generic ClassDB binding, lifecycle, and RID registration.
 * - src/godot/vision_server_native.cpp : Implements native camera capture and frame grabbing.
 * - src/web/vision_server_web.cpp   : Implements Web HTML5 JS/Emscripten canvas capture callbacks.
 */
class VisionServer : public Object {
    GDCLASS(VisionServer, Object);

private:
    static VisionServer *singleton;

protected:
    static void _bind_methods();

    void on_debug_outputs_requested_changed(bool p_requested);

    struct CameraData {
        int device_id = 0;
        int width = 640;
        int height = 480;
        double focal_length = -1.0;
        double camera_fov = Gaze::DEFAULT_CAMERA_FOV_DEGREES;
        std::unique_ptr<Gaze::CameraInterface> camera;
        Ref<ImageTexture> current_texture;
        Ref<Image> current_image;
        bool is_active = false;
        bool debug_outputs_requested = false;
        int debug_outputs_refcount = 0;
    };

    RID_PtrOwner<CameraData, true> camera_owner;
    std::vector<RID> allocated_cameras;
    Gaze::CameraPermissionStateMachine permission_sm;

    Vector3 raw_acceleration = Vector3(0.0, -9.81, 0.0);
    Vector3 gravity_vector = Vector3(0.0, -1.0, 0.0);

public:
    VisionServer();
    virtual ~VisionServer();

    /**
     * @brief Get the VisionServer global singleton instance.
     */
    static VisionServer *get_singleton();

    /**
     * @brief Retrieve the raw acceleration vector measured by hardware sensors (in m/s^2).
     */
    virtual Vector3 get_raw_acceleration() const { return raw_acceleration; }

    /**
     * @brief Retrieve the normalized unit gravity vector in camera space.
     */
    virtual Vector3 get_gravity_vector() const { return gravity_vector; }

    /**
     * @brief Create a new camera resource and return its unique RID.
     */
    virtual RID camera_create();

    /**
     * @brief Set the hardware device ID index to capture from.
     */
    virtual void camera_set_device_id(RID p_camera, int p_device_id);
    virtual int camera_get_device_id(RID p_camera);

    /**
     * @brief Set target camera capture resolution.
     */
    virtual void camera_set_resolution(RID p_camera, int p_width, int p_height);

    /**
     * @brief Set camera lens focal length parameter.
     */
    virtual void camera_set_focal_length(RID p_camera, double p_focal_length);

    /**
     * @brief Get the camera lens focal length parameter.
     */
    virtual double camera_get_focal_length(RID p_camera);

    /**
     * @brief Set camera lens fov parameter.
     */
    virtual void camera_set_fov(RID p_camera, double p_fov);

    /**
     * @brief Get the camera lens fov parameter.
     */
    virtual double camera_get_fov(RID p_camera);

    /**
     * @brief Start frame capture on the camera.
     * @return True if started successfully, false otherwise.
     */
    virtual bool camera_start(RID p_camera);
    virtual bool camera_is_active(RID p_camera);

    /**
     * @brief Stop frame capture and release hardware resources.
     */
    virtual void camera_stop(RID p_camera);

    /**
     * @brief Retrieve the latest captured frame texture for Godot rendering.
     */
    virtual Ref<Texture2D> get_camera_current_texture(RID p_camera);

    /**
     * @brief Retrieve the latest captured CPU image resource.
     */
    virtual Ref<Image> camera_get_current_image(RID p_camera);

    virtual void camera_set_debug_outputs_requested(RID p_camera, bool p_requested);
    virtual bool camera_is_debug_outputs_requested(RID p_camera);

    /**
     * @brief Free the camera resource.
     */
    virtual void camera_free(RID p_camera);

    /**
     * @brief Retrieve a move-only zero-copy lease over the latest raw camera frame.
     * @param p_camera The camera RID.
     * @param r_lease Lease structure to populate.
     * @return True if a new frame was grabbed successfully, false otherwise.
     */
    virtual bool grab_camera_frame_lease(RID p_camera, Gaze::RawFrameLease &r_lease);

    /**
     * @brief Update the main-thread debug preview image/texture from worker-sampled RGB8 bytes.
     */
    virtual void update_preview_rgb(RID p_camera, const uint8_t *p_rgb, int p_width, int p_height);

    /**
     * @brief Return the current camera permission status as a Gaze::CameraPermissionStatus integer.
     */
    virtual int get_camera_permission_status() const;

    /**
     * @brief Apply an asynchronous Web getUserMedia permission callback result.
     */
    virtual void apply_web_permission_result(bool p_granted, const char *p_error_name = nullptr);
};

/**
 * @class MockVisionServer
 * @brief Subclass of VisionServer enabling manual frame injection for unit testing and virtualization.
 *
 * MockVisionServer overrides camera capture logic to return manually injected textures rather than reading from a physical webcam.
 */
class MockVisionServer : public VisionServer {
    GDCLASS(MockVisionServer, VisionServer);

private:
    struct MockCameraState {
        PackedByteArray frame_bytes;
        int width = 0;
        int height = 0;
        Gaze::PixelFormat format = Gaze::PixelFormat::UNKNOWN;
        double timestamp = 0.0;
    };

    std::unordered_map<uint64_t, MockCameraState> mock_states;
    bool has_simulated_permission_override = false;

protected:
    static void _bind_methods();

public:
    MockVisionServer() = default;
    virtual ~MockVisionServer() = default;

    virtual RID camera_create() override;
    virtual bool camera_start(RID p_camera) override;
    virtual void camera_stop(RID p_camera) override;
    virtual void camera_free(RID p_camera) override;
    virtual Ref<Texture2D> get_camera_current_texture(RID p_camera) override;
    virtual Ref<Image> camera_get_current_image(RID p_camera) override;
    virtual bool grab_camera_frame_lease(RID p_camera, Gaze::RawFrameLease &r_lease) override;
    virtual void update_preview_rgb(RID p_camera, const uint8_t *p_rgb, int p_width, int p_height) override {}

    /**
     * @brief Set simulated acceleration in test scenarios, deriving unit gravity vector.
     */
    virtual void set_simulated_acceleration(const Vector3 &p_accel) {
        raw_acceleration = p_accel;
        if (p_accel.length_squared() > 1e-6) {
            gravity_vector = p_accel.normalized();
        } else {
            gravity_vector = Vector3(0.0, -1.0, 0.0);
        }
    }

    /**
     * @brief Manually inject a frame texture into the mock camera.
     * @param p_camera The mock camera RID.
     * @param p_texture The frame texture to inject.
     */
    void inject_texture(RID p_camera, const Ref<Texture2D> &p_texture);

    /**
     * @brief Override camera permission status for testing (blocks camera_start on DENIED/RESTRICTED/TIMED_OUT).
     */
    void set_simulated_permission_status(int p_status);

    /**
     * @brief Clear any simulated camera permission override and reset status to UNKNOWN.
     */
    void clear_simulated_permission_status();
};

} // namespace godot
