// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of map/motion.h: which way up the phone draws its map, from how the picture moves.
#include "motion.h"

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

// A map-like luma picture: blocks (8 grey levels) on a 24 px grid with roads between, seen through
// a window moved by (ox, oy) - the world fixed, the window following the car. box: the phone's own
// box at the foot (a fixed grey square that does not move with the map).
std::vector<uint8_t> world(int ox, int oy, bool box = false)
{
    std::vector<uint8_t> p((size_t)W * H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const int wx = x + ox + 4000, wy = y + oy + 4000, bx = wx / 24, by = wy / 24;
            const bool road = wx % 24 < 4 || wy % 24 < 4;
            uint32_t hsh = (uint32_t)bx * 0x9E3779B1u + (uint32_t)by * 0x85EBCA77u;
            hsh ^= hsh >> 15; hsh *= 0x2C1B3C6Du; hsh ^= hsh >> 12; hsh *= 0x297A2D39u; hsh ^= hsh >> 15;
            p[(size_t)y * W + x] = road ? 230 : (uint8_t)(60 + hsh % 8 * 18);
        }
    if (box)
        for (int y = H * 3 / 4; y < H - 10; y++)
            for (int x = W / 2 - 120; x < W / 2 + 120; x++) p[(size_t)y * W + x] = 250;
    return p;
}
mapmotion::Shift between(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b)
{
    mapmotion::Thumb ta, tb, qa, qb;
    mapmotion::thumb(a.data(), W, W, H, ta);
    mapmotion::thumb(b.data(), W, W, H, tb);
    mapmotion::half(ta, qa);
    mapmotion::half(tb, qb);
    return mapmotion::match(ta, tb, qa, qb);
}
mapmotion::Shift flow(int dx, int dy)
{
    mapmotion::Shift s;
    s.ok = true;
    s.dx = dx;
    s.dy = dy;
    return s;
}
}  // namespace

int main()
{
    // the window moves right by 12 px: the content moves left 12 px = 6 thumb pixels
    {
        const auto s = between(world(0, 0), world(12, 0));
        check(s.ok && !s.still && s.dx == -6 && s.dy == 0, "the map moved left: found");
    }
    {
        const auto s = between(world(0, 0), world(-8, -20));
        check(s.ok && s.dx == 4 && s.dy == 10, "moved right and down: found");
    }
    {
        const auto s = between(world(0, 0, true), world(0, -16, true));
        check(s.ok && s.dx == 0 && s.dy == 8, "down, with a still box at the foot: found");
    }
    {
        const auto s = between(world(0, 0), world(-6, -30));
        check(s.ok && s.dx == 3 && s.dy == 15, "near the search's edge (15): found");
    }
    {
        const auto s = between(world(0, 0), world(0, 0));
        check(s.ok && s.still && s.dx == 0 && s.dy == 0, "the same picture: still");
    }
    {
        std::vector<uint8_t> grey((size_t)W * H, 90);
        const auto s = between(grey, grey);
        check(!s.ok, "a plain picture: nothing told");
    }
    // the verdict: driving east (90): north-up flows left, heading-up flows down
    check(mapmotion::judge(flow(-5, 0), 90) == 1, "east, the map flows left: north-up");
    check(mapmotion::judge(flow(0, 5), 90) == -1, "east, the map flows down: heading-up");
    check(mapmotion::judge(flow(5, 0), 270) == 1, "west, the map flows right: north-up");
    check(mapmotion::judge(flow(0, -5), 180) == 1, "south, the map flows up: north-up");
    check(mapmotion::judge(flow(0, 5), 200) == -1, "south-south-west, the map flows down: heading-up");
    check(mapmotion::judge(flow(0, 5), 20) == 0, "near north: both flow down, no verdict");
    check(mapmotion::judge(flow(1, 0), 90) == 0, "a shift of one: too small");
    check(mapmotion::judge(flow(-4, 4), 90) == 0, "between the two: no verdict");
    {
        mapmotion::Shift st;
        st.ok = st.still = true;
        check(mapmotion::judge(st, 120) == 1 && mapmotion::judge(st, 10) == 0, "the whole route standing still: north-up (not near north)");
    }
    check(mapmotion::judge(mapmotion::Shift(), 90) == 0, "no shift found: no verdict");
    check(mapmotion::judge(flow(0, 5), NAN) == 0, "no heading: no verdict");
    // the kept verdict
    {
        mapmotion::Orient o;
        check(o.north(), "north-up to start with");
        o.vote(-1); o.vote(-1); o.vote(0);
        check(o.north(), "two heading-up votes: kept");
        o.vote(-1);
        check(!o.north(), "the third (no-verdicts between ignored): heading-up");
        o.vote(1); o.vote(-1); o.vote(1); o.vote(1);
        check(!o.north(), "a vote the other way starts the count again");
        o.vote(1);
        check(o.north(), "three in a row: north-up again");
        o.vote(-1);
        o.reset();
        check(o.north(), "reset: north-up");
    }
    if (fails) { std::printf("motion_test: %d failed\n", fails); return 1; }
    std::printf("motion_test: all checks passed\n");
    return 0;
}
