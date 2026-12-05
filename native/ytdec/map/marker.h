// SPDX-License-Identifier: GPL-3.0-or-later
/* Where the car is on the phone's cluster map (map_receiver.cpp, heading-up).
 *
 * While it guides, Kakao Navi's cluster map is the whole route, north-up, and the car's mark moves across
 * it. Turned about the picture's middle, the car would sit anywhere on the screen; turned about the car,
 * with the car low on the screen, what lies ahead fills it. The mark is a blue dot in a white ring (over a
 * pale blue halo): find() looks, around each blue pixel, for a ring at least 5/6 white at some radius
 * (4 to 12 px; a pixel either side of the radius counts), blue within it and not white just outside it.
 * The route, a river or the start pin are blue too but have no whole white ring. The best ring wins.
 *
 * Track keeps the place steady: a mark far from the last one is taken only when two pictures in a row
 * agree; it is forgotten 8 s after it was last seen (the receiver then turns about the middle).
 *
 *   double x, y, r;  if (mapmarker::find(y, uv, pitch, w, h, &x, &y, &r)) ...
 *   mapmarker::Track t;  t.see(found, x, y, seconds);  t.have(seconds)
 */
#ifndef MAP_MARKER_H
#define MAP_MARKER_H

#include <stddef.h>
#include <stdint.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace mapmarker {

namespace detail {
inline bool blue(const uint8_t *uv, size_t pitch, int cx, int cy)
{
    const uint8_t *c = uv + (size_t)cy * pitch + (size_t)cx * 2;
    return (int)c[0] - 128 >= 20 && (int)c[1] - 128 <= 4;
}
inline bool white(const uint8_t *y, const uint8_t *uv, size_t pitch, int w, int h, int x, int yy)
{
    if (x < 0 || yy < 0 || x >= w || yy >= h) return false;
    if (y[(size_t)yy * pitch + x] < 178) return false;
    const uint8_t *c = uv + (size_t)(yy / 2) * pitch + (size_t)(x & ~1);
    return std::abs((int)c[0] - 128) + std::abs((int)c[1] - 128) < 44;
}
constexpr int kRays = 24;
struct Rays {
    double c[kRays], s[kRays];
    Rays()
    {
        for (int i = 0; i < kRays; i++) {
            c[i] = std::cos(i * 2 * 3.14159265358979323846 / kRays);
            s[i] = std::sin(i * 2 * 3.14159265358979323846 / kRays);
        }
    }
};
inline const Rays &rays()
{
    static const Rays r;
    return r;
}
}  // namespace detail

/* The mark's centre in a w x h NV12 picture (and its ring's outer radius), or false. */
inline bool find(const uint8_t *y, const uint8_t *uv, size_t pitch, int w, int h, double *mx, double *my, double *radius = nullptr)
{
    if (!y || !uv || w < 40 || h < 40) return false;
    const auto &R = detail::rays();
    double best = 0;
    int bx = 0, by = 0, br = 0;
    for (int cy = 6; cy < h / 2 - 6; cy++)
        for (int cx = 6; cx < w / 2 - 6; cx++) {
            if (!detail::blue(uv, pitch, cx, cy)) continue;
            const int x = cx * 2 + 1, yy = cy * 2 + 1;
            for (int r = 4; r <= 12; r++) {
                if (x - r - 4 < 0 || yy - r - 4 < 0 || x + r + 4 >= w || yy + r + 4 >= h) break;
                // a quick look first: every third ray
                int quick = 0;
                for (int i = 0; i < detail::kRays; i += 3) {
                    bool on = false;
                    for (int d = -1; d <= 1 && !on; d++)
                        on = detail::white(y, uv, pitch, w, h, (int)std::lround(x + (r + d) * R.c[i]), (int)std::lround(yy + (r + d) * R.s[i]));
                    quick += on;
                }
                if (quick < 6) continue;
                int ring = 0, outside = 0;
                for (int i = 0; i < detail::kRays; i++) {
                    bool on = false;
                    for (int d = -1; d <= 1 && !on; d++)
                        on = detail::white(y, uv, pitch, w, h, (int)std::lround(x + (r + d) * R.c[i]), (int)std::lround(yy + (r + d) * R.s[i]));
                    ring += on;
                    outside += detail::white(y, uv, pitch, w, h, (int)std::lround(x + (r + 3) * R.c[i]), (int)std::lround(yy + (r + 3) * R.s[i]));
                }
                if (ring * 6 < detail::kRays * 5 || outside * 2 > detail::kRays) continue;
                // blue within: the centre and 8 points halfway out
                int inner = detail::blue(uv, pitch, cx, cy);
                const double ri = std::max(1.5, (r - 2) * 0.5);
                for (int i = 0; i < detail::kRays; i += 3)
                    inner += detail::blue(uv, pitch, (int)std::lround(x + ri * R.c[i]) / 2, (int)std::lround(yy + ri * R.s[i]) / 2);
                if (inner < 7) continue;
                const double score = ring + inner * 0.25 - outside * 0.5;
                if (score > best) { best = score; bx = x; by = yy; br = r; }
            }
        }
    if (best <= 0) return false;
    // the centre refined: the middle of the ring's white along the four axes
    const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    double reach[4] = {0, 0, 0, 0};
    for (int d = 0; d < 4; d++) {
        int first = -1, last = -1;
        for (int t = 1; t <= br + 3; t++)
            if (detail::white(y, uv, pitch, w, h, bx + dirs[d][0] * t, by + dirs[d][1] * t)) { if (first < 0) first = t; last = t; }
        reach[d] = first < 0 ? br : (first + last) / 2.0;
    }
    *mx = bx + (reach[0] - reach[1]) / 2;
    *my = by + (reach[2] - reach[3]) / 2;
    if (radius) *radius = br + 2;
    return true;
}

/* The mark's place over time (seconds from any steady clock). */
class Track {
public:
    void see(bool found, double x, double y, double now)
    {
        if (!found) return;
        if (!have_ || now - at_ > kForget || std::hypot(x - x_, y - y_) <= kNear) {
            take(x, y, now);
            return;
        }
        // far from the last: a second picture there makes it so
        if (pending_ && std::hypot(x - px_, y - py_) <= kNear) { take(x, y, now); return; }
        pending_ = true;
        px_ = x;
        py_ = y;
    }
    bool have(double now) const { return have_ && now - at_ <= kForget; }
    double x() const { return x_; }
    double y() const { return y_; }
    void reset() { have_ = pending_ = false; }

private:
    static constexpr double kForget = 8, kNear = 48;
    void take(double x, double y, double now)
    {
        have_ = true;
        pending_ = false;
        x_ = x;
        y_ = y;
        at_ = now;
    }
    bool have_ = false, pending_ = false;
    double x_ = 0, y_ = 0, px_ = 0, py_ = 0, at_ = 0;
};

}  // namespace mapmarker

#endif
