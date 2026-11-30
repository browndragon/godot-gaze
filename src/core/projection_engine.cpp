#include "projection_engine.hpp"
#include <cmath>

namespace Gaze
{

    double ProjectionEngine::estimate_depth_z(double eye_distance_px, double ipd_mm) const
    {
        if (eye_distance_px <= 0.0)
            return 0.0;
        return (ipd_mm * camera_focal_length_px) / eye_distance_px;
    }


    bool ProjectionEngine::project_gaze(const GodotCameraVector3 &gaze_origin_cam,
                                        const GodotCameraVector3 &raw_gaze_dir_cam,
                                        GodotDisplayVector2 &out_pixel) const
    {
        if (screen_size_mm.x <= 0.0 || screen_size_mm.y <= 0.0 ||
            screen_size_pixels.x <= 0.0 || screen_size_pixels.y <= 0.0)
        {
            out_pixel = GodotDisplayVector2::nan();
            return false;
        }

        if (raw_gaze_dir_cam.z <= 1e-6)
        {
            out_pixel = GodotDisplayVector2::nan();
            return false;
        }

        double t = (placement.offset.z - gaze_origin_cam.z) / raw_gaze_dir_cam.z;
        if (t <= 0.0)
        {
            out_pixel = GodotDisplayVector2::nan();
            return false;
        }

        double int_x = gaze_origin_cam.x + t * raw_gaze_dir_cam.x;
        double int_y = gaze_origin_cam.y + t * raw_gaze_dir_cam.y;

        double W_half = screen_size_mm.x * 0.5;
        double H_half = screen_size_mm.y * 0.5;
        double x_disp_mm = W_half - (int_x - placement.offset.x);
        double y_disp_mm = H_half - (int_y - placement.offset.y);

        double W_phys = screen_size_mm.x;
        double H_phys = screen_size_mm.y;
        double W_px = screen_size_pixels.x;
        double H_px = screen_size_pixels.y;

        double x_vp_mm = 0.0;
        double y_vp_mm = 0.0;
        double scale_x = W_px / W_phys;
        double scale_y = H_px / H_phys;

        switch (display_orientation)
        {
        case DisplayOrientation::ORIENTATION_0:
            x_vp_mm = x_disp_mm;
            y_vp_mm = y_disp_mm;
            scale_x = W_px / W_phys;
            scale_y = H_px / H_phys;
            break;

        case DisplayOrientation::ORIENTATION_90:
            x_vp_mm = H_phys - y_disp_mm;
            y_vp_mm = x_disp_mm;
            scale_x = H_px / H_phys;
            scale_y = W_px / W_phys;
            break;

        case DisplayOrientation::ORIENTATION_180:
            x_vp_mm = W_phys - x_disp_mm;
            y_vp_mm = H_phys - y_disp_mm;
            scale_x = W_px / W_phys;
            scale_y = H_px / H_phys;
            break;

        case DisplayOrientation::ORIENTATION_270:
            x_vp_mm = y_disp_mm;
            y_vp_mm = W_phys - x_disp_mm;
            scale_x = H_px / H_phys;
            scale_y = W_px / W_phys;
            break;
        }

        out_pixel.x = x_vp_mm * scale_x - window_offset_pixels.x;
        out_pixel.y = y_vp_mm * scale_y - window_offset_pixels.y;
        return true;
    }

    SpacedVector2<Space::GodotDisplayMm> ProjectionEngine::pixel_to_millimeter(const GodotDisplayVector2 &pixel) const
    {
        if (screen_size_pixels.x <= 0.0 || screen_size_pixels.y <= 0.0 ||
            screen_size_mm.x <= 0.0 || screen_size_mm.y <= 0.0)
        {
            return SpacedVector2<Space::GodotDisplayMm>(0.0, 0.0);
        }
        double scale_x = screen_size_pixels.x / screen_size_mm.x;
        double scale_y = -screen_size_pixels.y / screen_size_mm.y;
        double W_half = screen_size_pixels.x / 2.0;
        double H_half = screen_size_pixels.y / 2.0;

        return SpacedVector2<Space::GodotDisplayMm>(
            (pixel.x - W_half) / scale_x,
            -((pixel.y - H_half) / scale_y));
    }

    GodotCameraVector3 ProjectionEngine::screen_mm_to_camera_space(const SpacedVector2<Space::GodotDisplayMm> &screen_mm) const
    {
        return GodotCameraVector3(
            -screen_mm.x + placement.offset.x,
            -screen_mm.y + placement.offset.y,
            placement.offset.z);
    }

} // namespace Gaze
