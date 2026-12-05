// SPDX-License-Identifier: GPL-3.0-or-later
/* The labels on the phone's cluster map (map_receiver.cpp, heading-up).
 *
 * Turning the north-up picture so that ahead is up turns its words too; going south they would stand on
 * their heads. So the receiver lifts the labels off the picture before it turns it and puts them back
 * upright (view.h). Kakao Navi's cluster map is a dark map: its names are white letters with a dark rim,
 * its boxes (the lane box, the road-name pill, the GPS notice) black or white panels with their content
 * in them. What tells them from the map:
 *
 *   - letters: strokes a few pixels wide, much brighter than what is around them (a white top-hat of
 *     7 x 7) and unsaturated - a thin grey road is not that bright, a thin yellow one not grey - or dark
 *     strokes on a bright ground (a black top-hat: the words in a pill, a road number in its shield).
 *     Strokes a few pixels apart are one word, the rows of a two-row name one label; a word has strokes
 *     every way (a low coherence of its gradients) where a road's edge has one way.
 *   - boxes: a solid near-black or near-white panel, nearly as full as its rectangle, of a box's size.
 *
 * find() gives each label its rectangle, an alpha (its strokes and their rim, feathered by a pixel) and the
 * map's own colour (the commonest), what fills where the picture does not reach once turned; erase() puts
 * the map back where the labels were (from the nearest pixels left, right, above and below, by distance),
 * so the turned picture shows no turned ghost of them.
 *
 *   maplabel::Scene s; maplabel::Work w;
 *   maplabel::find(y, uv, pitch, width, height, s, w[, avoid]);
 *   maplabel::erase(y, uv, pitch, width, height, s, w);     (in place: a copy of the picture)
 */
#ifndef MAP_LABELS_H
#define MAP_LABELS_H

#include <stddef.h>
#include <stdint.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace maplabel {

struct Label {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // its rectangle in the picture, [x0, x1) x [y0, y1)
    float cx = 0, cy = 0;                 // its centre: where it goes, turned
    bool box = false;                     // a panel (lane box, pill): placed first
    int weight = 0;                       // then the larger first
    std::vector<uint8_t> alpha;           // w() x h(): how much of each pixel is the label's (0..255)
    int w() const { return x1 - x0; }
    int h() const { return y1 - y0; }
};

struct Scene {
    std::vector<Label> labels;
    uint8_t fy = 40, fu = 128, fv = 128;  // the map's own colour (BT.709 limited range)
};

/* Buffers kept from one picture to the next. */
struct Work {
    std::vector<uint8_t> t0, t1, open, close, sat, seed, grow, mask, mark;
    std::vector<int> stack;
};

// tuned on Kakao Navi's cluster map, BT.709 limited range
constexpr int kRadius = 3;          // the top-hats' square: strokes narrower than 7 px
constexpr int kTopHat = 52;         // a stroke this much brighter (darker) than its surroundings
constexpr int kBright = 168;        // a light stroke at least this bright...
constexpr int kGrey = 46;           // ...and this grey (|U - 128| + |V - 128| below)
constexpr int kPale = 172;          // a dark stroke on a ground at least this bright
constexpr int kWhite = 200;          // a white panel; a black one: kDark below the map's colour (34..72)
constexpr int kDark = 40;
constexpr int kMaxLabels = 64;

namespace detail {

// o[i] = min (MAX false) or max of o[i] and a[i], n bytes: 16 at a time where SSE2 is (every x86-64)
template <bool MAX>
inline void merge(uint8_t *o, const uint8_t *a, int n)
{
    int i = 0;
#if defined(__SSE2__)
    for (; i + 16 <= n; i += 16) {
        const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i *>(o + i));
        const __m128i y = _mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(o + i), MAX ? _mm_max_epu8(x, y) : _mm_min_epu8(x, y));
    }
#endif
    for (; i < n; i++) o[i] = MAX ? std::max(o[i], a[i]) : std::min(o[i], a[i]);
}
// min or max over a (2r+1)-wide window, along rows: one pass per offset, the window cut at the row's ends
template <bool MAX>
inline void rows(const uint8_t *s, uint8_t *d, int w, int h, int r)
{
    for (int y = 0; y < h; y++) {
        const uint8_t *a = s + (size_t)y * w;
        uint8_t *o = d + (size_t)y * w;
        std::memcpy(o, a, (size_t)w);
        for (int k = 1; k <= r && k < w; k++) {
            merge<MAX>(o, a + k, w - k);
            merge<MAX>(o + k, a, w - k);
        }
    }
}
// ... along columns (a whole row at a time)
template <bool MAX>
inline void cols(const uint8_t *s, uint8_t *d, int w, int h, int r)
{
    for (int y = 0; y < h; y++) {
        const int lo = std::max(0, y - r), hi = std::min(h - 1, y + r);
        uint8_t *o = d + (size_t)y * w;
        std::memcpy(o, s + (size_t)lo * w, (size_t)w);
        for (int i = lo + 1; i <= hi; i++) merge<MAX>(o, s + (size_t)i * w, w);
    }
}
template <bool MAX>
inline void square(const uint8_t *s, uint8_t *tmp, uint8_t *d, int w, int h, int rx, int ry)
{
    rows<MAX>(s, tmp, w, h, rx);
    cols<MAX>(tmp, d, w, h, ry);
}

struct Comp {
    int x0, y0, x1, y1, n, seeds;
    double jxx, jyy, jxy;
};

// the 4-connected parts of mask (non-zero) as rectangles and sizes; each part's pixels set to 0 in mask.
// seed (optional): counts its pixels in each part and the gradient of y over them.
inline void parts(uint8_t *mask, const uint8_t *seed, const uint8_t *y, size_t pitch, int w, int h,
                  std::vector<int> &stack, std::vector<Comp> &out, size_t limit)
{
    out.clear();
    for (int sy = 0; sy < h; sy++)
        for (int sx = 0; sx < w; sx++) {
            if (!mask[(size_t)sy * w + sx]) continue;
            Comp c = {sx, sy, sx + 1, sy + 1, 0, 0, 0, 0, 0};
            stack.clear();
            stack.push_back(sy * w + sx);
            mask[(size_t)sy * w + sx] = 0;
            while (!stack.empty()) {
                const int i = stack.back();
                stack.pop_back();
                const int x = i % w, yy = i / w;
                c.n++;
                c.x0 = std::min(c.x0, x);
                c.x1 = std::max(c.x1, x + 1);
                c.y0 = std::min(c.y0, yy);
                c.y1 = std::max(c.y1, yy + 1);
                if (seed && seed[i] && x > 0 && x < w - 1 && yy > 0 && yy < h - 1) {
                    c.seeds++;
                    const uint8_t *p = y + (size_t)yy * pitch + x;
                    const double gx = (int)p[1] - (int)p[-1], gy = (int)p[pitch] - (int)p[-(ptrdiff_t)pitch];
                    c.jxx += gx * gx;
                    c.jyy += gy * gy;
                    c.jxy += gx * gy;
                }
                if (x > 0 && mask[i - 1]) { mask[i - 1] = 0; stack.push_back(i - 1); }
                if (x < w - 1 && mask[i + 1]) { mask[i + 1] = 0; stack.push_back(i + 1); }
                if (yy > 0 && mask[i - w]) { mask[i - w] = 0; stack.push_back(i - w); }
                if (yy < h - 1 && mask[i + w]) { mask[i + w] = 0; stack.push_back(i + w); }
            }
            if (out.size() < limit) out.push_back(c);
        }
}

// the gradients' coherence: 1 all one way (an edge), 0 every way (letters)
inline double coherence(const Comp &c)
{
    const double t = c.jxx + c.jyy;
    if (t <= 0) return 1;
    return std::sqrt((c.jxx - c.jyy) * (c.jxx - c.jyy) + 4 * c.jxy * c.jxy) / t;
}

}  // namespace detail

/* The labels of a w x h NV12 picture (w, h even). avoid (optional): x, y, r of the car's mark (marker.h), left on the
 * map - it turns with it, about itself, and stays where the car is. */
inline void find(const uint8_t *y, const uint8_t *uv, size_t pitch, int w, int h, Scene &scene, Work &wk,
                 const double *avoid = nullptr)
{
    scene.labels.clear();
    if (!y || !uv || w < 32 || h < 32 || (w & 1) || (h & 1)) return;
    const size_t n = (size_t)w * h;
    for (auto *v : {&wk.t0, &wk.t1, &wk.open, &wk.close, &wk.sat, &wk.seed, &wk.grow, &wk.mask, &wk.mark}) v->assign(n, 0);
    // the luma, dense
    uint8_t *Y = wk.t1.data();
    for (int r = 0; r < h; r++) std::memcpy(Y + (size_t)r * w, y + (size_t)r * pitch, (size_t)w);
    // how coloured each pixel is (from its 2 x 2 block's chroma)
    for (int r = 0; r < h; r++) {
        const uint8_t *c = uv + (size_t)(r / 2) * pitch;
        uint8_t *o = wk.sat.data() + (size_t)r * w;
        for (int x = 0; x < w; x++) {
            const int s = std::abs((int)c[x & ~1] - 128) + std::abs((int)c[x | 1] - 128);
            o[x] = (uint8_t)std::min(255, s);
        }
    }
    // the map's colour: the commonest luma (in steps of 4), and the mean chroma of those pixels
    {
        int hist[64] = {0};
        for (int r = 0; r < h; r += 3)
            for (int x = 0; x < w; x += 3) hist[Y[(size_t)r * w + x] >> 2]++;
        const int m = (int)(std::max_element(hist, hist + 64) - hist);
        long su = 0, sv = 0, k = 0;
        for (int r = 0; r < h; r += 3) {
            const uint8_t *c = uv + (size_t)(r / 2) * pitch;
            for (int x = 0; x < w; x += 3)
                if ((Y[(size_t)r * w + x] >> 2) == m) { su += c[x & ~1]; sv += c[x | 1]; k++; }
        }
        scene.fy = (uint8_t)(m * 4 + 2);
        scene.fu = k ? (uint8_t)(su / k) : 128;
        scene.fv = k ? (uint8_t)(sv / k) : 128;
    }
    // opening and closing over the square
    detail::square<false>(Y, wk.t0.data(), wk.grow.data(), w, h, kRadius, kRadius);   // eroded
    detail::square<true>(wk.grow.data(), wk.t0.data(), wk.open.data(), w, h, kRadius, kRadius);
    detail::square<true>(Y, wk.t0.data(), wk.grow.data(), w, h, kRadius, kRadius);    // dilated
    detail::square<false>(wk.grow.data(), wk.t0.data(), wk.close.data(), w, h, kRadius, kRadius);
    // the strokes
    uint8_t *seed = wk.seed.data();
    for (size_t i = 0; i < n; i++) {
        const int v = Y[i];
        const bool light = v - wk.open[i] >= kTopHat && v >= kBright && wk.sat[i] < kGrey;
        const bool dark = wk.close[i] - v >= kTopHat && wk.close[i] >= kPale;
        seed[i] = (light || dark) ? 255 : 0;
    }
    const auto near_mark = [&](double x, double yy, double extra) {
        return avoid && std::hypot(x - avoid[0], yy - avoid[1]) <= avoid[2] + extra;
    };
    if (avoid)
        for (int r = std::max(0, (int)(avoid[1] - avoid[2] - 4)); r < std::min(h, (int)(avoid[1] + avoid[2] + 5)); r++)
            for (int x = std::max(0, (int)(avoid[0] - avoid[2] - 4)); x < std::min(w, (int)(avoid[0] + avoid[2] + 5)); x++)
                if (near_mark(x, r, 4)) seed[(size_t)r * w + x] = 0;
    // panels: solid near-black or near-white, their rectangle nearly full
    std::vector<detail::Comp> comps;
    std::vector<Label> boxes;
    // (and pins: a solid coloured blob of a pin's size with a word in it - the start, the destination)
    for (int pass = 0; pass < 3; pass++) {
        uint8_t *m = wk.mask.data();
        const int dark = std::max(34, std::min(72, (int)scene.fy - kDark));
        for (size_t i = 0; i < n; i++)
            m[i] = pass == 0 ? Y[i] < dark : pass == 1 ? (Y[i] > kWhite && wk.sat[i] < 30) : wk.sat[i] >= 70 && Y[i] < 200;
        detail::parts(m, nullptr, Y, (size_t)w, w, h, wk.stack, comps, 4096);
        for (const auto &c : comps) {
            const int bw = c.x1 - c.x0, bh = c.y1 - c.y0;
#ifdef MAPLABEL_DEBUG
            if (c.n >= 200) MAPLABEL_DEBUG(pass ? "white?" : "dark?", c.x0, c.y0, bw, bh, 0, c.n, 0.0);
#endif
            if (near_mark((c.x0 + c.x1) / 2.0, (c.y0 + c.y1) / 2.0, 24)) continue;
            if (pass == 2) {
                if (bw < 16 || bh < 16 || bw > 64 || bh > 72 || c.n < 0.5 * bw * bh) continue;
                int words = 0;   // a pin has a word in it
                for (int r = c.y0; r < c.y1; r++)
                    for (int x = c.x0; x < c.x1; x++) words += seed[(size_t)r * w + x] != 0;
                if (words < 12) continue;
            } else {
                if (c.n < 320 || bw < 24 || bh < 14 || bh > 120 || bw > 420 || c.n > 40000) continue;
                if (c.n < 0.62 * bw * bh) continue;
            }
            Label l;
            l.box = true;
            l.x0 = std::max(0, c.x0 - 2);
            l.y0 = std::max(0, c.y0 - 2);
            l.x1 = std::min(w, c.x1 + 2);
            l.y1 = std::min(h, c.y1 + 2);
            boxes.push_back(std::move(l));
        }
    }
    // words: the strokes grown together (4 px across, 3 down: a word, a name's two rows)
    detail::square<true>(seed, wk.t0.data(), wk.grow.data(), w, h, 4, 3);
    std::memcpy(wk.mask.data(), wk.grow.data(), n);
    detail::parts(wk.mask.data(), seed, Y, (size_t)w, w, h, wk.stack, comps, 4096);
    const auto inside = [&](double x, double yy) {
        for (const auto &b : boxes)
            if (x >= b.x0 && x < b.x1 && yy >= b.y0 && yy < b.y1) return true;
        return false;
    };
    std::vector<Label> words;
    for (const auto &c : comps) {
        const int bw = c.x1 - c.x0, bh = c.y1 - c.y0;
        const bool row = bh >= 8 && bh <= 80 && bw >= 10 && bw <= 440;
        const bool column = bh > 80 && bh <= 300 && bw <= 44 && bw >= 8;   // a road's name written down it
#ifdef MAPLABEL_DEBUG
        MAPLABEL_DEBUG("word?", c.x0, c.y0, bw, bh, c.seeds, c.n, detail::coherence(c));
#endif
        if (!row && !column) continue;
        if (c.seeds < 28 || c.seeds < (column ? 0.15 : 0.06) * bw * bh) continue;
        if (detail::coherence(c) > (column ? 0.5 : 0.58)) continue;
        if (inside((c.x0 + c.x1) / 2.0, (c.y0 + c.y1) / 2.0)) continue;
        if (near_mark((c.x0 + c.x1) / 2.0, (c.y0 + c.y1) / 2.0, 6) && bw * bh < 900) continue;   // the mark's own ring
        Label l;
        l.x0 = std::max(0, c.x0 - 5);
        l.y0 = std::max(0, c.y0 - 5);
        l.x1 = std::min(w, c.x1 + 5);
        l.y1 = std::min(h, c.y1 + 5);
        words.push_back(std::move(l));
    }
    // alphas: a panel whole (its edge feathered), a word its strokes and their rim (2 px) feathered
    uint8_t *mark = wk.mark.data();   // what erase() fills
    for (auto &l : boxes) {
        const int lw = l.w(), lh = l.h();
        l.alpha.assign((size_t)lw * lh, 255);
        for (int r = 0; r < lh; r++)
            for (int x = 0; x < lw; x++)
                if (r == 0 || x == 0 || r == lh - 1 || x == lw - 1) l.alpha[(size_t)r * lw + x] = 128;
        for (int r = l.y0; r < l.y1; r++) std::memset(mark + (size_t)r * w + l.x0, 1, (size_t)lw);
    }
    // the strokes' rim: seeds grown by 2 (drawn again); by 4 what is erased (a soft picture's letters spread)
    detail::square<true>(seed, wk.t0.data(), wk.grow.data(), w, h, 2, 2);
    detail::square<true>(seed, wk.t0.data(), wk.open.data(), w, h, 4, 4);
    for (auto &l : words) {
        const int lw = l.w(), lh = l.h();
        l.alpha.assign((size_t)lw * lh, 0);
        for (int r = 0; r < lh; r++) {
            const uint8_t *g = wk.grow.data() + (size_t)(l.y0 + r) * w + l.x0, *e = wk.open.data() + (size_t)(l.y0 + r) * w + l.x0;
            for (int x = 0; x < lw; x++) {
                if (e[x]) mark[(size_t)(l.y0 + r) * w + l.x0 + x] = 1;
                if (!g[x]) continue;
                // feathered: the share of the 3 x 3 around it that is grown
                int k = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        const int xx = l.x0 + x + dx, yy = l.y0 + r + dy;
                        if (xx >= 0 && yy >= 0 && xx < w && yy < h && wk.grow[(size_t)yy * w + xx]) k++;
                    }
                l.alpha[(size_t)r * lw + x] = (uint8_t)std::min(255, k * 255 / 9 + 64);
            }
        }
    }
    for (auto &l : boxes) l.weight = 1 << 30;
    for (auto &l : words) {
        int k = 0;
        for (uint8_t a : l.alpha) k += a > 128;
        l.weight = k;
    }
    for (auto *v : {&boxes, &words})
        for (auto &l : *v) {
            l.cx = (l.x0 + l.x1) / 2.0f;
            l.cy = (l.y0 + l.y1) / 2.0f;
            scene.labels.push_back(std::move(l));
        }
    std::stable_sort(scene.labels.begin(), scene.labels.end(), [](const Label &a, const Label &b) { return a.weight > b.weight; });
    if (scene.labels.size() > (size_t)kMaxLabels) scene.labels.resize(kMaxLabels);
}

namespace detail {
// One plane: its marked samples filled from what is around them, by push-pull: halved again and again (each
// half the mean of the unmarked samples under it, weighted), then back up, each marked sample taking the
// coarser level's value - smooth, without streaks, in a few passes over the picture.
inline void fill_plane(uint8_t *p, size_t pitch, int step, int w, int h, const uint8_t *mark, int mw, int ms, uint8_t fill)
{
    struct Level { int w, h; std::vector<uint16_t> v; std::vector<uint8_t> k; };   // v: value x 16, k: weight 0..16
    std::vector<Level> L(1);
    L[0].w = w;
    L[0].h = h;
    L[0].v.resize((size_t)w * h);
    L[0].k.resize((size_t)w * h);
    bool any = false;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const bool m = mark[(size_t)(y * ms) * mw + x * ms] != 0;
            any |= m;
            L[0].v[(size_t)y * w + x] = (uint16_t)(p[(size_t)y * pitch + (size_t)x * step] * 16);
            L[0].k[(size_t)y * w + x] = m ? 0 : 16;
        }
    if (!any) return;
    // push: down to a level of a few samples
    while (L.back().w > 2 && L.back().h > 2) {
        const Level &f = L.back();
        Level c;
        c.w = (f.w + 1) / 2;
        c.h = (f.h + 1) / 2;
        c.v.assign((size_t)c.w * c.h, (uint16_t)(fill * 16));
        c.k.assign((size_t)c.w * c.h, 0);
        for (int y = 0; y < c.h; y++)
            for (int x = 0; x < c.w; x++) {
                long sv = 0, sk = 0;
                for (int dy = 0; dy < 2; dy++)
                    for (int dx = 0; dx < 2; dx++) {
                        const int xx = std::min(f.w - 1, 2 * x + dx), yy = std::min(f.h - 1, 2 * y + dy);
                        const int k = f.k[(size_t)yy * f.w + xx];
                        sv += (long)k * f.v[(size_t)yy * f.w + xx];
                        sk += k;
                    }
                if (sk) c.v[(size_t)y * c.w + x] = (uint16_t)(sv / sk);
                c.k[(size_t)y * c.w + x] = (uint8_t)std::min<long>(16, sk);
            }
        L.push_back(std::move(c));
    }
    // pull: each level's light samples blended with the coarser level's (bilinear), from the top down
    for (size_t l = L.size() - 1; l-- > 0;) {
        Level &f = L[l];
        const Level &c = L[l + 1];
        for (int y = 0; y < f.h; y++) {
            const double cy = std::max(0.0, std::min(c.h - 1.0, (y - 0.5) / 2));
            const int y0 = (int)cy, y1 = std::min(c.h - 1, y0 + 1);
            const double fy = cy - y0;
            for (int x = 0; x < f.w; x++) {
                const size_t i = (size_t)y * f.w + x;
                const int k = f.k[i];
                if (k >= 16) continue;
                const double cx = std::max(0.0, std::min(c.w - 1.0, (x - 0.5) / 2));
                const int x0 = (int)cx, x1 = std::min(c.w - 1, x0 + 1);
                const double fx = cx - x0;
                const double up = (c.v[(size_t)y0 * c.w + x0] * (1 - fx) + c.v[(size_t)y0 * c.w + x1] * fx) * (1 - fy) +
                                  (c.v[(size_t)y1 * c.w + x0] * (1 - fx) + c.v[(size_t)y1 * c.w + x1] * fx) * fy;
                f.v[i] = (uint16_t)((f.v[i] * k + up * (16 - k)) / 16);
                f.k[i] = 16;
            }
        }
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (mark[(size_t)(y * ms) * mw + x * ms]) p[(size_t)y * pitch + (size_t)x * step] = (uint8_t)((L[0].v[(size_t)y * w + x] + 8) / 16);
}
}  // namespace detail

/* The map put back where find() found labels: y, uv (w x h NV12) in place, each label's rectangle (and 16 px
 * around it, what it is filled from) on its own; one filled before is part of the next one's map. */
inline void erase(uint8_t *y, uint8_t *uv, size_t pitch, int w, int h, const Scene &scene, Work &wk)
{
    if (!y || !uv || wk.mark.size() != (size_t)w * h) return;
    const uint8_t *mark = wk.mark.data();
    for (const auto &l : scene.labels) {
        // even, so the chroma's blocks line up
        const int x0 = std::max(0, l.x0 - 16) & ~1, y0 = std::max(0, l.y0 - 16) & ~1;
        const int x1 = std::min(w, (l.x1 + 17) & ~1), y1 = std::min(h, (l.y1 + 17) & ~1);
        if (x1 - x0 < 4 || y1 - y0 < 4) continue;
        const uint8_t *m = mark + (size_t)y0 * w + x0;
        detail::fill_plane(y + (size_t)y0 * pitch + x0, pitch, 1, x1 - x0, y1 - y0, m, w, 1, scene.fy);
        // the chroma: a 2 x 2 block marked where its top-left luma pixel is (what is erased is grown 4 px: that covers it)
        uint8_t *c = uv + (size_t)(y0 / 2) * pitch + x0;
        detail::fill_plane(c, pitch, 2, (x1 - x0) / 2, (y1 - y0) / 2, m, w, 2, scene.fu);
        detail::fill_plane(c + 1, pitch, 2, (x1 - x0) / 2, (y1 - y0) / 2, m, w, 2, scene.fv);
    }
    // what find() left out past kMaxLabels (marked, no label): left as it is - there are seldom that many
}

}  // namespace maplabel

#endif
