// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of map/turn.h: heading-up turns the picture's centre disc so that what lies ahead is up.
#include "turn.h"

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

constexpr unsigned W = 1088, H = 480, S = 480;
const mapturn::Yuv BG = {29, 134, 129};

// A grey NV12 picture with a bright square (Y 235) of side 20 centred d pixels from the centre in
// direction (ux, uy) (screen axes, y down), and its chroma marked there too (U 200).
std::vector<uint8_t> picture(int ux, int uy, int d)
{
    std::vector<uint8_t> p((size_t)W * H * 3 / 2, 0);
    uint8_t *y = p.data(), *uv = y + (size_t)W * H;
    for (size_t i = 0; i < (size_t)W * H; i++) y[i] = 60;
    for (size_t i = 0; i < (size_t)W * H / 2; i++) uv[i] = 128;
    const int cx = W / 2 + ux * d, cy = H / 2 + uy * d;
    for (int r = cy - 10; r < cy + 10; r++)
        for (int c = cx - 10; c < cx + 10; c++) {
            y[(size_t)r * W + c] = 235;
            uv[(size_t)(r / 2) * W + (c / 2) * 2] = 200;
        }
    return p;
}

// Where the bright square landed in the disc: its centroid, relative to the disc's centre.
bool spot(const std::vector<uint8_t> &out, double *x, double *y)
{
    double sx = 0, sy = 0, n = 0;
    for (unsigned r = 0; r < S; r++)
        for (unsigned c = 0; c < S; c++)
            if (out[(size_t)r * S + c] > 150) { sx += c + 0.5; sy += r + 0.5; n++; }
    if (!n) return false;
    *x = sx / n - S / 2.0;
    *y = sy / n - S / 2.0;
    return true;
}

bool near(double a, double b, double tol) { return a > b - tol && a < b + tol; }

std::vector<uint8_t> turn(const std::vector<uint8_t> &p, double deg)
{
    std::vector<uint8_t> out((size_t)S * S * 3 / 2, 7);
    const bool ok = mapturn::disc(p.data(), p.data() + (size_t)W * H, W, W, H, deg, S, out.data(), BG);
    if (!ok) out.clear();
    return out;
}
}  // namespace

int main()
{
    double x = 0, y = 0;
    // a mark 100 px east of the centre (right, on a north-up map)
    const auto east = picture(1, 0, 100);
    {
        const auto o = turn(east, 0);
        check(!o.empty() && spot(o, &x, &y) && near(x, 100, 2) && near(y, 0, 2), "heading 0 (north): east stays right");
    }
    {
        const auto o = turn(east, 90);
        check(!o.empty() && spot(o, &x, &y) && near(x, 0, 2) && near(y, -100, 2), "heading 90 (driving east): east is ahead, up");
    }
    {
        const auto o = turn(east, 270);
        check(!o.empty() && spot(o, &x, &y) && near(x, 0, 2) && near(y, 100, 2), "heading 270 (driving west): east is behind, down");
    }
    // a mark north of the centre while driving south: behind, at the bottom
    {
        const auto o = turn(picture(0, -1, 120), 180);
        check(!o.empty() && spot(o, &x, &y) && near(x, 0, 2) && near(y, 120, 2), "heading 180: north is behind");
    }
    // driving north-east: a mark north-east of the centre is straight ahead
    {
        const auto o = turn(picture(1, -1, 80), 45);
        check(!o.empty() && spot(o, &x, &y) && near(x, 0, 2) && near(y, -80 * 1.41421356, 2), "heading 45: north-east ahead");
    }
    // the corners (outside the disc) are the background, in all three planes; the middle is the picture
    {
        const auto o = turn(east, 33);
        const uint8_t *u = o.data() + S * S, *v = u + S * S / 4;
        check(!o.empty() && o[0] == BG.y && o[S - 1] == BG.y && o[(size_t)S * S - 1] == BG.y && u[0] == BG.u && v[0] == BG.v,
              "outside the disc: the background colour");
        check(!o.empty() && o[(size_t)(S / 2) * S + S / 2] == 60, "inside: the picture");
        // the chroma mark turns with the luma one (U plane, half size)
        double ux = 0, uy = 0, n = 0;
        for (unsigned r = 0; r < S / 2; r++)
            for (unsigned c = 0; c < S / 2; c++)
                if (u[(size_t)r * (S / 2) + c] > 165) { ux += c + 0.5; uy += r + 0.5; n++; }
        const double a = 33 * 3.14159265358979 / 180;
        // east at heading 33: 100 px along (cos 33, -sin 33)
        check(n && near(ux / n - S / 4.0, 50 * std::cos(a), 2) && near(uy / n - S / 4.0, -50 * std::sin(a), 2), "chroma turns with luma");
    }
    // every angle: the disc reads only inside the picture (no crash, the rim's pixels the picture's or blended)
    {
        bool ok = true;
        for (int d = 0; d < 360 && ok; d += 7) ok = !turn(east, d + 0.5).empty();
        check(ok, "every angle in 7-degree steps");
    }
    // sizes it cannot do: refused, the output untouched
    {
        std::vector<uint8_t> out(16, 7);
        const auto p = picture(0, 0, 0);
        check(!mapturn::disc(p.data(), p.data() + W * H, W, W, H, 10, 482, out.data(), BG), "a disc taller than the picture: refused");
        check(!mapturn::disc(p.data(), p.data() + W * H, W, W, H, 10, 101, out.data(), BG), "an odd size: refused");
        check(!mapturn::disc(p.data(), p.data() + W * H, W, W, H, NAN, 100, out.data(), BG) && out[0] == 7, "no heading: refused");
    }
    check(near(mapturn::delta(350, 10), 20, 1e-9) && near(mapturn::delta(10, 350), -20, 1e-9) && near(mapturn::delta(0, 180), 180, 1e-9)
          && near(mapturn::delta(90, 90), 0, 1e-9) && near(mapturn::delta(-720, 1), 1, 1e-9), "the shortest turn");
    if (fails) { std::printf("turn_test: %d failed\n", fails); return 1; }
    std::printf("turn_test: all checks passed\n");
    return 0;
}
