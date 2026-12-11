#include "doctest.h"
#include "../src/core/face_model_geometry.hpp"
#include "../src/core/sqpnp_solver.hpp"
#include <cmath>
#include <vector>

using namespace Gaze;

namespace {

std::vector<GodotCameraImageVector2> project_synthetic_landmarks(
    const std::vector<OpenCVFaceVector3> &obj_pts,
    const SpacedBasis<Space::OpenCVFaceModel, Space::OpenCVCamera> &rot,
    const OpenCVCameraVector3 &trans,
    double fx,
    double fy,
    double cx,
    double cy
) {
    std::vector<GodotCameraImageVector2> img_pts;
    img_pts.reserve(obj_pts.size());
    for (const auto &p_obj : obj_pts) {
        OpenCVCameraVector3 p_cam = rot.transform(p_obj) + trans;
        REQUIRE(p_cam.z > 10.0);
        img_pts.emplace_back((p_cam.x / p_cam.z) * fx + cx, (p_cam.y / p_cam.z) * fy + cy);
    }
    return img_pts;
}

SpacedBasis<Space::OpenCVFaceModel, Space::OpenCVCamera> make_rotation_xyz(double rx_rad, double ry_rad, double rz_rad) {
    const double cx = std::cos(rx_rad), sx = std::sin(rx_rad);
    const double cy = std::cos(ry_rad), sy = std::sin(ry_rad);
    const double cz = std::cos(rz_rad), sz = std::sin(rz_rad);

    // R = Rz * Ry * Rx as columns for local -> camera mapping
    SpacedBasis<Space::OpenCVFaceModel, Space::OpenCVCamera> b;
    b.x = OpenCVCameraVector3(cz * cy, sz * cy, -sy);
    b.y = OpenCVCameraVector3(cz * sy * sx - sz * cx, sz * sy * sx + cz * cx, cy * sx);
    b.z = OpenCVCameraVector3(cz * sy * cx + sz * sx, sz * sy * cx - cz * sx, cy * cx);
    return b;
}

} // namespace

TEST_CASE("SQPnPSolver: Recovers Synthetic Head Pose Rotation and Translation")
{
    const auto obj_pts = FaceModelGeometry::get_5pt_model_points();
    REQUIRE(obj_pts.size() == 5);

    const double fx = 900.0;
    const double fy = 900.0;
    const double cx = 640.0;
    const double cy = 360.0;

    struct PoseCase {
        double rx;
        double ry;
        double rz;
        OpenCVCameraVector3 trans;
    };

    const PoseCase cases[] = {
        {0.0, 0.0, 0.0, OpenCVCameraVector3(0.0, 0.0, 520.0)},
        {0.18, -0.35, 0.25, OpenCVCameraVector3(45.0, -30.0, 610.0)},
        {-0.22, 0.40, -0.45, OpenCVCameraVector3(-55.0, 25.0, 480.0)},
    };

    for (const auto &c : cases) {
        const auto gt_rot = make_rotation_xyz(c.rx, c.ry, c.rz);
        const auto img_pts = project_synthetic_landmarks(obj_pts, gt_rot, c.trans, fx, fy, cx, cy);

        SpacedBasis<Space::OpenCVFaceModel, Space::OpenCVCamera> est_rot;
        OpenCVCameraVector3 est_trans;
        double sq_err = 1e9;
        REQUIRE(SQPnPSolver::solve<Space::GodotCameraImagePixels>(
            obj_pts, img_pts, fx, fy, cx, cy, est_rot, est_trans, &sq_err
        ));

        CHECK(sq_err < 1e-4);
        CHECK(est_trans.x == doctest::Approx(c.trans.x).epsilon(0.05));
        CHECK(est_trans.y == doctest::Approx(c.trans.y).epsilon(0.05));
        CHECK(est_trans.z == doctest::Approx(c.trans.z).epsilon(0.05));
        CHECK(est_rot.z.dot(gt_rot.z) > 0.999);
        CHECK(est_rot.x.dot(gt_rot.x) > 0.999);

        OpenCVCameraVector3 est_rvec;
        OpenCVCameraVector3 est_trans_rvec;
        REQUIRE(SQPnPSolver::solve_rvec<Space::GodotCameraImagePixels>(
            obj_pts, img_pts, fx, fy, cx, cy, est_rvec, est_trans_rvec
        ));
        CHECK((est_trans_rvec - c.trans).length() < 1e-2);
    }
}

TEST_CASE("SQPnPSolver: Rejects Degenerate Inputs")
{
    const auto obj_pts = FaceModelGeometry::get_5pt_model_points();
    const auto gt_rot = make_rotation_xyz(0.0, 0.0, 0.0);
    const auto img_pts = project_synthetic_landmarks(obj_pts, gt_rot, OpenCVCameraVector3(0.0, 0.0, 500.0), 800.0, 800.0, 320.0, 240.0);

    SpacedBasis<Space::OpenCVFaceModel, Space::OpenCVCamera> rot;
    OpenCVCameraVector3 trans;

    // Fewer than 4 correspondences
    std::vector<OpenCVFaceVector3> short_obj(obj_pts.begin(), obj_pts.begin() + 3);
    std::vector<GodotCameraImageVector2> short_img(img_pts.begin(), img_pts.begin() + 3);
    CHECK_FALSE(SQPnPSolver::solve<Space::GodotCameraImagePixels>(
        short_obj, short_img, 800.0, 800.0, 320.0, 240.0, rot, trans
    ));

    // Mismatched vector sizes
    std::vector<GodotCameraImageVector2> mismatch_img(img_pts.begin(), img_pts.begin() + 4);
    CHECK_FALSE(SQPnPSolver::solve<Space::GodotCameraImagePixels>(
        obj_pts, mismatch_img, 800.0, 800.0, 320.0, 240.0, rot, trans
    ));

    // Non-positive focal length
    CHECK_FALSE(SQPnPSolver::solve<Space::GodotCameraImagePixels>(
        obj_pts, img_pts, 0.0, 800.0, 320.0, 240.0, rot, trans
    ));
}
