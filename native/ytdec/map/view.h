// SPDX-License-Identifier: GPL-3.0-or-later
/* The split screen's map, heading-up and filling its half (map_receiver.cpp, 0.1.13).
 *
 * The frame is as large as the half the app shows it in (W x H, the app's map-view line), so the
 * renderer's fit fills the half. Each of its pixels comes from the phone's picture turned by -heading
 * about a point of it (the car's mark, else the middle) put at an anchor of the frame (low on it, so
 * that what lies ahead fills the screen, or the middle), magnified by zoom. Where the picture does not
 * reach, the map's own colour, the picture's edge fading into it over 8 px. The labels (labels.h) are
 * erased from that picture and drawn again over it upright, each at where its centre turns to, a little
 * larger (lzoom) and only where it does not cover one drawn before (the panels first, then the larger:
 * as a map leaves out what does not fit).
 *
 *   mapview::render(bg, orig, pitch, w, h, scene, pose, W, H, i420)
 *     bg:   the picture with its labels erased (NV12), orig: the picture as sent (their pixels)
 *     pose: heading (degrees clockwise from north), source point (cx, cy), anchor (ax, ay), zoom, lzoom
 */
#ifndef MAP_VIEW_H
#define MAP_VIEW_H

#include "labels.h"

#include <stddef.h>
#include <stdint.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace mapview {

struct Pose {
    double deg = 0;
    double cx = 0, cy = 0;     // the picture's point (pixels) put at the anchor
    double ax = 0, ay = 0;     // the anchor in the frame (pixels)
    double zoom = 1;           // frame pixels per picture pixel
    double lzoom = 1;          // the labels' size, frame pixels per picture pixel
};

struct Rect { double x0, y0, x1, y1; };

namespace detail {
constexpr double kPi = 3.14159265358979323846;

// bilinear at continuous index (fx, fy) of a cw x ch plane (step: 1 for Y, 2 for NV12's U or V), clamped
inline int sample(const uint8_t *p, size_t pitch, int step, int cw, int ch, double fx, double fy)
{
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    if (fx > cw - 1.001) fx = cw - 1.001;
    if (fy > ch - 1.001) fy = ch - 1.001;
    const int ix = (int)fx, iy = (int)fy, ax = (int)((fx - ix) * 256), ay = (int)((fy - iy) * 256);
    const uint8_t *q = p + (size_t)iy * pitch + (size_t)ix * step;
    const int top = q[0] * (256 - ax) + q[step] * ax, bot = q[pitch] * (256 - ax) + q[pitch + step] * ax;
    return (top * (256 - ay) + bot * ay + 32768) >> 16;
}

// one plane of the turned picture: n x m samples, each sub frame pixels across (1 luma, 2 chroma)
inline void plane(const uint8_t *src, size_t pitch, int step, int w, int h, int sub, const Pose &p, double c, double s,
                  int n, int m, uint8_t *dst, uint8_t fill)
{
    const int cw = w / sub, ch = h / sub;
    const double k = 1.0 / p.zoom, fade = 8.0 / p.zoom;   // the edge's fade, in picture pixels
    // the picture's luma position of frame point (X, Y): C + R (X - A, Y - A) / zoom, R turning by +heading
    for (int oy = 0; oy < m; oy++) {
        const double Y = (oy + 0.5) * sub - p.ay;
        double X = 0.5 * sub - p.ax;
        double sx = p.cx + (X * c - Y * s) * k, sy = p.cy + (X * s + Y * c) * k;
        const double ix = c * k * sub, iy = s * k * sub;
        uint8_t *out = dst + (size_t)oy * n;
        for (int ox = 0; ox < n; ox++, sx += ix, sy += iy) {
            const double e = std::min(std::min(sx, sy), std::min(w - sx, h - sy));
            if (e <= 0) { out[ox] = fill; continue; }
            int v = sample(src, pitch, step, cw, ch, sx / sub - 0.5, sy / sub - 0.5);
            if (e < fade) {
                const int a = (int)(e / fade * 256);
                v = (v * a + fill * (256 - a) + 128) >> 8;
            }
            out[ox] = (uint8_t)v;
        }
    }
}

inline bool overlaps(const Rect &a, const std::vector<Rect> &placed)
{
    for (const auto &b : placed)
        if (a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1) return true;
    return false;
}
}  // namespace detail

/* The share of a W x H frame the w x h picture covers at this pose (a 24 x 18 grid of points). */
inline double coverage(const Pose &p, int w, int h, int W, int H)
{
    const double a = p.deg * detail::kPi / 180.0, c = std::cos(a), s = std::sin(a);
    int in = 0;
    for (int j = 0; j < 18; j++)
        for (int i = 0; i < 24; i++) {
            const double X = (i + 0.5) * W / 24 - p.ax, Y = (j + 0.5) * H / 18 - p.ay;
            const double sx = p.cx + (X * c - Y * s) / p.zoom, sy = p.cy + (X * s + Y * c) / p.zoom;
            in += sx >= 0 && sy >= 0 && sx <= w && sy <= h;
        }
    return in / (24.0 * 18.0);
}

/* The least zoom from lo up to hi (steps of 2 %) at which the picture covers at least share of the frame; hi
 * when none does. */
inline double fit_zoom(Pose p, int w, int h, int W, int H, double lo, double hi, double share)
{
    for (double z = lo; z < hi; z *= 1.02) {
        p.zoom = z;
        if (coverage(p, w, h, W, H) >= share) return z;
    }
    return hi;
}

/* The frame (W x H I420, W and H even). placed: the labels' frame rectangles drawn (for the caller's count). */
inline bool render(const uint8_t *bg, const uint8_t *orig, size_t pitch, int w, int h, const maplabel::Scene &scene,
                   const Pose &p, int W, int H, uint8_t *dst, std::vector<Rect> *placed = nullptr)
{
    if (!bg || !orig || !dst || w < 4 || h < 4 || (w & 1) || (h & 1) || W < 4 || H < 4 || (W & 1) || (H & 1) ||
        !std::isfinite(p.deg) || !(p.zoom > 0.05) || !(p.lzoom > 0.05))
        return false;
    const double a = p.deg * detail::kPi / 180.0, c = std::cos(a), s = std::sin(a);
    const uint8_t *buv = bg + (size_t)pitch * h, *ouv = orig + (size_t)pitch * h;
    uint8_t *dy = dst, *du = dst + (size_t)W * H, *dv = du + (size_t)W * H / 4;
    detail::plane(bg, pitch, 1, w, h, 1, p, c, s, W, H, dy, scene.fy);
    detail::plane(buv, pitch, 2, w, h, 2, p, c, s, W / 2, H / 2, du, scene.fu);
    detail::plane(buv + 1, pitch, 2, w, h, 2, p, c, s, W / 2, H / 2, dv, scene.fv);
    std::vector<Rect> mine;
    std::vector<Rect> &done = placed ? *placed : mine;
    done.clear();
    const double z = p.lzoom;
    for (const auto &l : scene.labels) {
        // where its centre turns to: A + zoom R^-1 (c - C)
        const double u = l.cx - p.cx, v = l.cy - p.cy;
        const double fx = p.ax + (u * c + v * s) * p.zoom, fy = p.ay + (-u * s + v * c) * p.zoom;
        if (fx < 0 || fy < 0 || fx >= W || fy >= H) continue;
        const double hw = l.w() * z / 2, hh = l.h() * z / 2;
        const Rect r = {fx - hw, fy - hh, fx + hw, fy + hh};
        if (detail::overlaps({r.x0 - 3, r.y0 - 3, r.x1 + 3, r.y1 + 3}, done)) continue;
        done.push_back(r);
        const int lw = l.w(), lh = l.h();
        const auto alpha = [&](double lx, double ly) {   // the label's alpha at its own continuous index
            if (lx < -0.5 || ly < -0.5 || lx > lw - 0.5 || ly > lh - 0.5) return 0;
            return detail::sample(l.alpha.data(), (size_t)lw, 1, lw, lh, lx, ly);
        };
        // luma
        const int x0 = std::max(0, (int)std::floor(r.x0)), x1 = std::min(W, (int)std::ceil(r.x1));
        const int y0 = std::max(0, (int)std::floor(r.y0)), y1 = std::min(H, (int)std::ceil(r.y1));
        for (int oy = y0; oy < y1; oy++) {
            const double sy = l.cy + (oy + 0.5 - fy) / z;
            for (int ox = x0; ox < x1; ox++) {
                const double sx = l.cx + (ox + 0.5 - fx) / z;
                const int al = alpha(sx - l.x0 - 0.5, sy - l.y0 - 0.5);
                if (!al) continue;
                const int src = detail::sample(orig, pitch, 1, w, h, sx - 0.5, sy - 0.5);
                uint8_t &o = dy[(size_t)oy * W + ox];
                o = (uint8_t)((src * al + o * (255 - al) + 127) / 255);
            }
        }
        // chroma
        for (int oy = y0 / 2; oy < (y1 + 1) / 2 && oy < H / 2; oy++) {
            const double sy = l.cy + (oy * 2 + 1 - fy) / z;
            for (int ox = x0 / 2; ox < (x1 + 1) / 2 && ox < W / 2; ox++) {
                const double sx = l.cx + (ox * 2 + 1 - fx) / z;
                const int al = alpha(sx - l.x0 - 0.5, sy - l.y0 - 0.5);
                if (!al) continue;
                const double cx = sx / 2 - 0.5, cy = sy / 2 - 0.5;
                const int su = detail::sample(ouv, pitch, 2, w / 2, h / 2, cx, cy), sv = detail::sample(ouv + 1, pitch, 2, w / 2, h / 2, cx, cy);
                uint8_t &ou = du[(size_t)oy * (W / 2) + ox], &ov = dv[(size_t)oy * (W / 2) + ox];
                ou = (uint8_t)((su * al + ou * (255 - al) + 127) / 255);
                ov = (uint8_t)((sv * al + ov * (255 - al) + 127) / 255);
            }
        }
    }
    return true;
}

}  // namespace mapview

#endif
