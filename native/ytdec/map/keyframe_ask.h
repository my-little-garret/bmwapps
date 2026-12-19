// SPDX-License-Identifier: GPL-3.0-or-later
/* When the map receiver asks the phone for a keyframe (MyTube 0.1.26, service 0.1.20).
 *
 * The phone sends SPS, PPS and an IDR only when its cluster stream starts (waze-on-cluster PATCH.md
 * "Keyframe cadence"). A lost packet leaves smudges until the phone codes those areas again (on a still
 * map: never), and a receiver started after the stream's start decodes nothing. Maps on cluster 0.16.10+
 * has carplay ask the phone for a keyframe when a request is written to /run/waze-on-cluster/keyframe/request
 * (its render makes that folder; carplay's hook calls ForceKeyframe at most once every 1.5 s). This
 * receiver writes one too, while its picture needs one:
 *
 *   - a loss (a gap in the RTP sequence numbers) since the last IDR, kSettleMs on (a new stream's own
 *     jump is followed by its IDR at once), or
 *   - no SPS seen at all kStartMs after packets began (joined after the stream's start).
 *
 * The first request goes at once, the next 2, 4 and 8 s after the one before, then one every 15 s while
 * it is still needed (each costs the phone about a second of heavy frames). A need that comes back
 * within kCarryMs of the last one ending keeps its spacing, so a picture that keeps breaking up does
 * not bring the requests back to every 2 s. The same spacing as waze-on-cluster's keyframe_ask.h. */
#ifndef MYTUBE_MAP_KEYFRAME_ASK_H
#define MYTUBE_MAP_KEYFRAME_ASK_H

#include <stdint.h>

namespace mytube {

class KeyframeAsk {
public:
    static const int64_t kSettleMs = 500, kStartMs = 1000, kCarryMs = 60000;

    static int64_t spacing(unsigned step) { return step == 0 ? 2000 : step == 1 ? 4000 : step == 2 ? 8000 : 15000; }

    /* need: the picture needs a keyframe now. true: write a request now. */
    bool sample(int64_t now, bool need)
    {
        if (!need) {
            if (open_) { open_ = false; endedAt_ = now; }
            return false;
        }
        if (!open_) {
            open_ = true;
            if (!asked_ || now - endedAt_ >= kCarryMs) { step_ = 0; next_ = now; }
        }
        if (now < next_) return false;
        asked_ = true;
        ++count_;
        next_ = now + spacing(step_);
        if (step_ < 3) ++step_;
        return true;
    }

    uint64_t count() const { return count_; }

private:
    bool open_ = false, asked_ = false;
    unsigned step_ = 0;
    int64_t next_ = 0, endedAt_ = 0;
    uint64_t count_ = 0;
};

}  // namespace mytube

#endif
