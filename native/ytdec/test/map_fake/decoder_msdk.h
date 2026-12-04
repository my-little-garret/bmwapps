// SPDX-License-Identifier: GPL-3.0-or-later
/* Host stand-in for src/decoder_msdk.h, for test/map_receiver_test.sh (on the include path ahead
 * of src/). Like the unit's decoder it decodes nothing before an SPS, then gives one picture of the
 * requested size for every access unit with a slice. FAKE_DECODER_INIT_FAIL=1: init fails. */
#ifndef WOC_DECODER_MSDK_H
#define WOC_DECODER_MSDK_H

#include <stddef.h>
#include <stdint.h>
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
            VideoFrame f{w_, h_, 0, -1, y_.data(), uv_.data(), w_};
            cb(f);
        }
        return true;
    }

private:
    uint32_t w_ = 0, h_ = 0;
    bool started_ = false;
    std::vector<uint8_t> y_, uv_;
};

}  // namespace woc

#endif
