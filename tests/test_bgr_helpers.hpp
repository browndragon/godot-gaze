/**
 * @file test_bgr_helpers.hpp
 * @brief Test-only BGR8 reference image transformation and preprocessing helpers.
 *
 * Production pipelines sample raw frames directly via RawFrameSampler into ORT tensors
 * without allocating full-frame BGR intermediate buffers. These helpers exist solely
 * for unit test reference comparisons and synthetic fixture perturbations.
 */
#pragma once

#include "math_defs.hpp"
#include "model_codecs.hpp"
#include "raw_frame.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Gaze
{

    inline void resize_bgr_to_rgb(const uint8_t *src, int src_w, int src_h, uint8_t *dst, int dst_w, int dst_h)
    {
        float x_ratio = ((float)(src_w - 1)) / dst_w;
        float y_ratio = ((float)(src_h - 1)) / dst_h;
        for (int i = 0; i < dst_h; i++)
        {
            for (int j = 0; j < dst_w; j++)
            {
                int x = (int)(x_ratio * j);
                int y = (int)(y_ratio * i);
                float x_diff = (x_ratio * j) - x;
                float y_diff = (y_ratio * i) - y;
                int src_idx = (y * src_w + x) * 3;

                for (int c = 0; c < 3; c++)
                {
                    float a = src[src_idx + c];
                    float b = src[src_idx + 3 + c];
                    float d = src[src_idx + src_w * 3 + c];
                    float e = src[src_idx + src_w * 3 + 3 + c];

                    float val = a * (1.0f - x_diff) * (1.0f - y_diff) +
                                b * (x_diff) * (1.0f - y_diff) +
                                d * (y_diff) * (1.0f - x_diff) +
                                e * (x_diff) * (y_diff);

                    dst[(i * dst_w + j) * 3 + (2 - c)] = (uint8_t)val;
                }
            }
        }
    }

    inline void crop_and_resize_bgr(
        const unsigned char *src, int src_w, int src_h,
        float crop_x, float crop_y, float crop_w, float crop_h,
        unsigned char *dst, int dst_w, int dst_h)
    {
        if (dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0 || crop_w <= 0.0f || crop_h <= 0.0f) return;

        float scale_x = crop_w / static_cast<float>(dst_w);
        float scale_y = crop_h / static_cast<float>(dst_h);

        for (int y = 0; y < dst_h; ++y)
        {
            float src_y = crop_y + (y + 0.5f) * scale_y - 0.5f;
            src_y = std::max(0.0f, std::min(src_y, static_cast<float>(src_h - 1)));
            int y0 = static_cast<int>(std::floor(src_y));
            int y1 = std::min(y0 + 1, src_h - 1);
            float dy = src_y - y0;

            for (int x = 0; x < dst_w; ++x)
            {
                float src_x = crop_x + (x + 0.5f) * scale_x - 0.5f;
                src_x = std::max(0.0f, std::min(src_x, static_cast<float>(src_w - 1)));
                int x0 = static_cast<int>(std::floor(src_x));
                int x1 = std::min(x0 + 1, src_w - 1);
                float dx = src_x - x0;

                for (int c = 0; c < 3; ++c)
                {
                    float corners[4] = {
                        static_cast<float>(src[(y0 * src_w + x0) * 3 + c]),
                        static_cast<float>(src[(y0 * src_w + x1) * 3 + c]),
                        static_cast<float>(src[(y1 * src_w + x0) * 3 + c]),
                        static_cast<float>(src[(y1 * src_w + x1) * 3 + c])
                    };
                    float val = (1.0f - dx) * (1.0f - dy) * corners[0] +
                                dx * (1.0f - dy) * corners[1] +
                                (1.0f - dx) * dy * corners[2] +
                                dx * dy * corners[3];
                    dst[(y * dst_w + x) * 3 + c] =
                        static_cast<unsigned char>(std::max(0.0f, std::min(255.0f, val)));
                }
            }
        }
    }

    inline void crop_and_resize_bgr_with_unroll(
        const unsigned char *src, int src_w, int src_h,
        float crop_x, float crop_y, float crop_w, float crop_h,
        double roll_angle_rad,
        unsigned char *dst, int dst_w, int dst_h)
    {
        if (dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0 || crop_w <= 0.0f || crop_h <= 0.0f) return;

        if (std::abs(roll_angle_rad) < 1e-6)
        {
            crop_and_resize_bgr(src, src_w, src_h, crop_x, crop_y, crop_w, crop_h, dst, dst_w, dst_h);
            return;
        }

        double cx = src_w * 0.5;
        double cy = src_h * 0.5;
        double cos_a = std::cos(roll_angle_rad);
        double sin_a = std::sin(roll_angle_rad);

        double scale_x = crop_w / static_cast<double>(dst_w);
        double scale_y = crop_h / static_cast<double>(dst_h);

        double step_x_u = scale_x * cos_a;
        double step_y_u = -scale_x * sin_a;

        double step_x_v = scale_y * sin_a;
        double step_y_v = scale_y * cos_a;

        double start_dx = (crop_x + 0.5 * scale_x - 0.5) - cx;
        double start_dy = (crop_y + 0.5 * scale_y - 0.5) - cy;

        double row_start_x = cx + start_dx * cos_a + start_dy * sin_a;
        double row_start_y = cy - start_dx * sin_a + start_dy * cos_a;

        for (int y = 0; y < dst_h; ++y)
        {
            double cur_src_x = row_start_x;
            double cur_src_y = row_start_y;

            for (int x = 0; x < dst_w; ++x)
            {
                float clamped_x = static_cast<float>(std::max(0.0, std::min(cur_src_x, static_cast<double>(src_w - 1))));
                float clamped_y = static_cast<float>(std::max(0.0, std::min(cur_src_y, static_cast<double>(src_h - 1))));

                int x0 = static_cast<int>(std::floor(clamped_x));
                int y0 = static_cast<int>(std::floor(clamped_y));
                int x1 = std::min(x0 + 1, src_w - 1);
                int y1 = std::min(y0 + 1, src_h - 1);
                float dx = clamped_x - static_cast<float>(x0);
                float dy = clamped_y - static_cast<float>(y0);

                int dst_idx = (y * dst_w + x) * 3;

                for (int c = 0; c < 3; ++c)
                {
                    float p00 = static_cast<float>(src[(y0 * src_w + x0) * 3 + c]);
                    float p10 = static_cast<float>(src[(y0 * src_w + x1) * 3 + c]);
                    float p01 = static_cast<float>(src[(y1 * src_w + x0) * 3 + c]);
                    float p11 = static_cast<float>(src[(y1 * src_w + x1) * 3 + c]);

                    float val = (1.0f - dx) * (1.0f - dy) * p00 +
                                dx * (1.0f - dy) * p10 +
                                (1.0f - dx) * dy * p01 +
                                dx * dy * p11;
                    dst[dst_idx + c] = static_cast<unsigned char>(std::max(0.0f, std::min(255.0f, val)));
                }

                cur_src_x += step_x_u;
                cur_src_y += step_y_u;
            }

            row_start_x += step_x_v;
            row_start_y += step_y_v;
        }
    }

    inline void rotate_image(const unsigned char *src, int w, int h, unsigned char *dst, float angle_rad)
    {
        float cos_a = std::cos(angle_rad);
        float sin_a = std::sin(angle_rad);
        float cx = w / 2.0f;
        float cy = h / 2.0f;

        for (int y = 0; y < h; ++y)
        {
            float dy = y - cy;
            for (int x = 0; x < w; ++x)
            {
                float dx = x - cx;
                float src_x = cx + dx * cos_a + dy * sin_a;
                float src_y = cy - dx * sin_a + dy * cos_a;

                int dst_idx = (y * w + x) * 3;

                src_x = std::max(0.0f, std::min(static_cast<float>(w - 1.001f), src_x));
                src_y = std::max(0.0f, std::min(static_cast<float>(h - 1.001f), src_y));

                int x0 = static_cast<int>(std::floor(src_x));
                int y0 = static_cast<int>(std::floor(src_y));
                int x1 = std::min(w - 1, x0 + 1);
                int y1 = std::min(h - 1, y0 + 1);
                float tx = src_x - x0;
                float ty = src_y - y0;

                for (int c = 0; c < 3; ++c)
                {
                    float p00 = src[(y0 * w + x0) * 3 + c];
                    float p10 = src[(y0 * w + x1) * 3 + c];
                    float p01 = src[(y1 * w + x0) * 3 + c];
                    float p11 = src[(y1 * w + x1) * 3 + c];

                    float val = (1.0f - tx) * (1.0f - ty) * p00 +
                                tx * (1.0f - ty) * p10 +
                                (1.0f - tx) * ty * p01 +
                                tx * ty * p11;
                    dst[dst_idx + c] = static_cast<unsigned char>(std::max(0.0f, std::min(255.0f, val)));
                }
            }
        }
    }

    inline void rotate_image_orthogonal_bgr(
        const unsigned char *src, int w, int h,
        std::vector<uint8_t> &dst, int rot_deg_cw,
        int &out_w, int &out_h)
    {
        int norm = normalize_orthogonal_roll_deg(static_cast<double>(rot_deg_cw));
        if (norm == 0 || !src || w <= 0 || h <= 0)
        {
            out_w = w;
            out_h = h;
            if (src && w > 0 && h > 0)
            {
                dst.assign(src, src + static_cast<size_t>(w) * h * 3);
            }
            else
            {
                dst.clear();
            }
            return;
        }
        if (norm == 180)
        {
            out_w = w;
            out_h = h;
            dst.resize(static_cast<size_t>(out_w) * out_h * 3);
            for (int y = 0; y < h; ++y)
            {
                int dy = h - 1 - y;
                for (int x = 0; x < w; ++x)
                {
                    int dx = w - 1 - x;
                    size_t s_idx = (static_cast<size_t>(y) * w + x) * 3;
                    size_t d_idx = (static_cast<size_t>(dy) * out_w + dx) * 3;
                    dst[d_idx + 0] = src[s_idx + 0];
                    dst[d_idx + 1] = src[s_idx + 1];
                    dst[d_idx + 2] = src[s_idx + 2];
                }
            }
        }
        else if (norm == 90)
        {
            out_w = h;
            out_h = w;
            dst.resize(static_cast<size_t>(out_w) * out_h * 3);
            for (int y = 0; y < h; ++y)
            {
                int dx = h - 1 - y;
                for (int x = 0; x < w; ++x)
                {
                    int dy = x;
                    size_t s_idx = (static_cast<size_t>(y) * w + x) * 3;
                    size_t d_idx = (static_cast<size_t>(dy) * out_w + dx) * 3;
                    dst[d_idx + 0] = src[s_idx + 0];
                    dst[d_idx + 1] = src[s_idx + 1];
                    dst[d_idx + 2] = src[s_idx + 2];
                }
            }
        }
        else
        {
            out_w = h;
            out_h = w;
            dst.resize(static_cast<size_t>(out_w) * out_h * 3);
            for (int y = 0; y < h; ++y)
            {
                int dx = y;
                for (int x = 0; x < w; ++x)
                {
                    int dy = w - 1 - x;
                    size_t s_idx = (static_cast<size_t>(y) * w + x) * 3;
                    size_t d_idx = (static_cast<size_t>(dy) * out_w + dx) * 3;
                    dst[d_idx + 0] = src[s_idx + 0];
                    dst[d_idx + 1] = src[s_idx + 1];
                    dst[d_idx + 2] = src[s_idx + 2];
                }
            }
        }
    }

} // namespace Gaze
