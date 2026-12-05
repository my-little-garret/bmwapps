// SPDX-License-Identifier: GPL-3.0-or-later
/* Host stand-in for src/decoder_msdk.h, for test/map_receiver_test.sh (on the include path ahead
 * of src/). Like the unit's decoder it decodes nothing before an SPS, then gives one picture of the
 * requested size for every access unit with a slice. FAKE_DECODER_INIT_FAIL=1: init fails.
 * FAKE_DECODER_FLOW="dx dy": the picture is a map-like pattern moving dx, dy pixels a second (by the
 * clock, screen y down; "0 30": a bird's-eye view flowing down), else plain grey. */
#ifndef WOC_DECODER_MSDK_H
#define WOC_DECODER_MSDK_H

#include <stddef.h>
#include <stdint.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace woc {

struct VideoFrame {
    uint32_t w, h;
    uint16_t corrupted;
    int64_t pts_ms;
    const uint8_t *y, *uv;
    uint32_t pitch;
};

class Decoder {
public:
    using FrameSink = std::function<void(const VideoFrame &)>;

    bool init(const char *, uint32_t out_w, uint32_t out_h, bool, bool, std::string *err, bool = true)
    {
        if (std::getenv("FAKE_DECODER_INIT_FAIL")) { *err = "fake init failure"; return false; }
        w_ = out_w;
        h_ = out_h;
        y_.assign((size_t)w_ * h_, 16);
        uv_.assign((size_t)w_ * h_ / 2, 128);
        const char *flow = std::getenv("FAKE_DECODER_FLOW");
        flow_ = flow && std::sscanf(flow, "%lf %lf", &fx_, &fy_) == 2;
        t0_ = std::chrono::steady_clock::now();
        return true;
    }

    bool feed(const uint8_t *d, size_t n, const FrameSink &cb, std::string *, bool = false, bool = true, int64_t = -1)
    {
        bool slice = false;
        for (size_t i = 0; i + 4 < n; i++) {
            if (d[i] || d[i + 1] || d[i + 2] != 0 || d[i + 3] != 1) continue;
            const int type = d[i + 4] & 31;
            started_ |= type == 7;
            slice |= type == 1 || type == 5;
        }
        if (started_ && slice) {
            if (flow_) draw();
            VideoFrame f{w_, h_, 0, -1, y_.data(), uv_.data(), w_};
            cb(f);
        }
        return true;
    }

private:
    // blocks (8 greys) on a 24 px grid with roads between, the world moved by the flow so far
    void draw()
    {
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0_).count();
        const int ox = 4000 - (int)(fx_ * t), oy = 4000 - (int)(fy_ * t);
        for (uint32_t y = 0; y < h_; y++)
            for (uint32_t x = 0; x < w_; x++) {
                const int wx = (int)x + ox, wy = (int)y + oy, bx = wx / 24, by = wy / 24;
                uint32_t k = (uint32_t)bx * 0x9E3779B1u + (uint32_t)by * 0x85EBCA77u;
                k ^= k >> 15; k *= 0x2C1B3C6Du; k ^= k >> 12; k *= 0x297A2D39u; k ^= k >> 15;
                y_[(size_t)y * w_ + x] = wx % 24 < 4 || wy % 24 < 4 ? 230 : (uint8_t)(60 + k % 8 * 18);
            }
    }
    bool flow_ = false;
    double fx_ = 0, fy_ = 0;
    std::chrono::steady_clock::time_point t0_;
    uint32_t w_ = 0, h_ = 0;
    bool started_ = false;
    std::vector<uint8_t> y_, uv_;
};

}  // namespace woc

#endif
