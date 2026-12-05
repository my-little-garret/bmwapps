// SPDX-License-Identifier: GPL-3.0-or-later
/* Heading-up for the central display's CarPlay map (map_receiver.cpp).
 *
 * The phone's cluster map comes north-up (Kakao Navi while it guides). mgu-render's op 19 only fits a
 * video frame into a rect, it cannot turn one, so the receiver turns the picture itself: the disc in
 * the middle of the w x h NV12 picture, turned by -heading about the picture's centre, as an s x s
 * I420 frame (bilinear; outside the disc the background colour, its edge blended over one pixel).
 * What lies ahead of the car is then up. The disc is the largest part of a wide picture that stays
 * whole at every angle; its labels turn with it.
 *
 *   mapturn::disc(y, uv, pitch, w, h, heading_deg, s, dst, bg)    s even, s <= min(w, h)
 */
#ifndef MAP_TURN_H
#define MAP_TURN_H

#include <stddef.h>
#include <stdint.h>
#include <cmath>

namespace mapturn {

struct Yuv { uint8_t y, u, v; };

namespace detail {
// One plane: an n x n disc of radius n/2 out of a cw x ch plane (step bytes from one sample to the
// next: 1 for Y, 2 for NV12's interleaved U or V), centre (cx, cy) in that plane's pixels.
inline void plane(const uint8_t *src, size_t pitch, int step, int cw, int ch, double cx, double cy,
                  double c, double s, int n, uint8_t *dst, uint8_t bg)
{
    const double r = n / 2.0, inner = (r - 1) * (r - 1), outer = r * r;
    const int maxx = cw - 2, maxy = ch - 2;
    for (int oy = 0; oy < n; oy++) {
        const double dy = oy + 0.5 - r;
        uint8_t *out = dst + (size_t)oy * n;
        for (int ox = 0; ox < n; ox++) {
            const double dx = ox + 0.5 - r, d2 = dx * dx + dy * dy;
            if (d2 >= outer) { out[ox] = bg; continue; }
            // the picture's point under this one: (dx, dy) turned by +heading (screen y down)
            double sx = cx + dx * c - dy * s - 0.5, sy = cy + dx * s + dy * c - 0.5;
            if (sx < 0) sx = 0;
            if (sy < 0) sy = 0;
            int ix = (int)sx, iy = (int)sy;
            if (ix > maxx) ix = maxx;
            if (iy > maxy) iy = maxy;
            int fx = (int)((sx - ix) * 256), fy = (int)((sy - iy) * 256);
            if (fx > 256) fx = 256;
            if (fy > 256) fy = 256;
            const uint8_t *p = src + (size_t)iy * pitch + (size_t)ix * step;
            const int top = p[0] * (256 - fx) + p[step] * fx, bot = p[pitch] * (256 - fx) + p[pitch + step] * fx;
            int v = (top * (256 - fy) + bot * fy + 32768) >> 16;
            if (d2 > inner) {
                // the edge's last pixel: covered by the disc as far as it reaches into it
                const int a = (int)((r - std::sqrt(d2)) * 256);
                v = (v * a + bg * (256 - a) + 128) >> 8;
            }
            out[ox] = (uint8_t)v;
        }
    }
}
}  // namespace detail

/* Returns false (dst untouched) for a size it cannot do. */
inline bool disc(const uint8_t *y, const uint8_t *uv, size_t pitch, uint32_t w, uint32_t h, double heading_deg,
                 uint32_t s, uint8_t *dst, Yuv bg)
{
    if (!y || !uv || !dst || s < 4 || s % 2 || s > w || s > h || w % 2 || h % 2 || !std::isfinite(heading_deg)) return false;
    const double a = heading_deg * 3.14159265358979323846 / 180.0, c = std::cos(a), sn = std::sin(a);
    uint8_t *dy = dst, *du = dst + (size_t)s * s, *dv = du + (size_t)s * s / 4;
    detail::plane(y, pitch, 1, (int)w, (int)h, w / 2.0, h / 2.0, c, sn, (int)s, dy, bg.y);
    detail::plane(uv, pitch, 2, (int)w / 2, (int)h / 2, w / 4.0, h / 4.0, c, sn, (int)s / 2, du, bg.u);
    detail::plane(uv + 1, pitch, 2, (int)w / 2, (int)h / 2, w / 4.0, h / 4.0, c, sn, (int)s / 2, dv, bg.v);
    return true;
}

/* The shortest turn from a to b, degrees in (-180, 180]. */
inline double delta(double a, double b)
{
    double d = std::fmod(b - a, 360.0);
    if (d <= -180) d += 360;
    if (d > 180) d -= 360;
    return d;
}

}  // namespace mapturn

#endif
