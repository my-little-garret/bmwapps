// SPDX-License-Identifier: GPL-3.0-or-later
/* Which way up the phone draws its cluster map (map_receiver.cpp, heading-up).
 *
 * Kakao Navi sends a north-up map while it guides and a heading-up bird's-eye view when it does not.
 * Turning the second by the car's heading would turn it twice, so the receiver looks at how the
 * picture moves while the car drives straight on a heading well away from north:
 *
 *   - heading-up (bird's-eye): the map flows down the screen, whatever the heading
 *   - north-up, following the car: the map flows opposite the heading (east: to the left)
 *   - north-up, the whole route: the map stands still (the car's mark moves across it)
 *
 * thumb() halves the luma; match() finds the shift between two thumbs a second apart (sum of absolute
 * differences over the middle of the picture, clear of the car's mark and the phone's boxes at the
 * foot; searched on the thumbs halved again, then refined); judge() says which way up that is;
 * Orient keeps a verdict until three seconds disagree.
 *
 *   mapmotion::thumb(y, pitch, w, h, t); mapmotion::half(t, q)
 *   mapmotion::Shift s = mapmotion::match(a, b, qa, qb)
 *   int v = mapmotion::judge(s, heading_deg)     orient.vote(v); orient.north()
 */
#ifndef MAP_MOTION_H
#define MAP_MOTION_H

#include <stddef.h>
#include <stdint.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace mapmotion {

struct Thumb {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
};

/* The luma halved (2x2 averages), w and h even. */
inline void thumb(const uint8_t *y, size_t pitch, int w, int h, Thumb &t)
{
    t.w = w / 2;
    t.h = h / 2;
    t.px.resize((size_t)t.w * t.h);
    for (int r = 0; r < t.h; r++) {
        const uint8_t *a = y + (size_t)(2 * r) * pitch, *b = a + pitch;
        uint8_t *o = t.px.data() + (size_t)r * t.w;
        for (int c = 0; c < t.w; c++) o[c] = (uint8_t)((a[2 * c] + a[2 * c + 1] + b[2 * c] + b[2 * c + 1] + 2) >> 2);
    }
}

/* What b is against a: the content at a(x, y) found at b(x + dx, y + dy), in thumb pixels.
 *   ok:     a shift stands out (the map has detail and one shift fits clearly better than none)
 *   still:  the two are the same picture (shift 0, hardly any difference) */
struct Shift {
    bool ok = false, still = false;
    int dx = 0, dy = 0;
    double best = 0, zero = 0, detail = 0;   // per sample: the best fit's difference, no shift's, a's own gradient
};

constexpr int kSearch = 16;   // +-16 thumb pixels (32 of the picture's) a second: a bird's-eye view at motorway speed

namespace detail {
// The middle of a w x h plane: 30-70 % across, 25-70 % down (above the bird's-eye car mark and the
// phone's boxes at the foot), kept r pixels inside the edges.
struct Area { int x0, x1, y0, y1; };
inline Area middle(int w, int h, int r)
{
    return {std::max(r, w * 3 / 10), std::min(w - r - 1, w * 7 / 10), std::max(r, h / 4), std::min(h - r - 1, h * 7 / 10)};
}
// The sum of absolute differences a(x, y) - b(x + dx, y + dy) over the area, every pixel; stops once at stop.
inline long sad(const uint8_t *pa, const uint8_t *pb, int w, const Area &m, int dx, int dy, long stop)
{
    long sum = 0;
    for (int y = m.y0; y < m.y1 && sum < stop; y++) {
        const uint8_t *ra = pa + y * w, *rb = pb + (y + dy) * w + dx;
        for (int x = m.x0; x < m.x1; x++) sum += std::abs(ra[x] - rb[x]);
    }
    return sum;
}
}  // namespace detail

/* Halved again (the coarse search's). */
inline void half(const Thumb &t, Thumb &q)
{
    thumb(t.px.data(), (size_t)t.w, t.w & ~1, t.h & ~1, q);
}

/* coarse: a and b halved again (half()), searched +-kSearch/2 there, the best refined +-2 here. */
inline Shift match(const Thumb &a, const Thumb &b, const Thumb &qa, const Thumb &qb)
{
    Shift s;
    if (a.w != b.w || a.h != b.h || a.w < 4 * kSearch || a.h < 4 * kSearch || qa.w != a.w / 2 || qb.w != qa.w || qa.h != a.h / 2 || qb.h != qa.h)
        return s;
    const int w = a.w, qw = qa.w, r = kSearch / 2;
    const detail::Area m = detail::middle(w, a.h, kSearch + 2), qm = detail::middle(qw, qa.h, r);
    if (m.x1 <= m.x0 || m.y1 <= m.y0 || qm.x1 <= qm.x0 || qm.y1 <= qm.y0) return s;
    const uint8_t *pa = a.px.data(), *pb = b.px.data();
    long grad = 0;
    for (int y = m.y0; y < m.y1; y++)
        for (int x = m.x0; x < m.x1; x++) grad += std::abs(pa[y * w + x] - pa[y * w + x + 1]) + std::abs(pa[y * w + x] - pa[(y + 1) * w + x]);
    const long n = (long)(m.x1 - m.x0) * (m.y1 - m.y0);
    // coarse: no shift first, in full (a tie keeps it: a still picture stays at 0); the others stop once past the best
    int cx = 0, cy = 0;
    long cbest = detail::sad(qa.px.data(), qb.px.data(), qw, qm, 0, 0, LONG_MAX);
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            if (!dx && !dy) continue;
            const long c = detail::sad(qa.px.data(), qb.px.data(), qw, qm, dx, dy, cbest);
            if (c < cbest) { cbest = c; cx = dx; cy = dy; }
        }
    // fine: around twice the coarse shift, no shift always tried (first)
    const long zero = detail::sad(pa, pb, w, m, 0, 0, LONG_MAX);
    long best = zero;
    for (int dy = 2 * cy - 2; dy <= 2 * cy + 2; dy++)
        for (int dx = 2 * cx - 2; dx <= 2 * cx + 2; dx++) {
            if ((!dx && !dy) || std::abs(dx) > kSearch || std::abs(dy) > kSearch) continue;
            const long c = detail::sad(pa, pb, w, m, dx, dy, best);
            if (c < best) { best = c; s.dx = dx; s.dy = dy; }
        }
    s.best = (double)best / n;
    s.zero = (double)zero / n;
    s.detail = (double)grad / n;
    if (s.detail < 3) return s;                                 // a plain picture: no shift tells
    if (s.dx == 0 && s.dy == 0) { s.still = s.zero < 2; s.ok = s.still; return s; }
    s.ok = s.best < 0.6 * s.zero && s.best < 0.5 * s.detail + 4;
    return s;
}

/* The shortest turn from a to b, degrees in (-180, 180]. */
inline double turn(double a, double b)
{
    double d = std::fmod(b - a, 360.0);
    if (d <= -180) d += 360;
    if (d > 180) d -= 360;
    return d;
}

/* +1 the picture is north-up, -1 heading-up, 0 cannot tell: from a shift a second long, the car going
 * straight at heading_deg (clockwise from north) fast enough. Near north both flow down: no verdict. */
inline int judge(const Shift &s, double heading_deg)
{
    if (!s.ok || !std::isfinite(heading_deg) || std::fabs(turn(0, heading_deg)) < 45) return 0;
    if (s.still) return 1;                                      // the whole route, standing on the screen
    const double len = std::sqrt((double)(s.dx * s.dx + s.dy * s.dy));
    if (len < 2) return 0;
    const double a = heading_deg * 3.14159265358979323846 / 180.0;
    // the flow (screen y down): north-up opposite the heading, heading-up straight down
    const double north = (-std::sin(a) * s.dx + std::cos(a) * s.dy) / len, ahead = s.dy / len;
    if (north > 0.85 && north > ahead + 0.1) return 1;
    if (ahead > 0.85 && ahead > north + 0.1) return -1;
    return 0;
}

/* The verdict kept: north-up to start with (the phone guiding), changed by three votes in a row. */
class Orient {
public:
    void vote(int v)
    {
        if (v == 0) return;
        const bool n = v > 0;
        if (n == north_) { run_ = 0; return; }
        if (++run_ >= 3) { north_ = n; run_ = 0; }
    }
    bool north() const { return north_; }
    void reset() { north_ = true; run_ = 0; }

private:
    bool north_ = true;
    int run_ = 0;
};

}  // namespace mapmotion

#endif
