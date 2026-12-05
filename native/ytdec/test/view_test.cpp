// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of map/labels.h, map/marker.h and map/view.h: the split screen's heading-up map filling its half,
// the car's mark low on it, the labels upright. On a drawn picture in Kakao Navi's cluster style: a dark map,
// thin grey roads, a thick yellow one, white words with a dark rim, a black lane box, the car's blue dot in its
// white ring.
#include "labels.h"
#include "marker.h"
#include "view.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
int fails = 0;
void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

constexpr int W = 1088, H = 480;
constexpr int BGY = 70;

struct Pic {
    std::vector<uint8_t> d = std::vector<uint8_t>((size_t)W * H * 3 / 2);
    uint8_t *y() { return d.data(); }
    uint8_t *uv() { return d.data() + (size_t)W * H; }
    void px(int x, int r, int Y, int U = 128, int V = 128)
    {
        if (x < 0 || r < 0 || x >= W || r >= H) return;
        y()[(size_t)r * W + x] = (uint8_t)Y;
        uint8_t *c = uv() + (size_t)(r / 2) * W + (x & ~1);
        c[0] = (uint8_t)U;
        c[1] = (uint8_t)V;
    }
    void rect(int x0, int y0, int w, int h, int Y, int U = 128, int V = 128)
    {
        for (int r = y0; r < y0 + h; r++)
            for (int x = x0; x < x0 + w; x++) px(x, r, Y, U, V);
    }
    void disc(double cx, double cy, double r0, double r1, int Y, int U, int V)
    {
        for (int r = (int)(cy - r1 - 1); r <= (int)(cy + r1 + 1); r++)
            for (int x = (int)(cx - r1 - 1); x <= (int)(cx + r1 + 1); x++) {
                const double d = std::hypot(x + 0.5 - cx, r + 0.5 - cy);
                if (d >= r0 && d <= r1) px(x, r, Y, U, V);
            }
    }
};

// strokes of a block letter (3 px wide, a 1 px dark rim around them): a few shapes, so a word has strokes
// every way
void letter(Pic &p, int x, int y, int k)
{
    std::vector<int> s;   // x, y, w, h in a 18 x 18 cell
    switch (k % 4) {
    case 0: s = {0, 0, 18, 3, 0, 15, 18, 3, 0, 0, 3, 18, 15, 0, 3, 18}; break;      // a box
    case 1: s = {0, 0, 3, 18, 0, 8, 12, 3, 15, 0, 3, 18}; break;                   // a ladder
    case 2: s = {0, 0, 18, 3, 7, 3, 3, 15, 0, 15, 18, 3}; break;                   // an I
    default: s = {0, 0, 3, 18, 3, 7, 15, 3, 12, 10, 3, 8}; break;                  // a hook
    }
    for (size_t i = 0; i < s.size(); i += 4) p.rect(x + s[i] - 1, y + s[i + 1] - 1, s[i + 2] + 2, s[i + 3] + 2, 28);
    for (size_t i = 0; i < s.size(); i += 4) p.rect(x + s[i], y + s[i + 1], s[i + 2], s[i + 3], 228);
}
void word(Pic &p, int x, int y, int n)
{
    for (int i = 0; i < n; i++) letter(p, x + i * 22, y, i);
}

struct Truth { int x, y, w, h; };
// the map; words at the returned rectangles, the lane box at (600, 360, 140, 52), the mark at (mark_x, mark_y)
constexpr int kMarkX = 300, kMarkY = 300;
std::vector<Truth> draw(Pic &p, bool words = true, bool mark = true, bool lanes = true)
{
    p.rect(0, 0, W, H, BGY);
    // thin grey roads: a grid in the left part, one long road across
    for (int i = 0; i < 6; i++) p.rect(20 + i * 30, 20, 4, 200, 120);
    for (int i = 0; i < 7; i++) p.rect(20, 20 + i * 30, 154, 4, 120);
    p.rect(0, 240, W, 4, 120);
    // a thick yellow road
    for (int x = 0; x < W; x++) p.rect(x, 400 + x / 20, 1, 12, 175, 70, 150);
    std::vector<Truth> t;
    if (words) {
        word(p, 420, 60, 5);   t.push_back({420, 60, 106, 18});
        word(p, 760, 140, 3);  t.push_back({760, 140, 62, 18});
        word(p, 760, 164, 6);  t.push_back({760, 164, 128, 18});   // the second row of the same name
        word(p, 450, 300, 4);  t.push_back({450, 300, 84, 18});
    }
    if (lanes) {
        p.rect(600, 360, 140, 52, 22);
        for (int i = 0; i < 3; i++) { p.rect(625 + i * 40, 372, 5, 30, 225); p.rect(619 + i * 40, 372, 17, 5, 225); }
    }
    if (mark) {
        p.disc(kMarkX, kMarkY, 0, 20, 96, 150, 116);    // the pale halo
        p.disc(kMarkX, kMarkY, 0, 7, 112, 190, 90);     // the blue dot
        p.disc(kMarkX, kMarkY, 7, 10, 230, 128, 128);   // its white ring
    }
    return t;
}

bool inside(const maplabel::Label &l, double x, double y) { return x >= l.x0 && x < l.x1 && y >= l.y0 && y < l.y1; }
double luma(const std::vector<uint8_t> &f, int fw, int x, int y) { return f[(size_t)y * fw + x]; }
}  // namespace

int main()
{
    Pic p;
    const auto truth = draw(p);
    // the mark
    double mx = 0, my = 0, mr = 0;
    const bool seen = mapmarker::find(p.y(), p.uv(), W, W, H, &mx, &my, &mr);
    check(seen && std::fabs(mx - kMarkX) <= 1.5 && std::fabs(my - kMarkY) <= 1.5, "the car's mark: found at its centre");
    {
        Pic q;
        draw(q, true, false);
        double x, y;
        q.rect(0, 100, W, 9, 112, 190, 90);   // a blue route across, a white word beside it
        check(!mapmarker::find(q.y(), q.uv(), W, W, H, &x, &y), "no mark: a blue line and white words are not one");
    }
    {
        mapmarker::Track t;
        t.see(true, 100, 100, 0);
        t.see(true, 400, 100, 1);
        const bool kept = t.have(1) && t.x() == 100;
        t.see(true, 402, 101, 1.2);
        check(kept && t.x() == 402, "track: a far mark taken when a second picture agrees");
        check(!t.have(10), "track: forgotten 8 s after it was last seen");
    }
    // the labels
    maplabel::Scene s;
    maplabel::Work wk;
    const double avoid[3] = {mx, my, mr};
    maplabel::find(p.y(), p.uv(), W, W, H, s, wk, avoid);
    int found = 0;
    for (const auto &t : truth)
        for (const auto &l : s.labels)
            if (!l.box && inside(l, t.x + t.w / 2.0, t.y + t.h / 2.0)) { found++; break; }
    check(found == (int)truth.size(), "every word found");
    bool rows = false;
    for (const auto &l : s.labels)
        if (inside(l, 800, 150) && inside(l, 800, 175)) rows = true;
    check(rows, "a name's two rows: one label");
    bool box = false, roads = false, ring = false;
    for (const auto &l : s.labels) {
        if (l.box && inside(l, 670, 386) && l.w() >= 140 && l.w() <= 150) box = true;
        if (l.cx < 180 && l.cy < 230) roads = true;
        if (inside(l, kMarkX, kMarkY)) ring = true;
    }
    check(box, "the lane box: one panel, whole");
    check(!roads, "the grid of thin roads: no label");
    check(!ring, "the car's mark: left on the map");
    check(s.fy >= BGY - 3 && s.fy <= BGY + 3, "the map's colour: the commonest");
    // erased
    std::vector<uint8_t> bg = p.d;
    maplabel::erase(bg.data(), bg.data() + (size_t)W * H, W, W, H, s, wk);
    double dev = 0;
    int n = 0;
    for (int r = 60; r < 78; r++)
        for (int x = 420; x < 526; x++) { dev += std::fabs(luma(bg, W, x, r) - BGY); n++; }
    check(dev / n < 8, "erased: the map where the word was");
    // turned, filling a 960 x 720 half: east up (heading 90), the car at the anchor
    const int FW = 960, FH = 720;
    mapview::Pose pose;
    pose.deg = 90;
    pose.cx = mx;
    pose.cy = my;
    pose.ax = FW / 2.0;
    pose.ay = FH * 0.64;
    pose.zoom = 1.8;
    pose.lzoom = 1.26;
    std::vector<uint8_t> out((size_t)FW * FH * 3 / 2);
    std::vector<mapview::Rect> placed;
    check(mapview::render(bg.data(), p.d.data(), W, W, H, s, pose, FW, FH, out.data(), &placed), "rendered");
    {
        const int ax = (int)pose.ax, ay = (int)pose.ay;
        const uint8_t u = out[(size_t)FW * FH + (size_t)(ay / 2) * (FW / 2) + ax / 2];
        check(luma(out, FW, ax, ay) > 90 && luma(out, FW, ax, ay) < 140 && u > 160, "the car's blue dot at the anchor");
    }
    // the long grey road (y 240..244, east-west) runs up the frame, east up: a column at x = ax + (242 - cy) zoom
    {
        const int x = (int)std::lround(pose.ax + (242 - my) * pose.zoom);
        int road = 0;
        for (int r = 40; r < FH - 40; r += 20) road += std::fabs(luma(out, FW, x, r) - 120) < 20;
        check(road >= 25, "an east-west road runs up the frame (east up)");
    }
    // each word upright: where it was drawn, wider than tall
    int upright = 0, shown = 0;
    for (const auto &t : truth) {
        const double u = t.x + t.w / 2.0 - mx, v = t.y + t.h / 2.0 - my;
        const double fx = pose.ax + v * pose.zoom, fy = pose.ay - u * pose.zoom;   // (heading 90)
        if (fx < 0 || fy < 0 || fx >= FW || fy >= FH) continue;                      // turned off the frame
        shown++;
        int x0 = FW, x1 = -1, y0 = FH, y1 = -1;
        for (int r = (int)fy - 80; r < (int)fy + 80; r++)
            for (int x = (int)fx - 120; x < (int)fx + 120; x++)
                if (x >= 0 && r >= 0 && x < FW && r < FH && luma(out, FW, x, r) > 200) {
                    x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, r); y1 = std::max(y1, r);
                }
        if (x1 >= 0 && x1 - x0 > 2 * (y1 - y0) && std::fabs((x1 - x0) - t.w * pose.lzoom) < 8) upright++;
        else std::printf("     word at %d,%d: drawn %d..%d x %d..%d\n", t.x, t.y, x0, x1, y0, y1);
    }
    check(shown >= 2 && upright == shown, "every word on the frame drawn upright, at its size times lzoom");
    // where the picture does not reach: the map's colour
    check(luma(out, FW, 2, 2) == s.fy || std::fabs(luma(out, FW, 2, 2) - s.fy) < 2, "outside the picture: the map's colour");
    // labels that would cover one drawn before are left out
    {
        maplabel::Scene two;
        for (int i = 0; i < 2; i++) {
            maplabel::Label l;
            l.x0 = 500; l.x1 = 600; l.y0 = 100 + i * 20; l.y1 = 118 + i * 20;
            l.cx = 550; l.cy = 109 + i * 20; l.weight = 10 - i;
            l.alpha.assign(100 * 18, 255);
            two.labels.push_back(l);
        }
        mapview::Pose q = pose;
        q.cx = 550; q.cy = 120;
        std::vector<mapview::Rect> r;
        mapview::render(bg.data(), p.d.data(), W, W, H, two, q, FW, FH, out.data(), &r);
        check(r.size() == 1, "two labels stacked, turned side by side: the second left out");
    }
    // coverage and the zoom that fills
    {
        mapview::Pose q;
        q.cx = W / 2.0; q.cy = H / 2.0; q.ax = FW / 2.0; q.ay = FH / 2.0; q.deg = 45; q.zoom = 3;
        check(mapview::coverage(q, W, H, FW, FH) > 0.99, "coverage: the middle at 3x covers the frame");
        q.zoom = 1.0;
        const double c1 = mapview::coverage(q, W, H, FW, FH);
        check(c1 < 0.8, "coverage: at 1x turned 45 degrees it does not");
        const double z = mapview::fit_zoom(q, W, H, FW, FH, 1.0, 4.0, 0.88);
        q.zoom = z;
        check(z > 1.0 && z < 4.0 && mapview::coverage(q, W, H, FW, FH) >= 0.88, "fit_zoom: the least zoom covering 88 %");
        q.cx = -4000;
        check(mapview::fit_zoom(q, W, H, FW, FH, 1.0, 1.4, 0.88) == 1.4, "fit_zoom: none does: the most allowed");
    }
    check(!mapview::render(bg.data(), p.d.data(), W, W, H, s, pose, 961, FH, out.data()), "an odd frame size: refused");
    if (fails) {
        std::printf("view_test: %d failed\n", fails);
        return 1;
    }
    std::printf("view_test: all checks passed\n");
    return 0;
}
