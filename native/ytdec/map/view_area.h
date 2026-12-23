// SPDX-License-Identifier: GPL-3.0-or-later
/* Which part of the phone's cluster picture is the map (MyTube 0.1.28, service 0.1.21).
 *
 * Until Maps on cluster 0.17 the phone's cluster stream was the map itself, 1088x480. From 0.18.0 on its
 * CarPlay patch declares view areas: the stream is one 1920x720 picture and the phone draws its map in one
 * area of it at a time, 1088x480 at 0,0 unless an app hosts the map in a layout of its own; the rest stays
 * black (waze-on-cluster README "Map layouts"). Taken whole, the map came out at 57 % of its size in the top
 * left of the split screen's half. The areas are in the files its patch writes from carplay, whole by rename:
 *
 *   layouts/carplay.session   woclayoutsession 1 / pid <carplay's> / gen <...> / area <index> <w> <h> <x> <y>
 *                             <safe w> <safe h> <safe x> <safe y> <id>[,<id>...] ... / end; or "off <why>"
 *                             in place of the areas (then the stream is 1088x480 as before)
 *   layouts/carplay.active    active <seq> <index> <result>: the area last asked of the phone, result 0 taken
 *
 * A phone that connects starts at area 0. The areas count only for a picture of the stream's size, so a
 * stream without them (1088x480, a stock cluster's) is taken whole as it always was. */
#ifndef MYTUBE_MAP_VIEW_AREA_H
#define MYTUBE_MAP_VIEW_AREA_H

#include <stdint.h>
#include <sstream>
#include <string>
#include <vector>

namespace mytube {

struct ViewArea {
    unsigned index = 0;
    uint32_t w = 0, h = 0, x = 0, y = 0;
};

struct ViewSession {
    long pid = 0;                          // the carplay that declared them
    uint32_t stream_w = 1920, stream_h = 720;
    std::vector<ViewArea> areas;           // empty: none declared ("off")
};

// The session file's text. false: not a whole table (*out is untouched).
inline bool parse_view_session(const std::string &text, ViewSession *out)
{
    std::istringstream in(text);
    std::string line, last;
    if (!std::getline(in, line) || line != "woclayoutsession 1") return false;
    ViewSession s;
    bool off = false;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        last = line;
        std::istringstream l(line);
        std::string word;
        l >> word;
        if (word == "pid") {
            if (!(l >> s.pid) || s.pid <= 0) return false;
        } else if (word == "stream") {
            if (!(l >> s.stream_w >> s.stream_h) || s.stream_w > 4096 || s.stream_h > 4096) return false;
        } else if (word == "off") {
            off = true;
        } else if (word == "area") {
            ViewArea a;
            if (!(l >> a.index >> a.w >> a.h >> a.x >> a.y)) return false;
            if (((a.w | a.h | a.x | a.y) & 1) || a.w < 64 || a.h < 32 || (uint64_t)a.x + a.w > s.stream_w ||
                (uint64_t)a.y + a.h > s.stream_h) return false;
            s.areas.push_back(a);
        }
    }
    if (last != "end" || !s.pid || off == !s.areas.empty()) return false;
    *out = s;
    return true;
}

// The active file's area index, or -1 (none, or one the phone did not take).
inline int parse_view_active(const std::string &text)
{
    std::istringstream in(text);
    std::string word;
    uint64_t seq;
    int index, result;
    if (!(in >> word >> seq >> index >> result) || word != "active" || result != 0 || index < 0) return -1;
    return index;
}

// The area the phone draws in: the active one, else its first (index 0). Null: no areas.
inline const ViewArea *view_area(const ViewSession &s, int active)
{
    const ViewArea *first = nullptr;
    for (const ViewArea &a : s.areas) {
        if (active >= 0 && a.index == (unsigned)active) return &a;
        if (a.index == 0) first = &a;
    }
    return first;
}

}  // namespace mytube

#endif
