/**
 * @file gaze_device_profile.hpp
 * @brief Serializable Godot Resource holding physical display geometry, camera offset, roll, and intrinsics
 */
#pragma once

#include <godot_cpp/classes/resource.hpp>
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/vector2i.hpp>
#include <godot_cpp/variant/vector3.hpp>
#include <godot_cpp/classes/ref.hpp>

namespace godot {

/**
 * @class GazeDeviceProfile
 * @brief Serializable Godot Resource describing display geometry in Godot Window Pixels (win_px) and millimeters,
 *        plus physical camera mounting offset, roll, and horizontal FOV.
 */
class GazeDeviceProfile : public Resource {
    GDCLASS(GazeDeviceProfile, Resource);

private:
    Vector2 pixel_pitch_mm = Vector2(0.25, 0.25);
    Vector2i logical_size_px = Vector2i(1920, 1080);
    Vector3 camera_offset_mm = Vector3(0.0, 0.0, 0.0);
    double camera_roll_deg = 0.0;
    double camera_hfov_deg = 65.0;

protected:
    static void _bind_methods();

public:
    GazeDeviceProfile() = default;
    virtual ~GazeDeviceProfile() = default;

    /** @brief Returns physical pixel pitch in millimeters per Godot Window Pixel (mm / win_px). */
    Vector2 get_pixel_pitch_mm() const { return pixel_pitch_mm; }
    /** @brief Sets physical pixel pitch in millimeters per Godot Window Pixel (mm / win_px). */
    void set_pixel_pitch_mm(Vector2 p_pitch);

    /** @brief Returns display resolution in Godot Window Pixels (win_px). */
    Vector2i get_logical_size_px() const { return logical_size_px; }
    /** @brief Sets display resolution in Godot Window Pixels (win_px). */
    void set_logical_size_px(Vector2i p_size);

    /** @brief Returns physical offset from screen center to camera optical center in millimeters. */
    Vector3 get_camera_offset_mm() const { return camera_offset_mm; }
    /** @brief Sets physical offset from screen center to camera optical center in millimeters. */
    void set_camera_offset_mm(Vector3 p_offset);

    /** @brief Returns fixed camera sensor mounting roll in degrees. */
    double get_camera_roll_deg() const { return camera_roll_deg; }
    /** @brief Sets fixed camera sensor mounting roll in degrees. */
    void set_camera_roll_deg(double p_roll);

    /** @brief Returns camera horizontal field of view in degrees. */
    double get_camera_hfov_deg() const { return camera_hfov_deg; }
    /** @brief Sets camera horizontal field of view in degrees. */
    void set_camera_hfov_deg(double p_hfov);

    /** @brief Returns physical display panel size in millimeters (logical_size_px * pixel_pitch_mm). */
    Vector2 get_physical_size_mm() const;
    /** @brief Updates pixel_pitch_mm from known physical display panel dimensions in millimeters. */
    void set_physical_size_mm(Vector2 p_size);

    /** @brief Returns effective dots per win_px inch (25.4 / pixel_pitch_mm). */
    Vector2 get_dpi() const;
    double get_focal_length_px(double frame_width_px) const;

    /** @brief Projects a 3D camera-space ray (mm) onto desktop Godot Window Pixels (win_px). */
    Vector2 project_gaze_screen_px(const Vector3 &p_origin_cam_mm, const Vector3 &p_direction_cam) const;
    /** @brief Unprojects a desktop Godot Window Pixel (win_px) coordinate back to the display plane in camera space (mm). */
    Vector3 unproject_px_to_cam_mm(const Vector2 &p_screen_px) const;

    /** @brief Calibrates pixel pitch using a reference physical card width measured in win_px. */
    void calibrate_from_card_width(double card_width_lpix, double card_width_mm = 85.603);

    /** @brief Constructs a default profile from the active GazeDisplayServer screen metrics in win_px and mm. */
    static Ref<GazeDeviceProfile> create_system_guess();

    static double get_focal_length_under_scaling_static(double f_original, double original_dim, double new_dim);
    static double get_card_width_px_static(double fov_degrees, double card_distance_mm, double frame_width, double card_width_mm = 85.603);
    static double diagonal_to_horizontal_fov_static(double diagonal_fov_degrees, double width, double height);
};

} // namespace godot
