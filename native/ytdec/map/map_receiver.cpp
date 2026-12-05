// SPDX-License-Identifier: GPL-3.0-or-later
// A second, receive-only AVB subscriber for the central display.
//
// The phone sends SPS, PPS and an IDR only when its cluster stream starts (waze-on-cluster PATCH.md
// "Keyframe cadence"), so this stays joined: a failed join is retried in-process every second, as
// waze-on-cluster's render does, instead of exiting and waiting out a service restart while the
// stream's only keyframes go by. What it sees goes to the app as one status line (state=...), so the
// split screen can say why there is no map: no join yet, no stream from the phone (CarPlay not
// patched for a cluster display), or a stream joined after its start (no keyframe until the phone
// reconnects).
//
// Joined with no packet at all, it joins again after 20 s, then 40, 80 and every 160 s: a receiver made
// before the stream's sender may not see it. Its line also says what else on the unit sees the stream:
// the cluster coding (KI_KOMBI_VARIANT; 9 and 10 stream the cluster map as stock, 7 only with the
// Maps on cluster patch) and waze-on-cluster's own AVB join and packet count (its probe.txt), so a
// phone that sends nothing and a stream only this receiver misses can be told apart on the screen.
//
// Heading-up (0.1.12): the phone draws its cluster map north-up while it guides. When driveview-d's
// map-view file says up=heading (the app's setting, the car's heading from its own position), the
// picture's centre disc is turned so that what lies ahead is up (turn.h) and written as a square
// frame; a new heading is eased in over about half a second, the last picture turned again when no
// new one comes. The picture is decoded at the stream's 1088x480 (no downscale) so the disc keeps
// its detail; north-up writes that whole picture, as before.
//
// Kakao Navi draws a heading-up bird's-eye view when it does not guide; turning that would turn it
// twice. So the receiver also looks at which way the picture moves (motion.h) while the car drives
// straight on a heading away from north, a second at a time: flowing down the screen it is
// heading-up already and is written whole, as the phone sends it; flowing against the heading, or
// standing (the whole route), it is north-up and turned. North-up is assumed until three seconds
// say otherwise, and again whenever the stream starts over.
//
// Filling the half, labels upright (0.1.13): with the app's half in the map-view line (w=, h=: its size on the
// screen), the turned frame is that size, so the renderer's fit fills the half. It is turned about the car's
// mark (marker.h), the car low on the frame so that what lies ahead fills it, else about the middle; magnified
// by the line's zoom (for a 720-pixel-high half, more when that leaves much of the frame where the picture
// does not reach: up to 1.4 times, eased over seconds). The labels are lifted off the picture first and drawn
// again upright where they turn to (labels.h, view.h). That work is done on at most three pictures a second
// (none while the picture stays the same);
// the turn between them is eased on what it made. The bird's-eye view (heading-up already) fills the frame
// too, cropped at its sides. Without w= and h= (an older app): the disc, as before.
#include "avb_source.h"
#include "rtp_h264.h"
#include "decoder_msdk.h"
#include "mgvf.h"
#include "turn.h"
#include "motion.h"
#include "labels.h"
#include "marker.h"
#include "view.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

namespace {
// The paths are the unit's; the host test (test/map_receiver_test.sh) builds with its own.
#ifndef MAP_OUTPUT
#define MAP_OUTPUT "/dev/shm/mgu-video-mytube-map"
#endif
#ifndef MAP_STATUS_DIR
#define MAP_STATUS_DIR "/run/driveview-d"
#endif
// CodingShmApp's coding blocks (waze-on-cluster patch/coding.js) and waze-on-cluster's runtime directory.
#ifndef MAP_CODING
#define MAP_CODING "/dev/shm/rawcodingdata"
#endif
#ifndef MAP_WOC_DIR
#define MAP_WOC_DIR "/run/waze-on-cluster"
#endif
constexpr char output[] = MAP_OUTPUT;
// driveview-d's RuntimeDirectory (root, 0755): the app reads it, only its owner (root) writes it.
constexpr char status_dir[] = MAP_STATUS_DIR;
constexpr char status_file[] = MAP_STATUS_DIR "/map-status";
constexpr char status_tmp[] = MAP_STATUS_DIR "/.map-status.tmp";
// driveview-d's line for this receiver: "up=heading deg=<0-360|-> kmh=<n|->[ w=<W> h=<H> zoom=<z>]" or "up=north"
// (ytd.js mapView)
constexpr char view_file[] = MAP_STATUS_DIR "/map-view";
// the cluster stream's own size (Maps on cluster), decoded without scaling
constexpr unsigned width = 1088, height = 480;
// heading-up: the centre disc as a square frame, as tall as the picture
constexpr unsigned disc_size = height;
// the split screen's background (MyTube's #100d1b) in BT.709 limited range, around the disc
constexpr mapturn::Yuv disc_bg = {29, 134, 129};
// Joined and nothing received: join again after this, doubling up to kRejoinMax (the host test's shorter).
#ifndef MAP_REJOIN_S
#define MAP_REJOIN_S 20
#endif
constexpr auto kRejoin = std::chrono::seconds(MAP_REJOIN_S);
constexpr auto kRejoinMax = std::chrono::seconds(MAP_REJOIN_S * 8);
// A stream is live while packets keep coming; one that resumes after this much silence is a new
// stream, which opens with its SPS.
constexpr auto kSilence = std::chrono::seconds(3);
// Packets this long without an SPS: the stream began before we joined.
constexpr auto kNoKeyframe = std::chrono::seconds(3);
volatile sig_atomic_t stopping = 0;
void stop(int) { stopping = 1; }

// Publish counters to systemd's in-memory unit status. No media or navigation data leaves the process.
void notify(const std::string &status)
{
    const char *path = std::getenv("NOTIFY_SOCKET");
    sockaddr_un addr{};
    if (!path || (*path != '/' && *path != '@')) return;
    size_t len = std::strlen(path);
    if (len >= sizeof(addr.sun_path)) return;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path, len + 1);
    if (*path == '@') addr.sun_path[0] = 0;
    int sock = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (sock < 0) return;
    const std::string message = "STATUS=" + status;
    sendto(sock, message.data(), message.size(), MSG_NOSIGNAL, reinterpret_cast<sockaddr *>(&addr),
           offsetof(sockaddr_un, sun_path) + len + (*path == '/'));
    close(sock);
}

// The same line for the app, replaced whole (rename) so it never reads half of one. Only into
// driveview-d's own root-owned directory; nothing when it is not there (the daemon is not running).
void publish(const std::string &status)
{
    struct stat st;
    if (lstat(status_dir, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) return;
    int fd = open(status_tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return;
    const std::string line = status + "\n";
    const bool ok = write(fd, line.data(), line.size()) == (ssize_t)line.size();
    fchmod(fd, 0644);
    close(fd);
    if (!ok || rename(status_tmp, status_file) != 0) unlink(status_tmp);
}

void report(const std::string &status)
{
    notify(status);
    publish(status);
}

// A small file whole, or empty when it cannot be read.
std::string slurp(const char *path, size_t limit)
{
    std::string out;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return out;
    char buf[4096];
    ssize_t n;
    while (out.size() < limit && (n = read(fd, buf, sizeof buf)) > 0) out.append(buf, static_cast<size_t>(n));
    close(fd);
    return out;
}

// KI_KOMBI_VARIANT: "7", "9", ... or "?" (patch/coding.js: 0x1030 bytes, flags 0x09 at 0x28, the variant
// in bits 1..6 of byte 0x2c + 0x75a).
std::string cluster_coding()
{
    const std::string b = slurp(MAP_CODING, 0x1030 + 1);
    if (b.size() != 0x1030 || (static_cast<uint8_t>(b[0x28]) & 0x0f) != 0x09) return "?";
    return std::to_string((static_cast<uint8_t>(b[0x2c + 0x75a]) & 0x7e) >> 1);
}

// waze-on-cluster's AVB join and the RTP packets it has had: "none" (not running), "nostatus", "joined",
// "joinfail", "avboff" or "other", and its probe.txt "rtp: packets=".
std::string woc_state(uint64_t *packets)
{
    *packets = 0;
    struct stat st;
    if (stat(MAP_WOC_DIR, &st) != 0 || !S_ISDIR(st.st_mode)) return "none";
    const std::string p = slurp(MAP_WOC_DIR "/probe.txt", 16384);
    if (p.empty()) return "nostatus";
    const size_t r = p.find("rtp: packets=");
    if (r != std::string::npos) *packets = std::strtoull(p.c_str() + r + 13, nullptr, 10);
    if (p.compare(0, 12, "avb: joined ") == 0) return "joined";
    if (p.compare(0, 9, "avb: join") == 0) return "joinfail";
    if (p.compare(0, 13, "avb: disabled") == 0) return "avboff";
    return "other";
}

// The map-view line: heading-up or not and the heading (NAN: not known yet). Only from driveview-d's
// own root-owned file, as publish() writes beside it; anything else is north-up.
struct View {
    bool heading = false;
    double deg = NAN;
    double kmh = NAN;   // the car's speed (the picture's way up is told only above kJudgeKmh)
    int W = 0, H = 0;   // the half on the screen (0: an older app, the disc)
    double zoom = 1.8;  // frame pixels per picture pixel for a 720-pixel-high half
    bool fill() const { return W > 0 && H > 0; }
};
// the half's size taken, even, within these
constexpr int kMinSide = 64, kMaxW = 1920, kMaxH = 720;
// the way up told from a second's motion only at this speed or more, the heading steady within kSteadyDeg
constexpr double kJudgeKmh = 20, kSteadyDeg = 8;
View read_view()
{
    View v;
    struct stat st;
    if (lstat(view_file, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() || st.st_size > 200) return v;
    const std::string s = slurp(view_file, 200);
    if (s.compare(0, 10, "up=heading") != 0) return v;
    v.heading = true;
    const size_t d = s.find(" deg=");
    if (d != std::string::npos) {
        char *end = nullptr;
        const double x = std::strtod(s.c_str() + d + 5, &end);
        if (end != s.c_str() + d + 5 && std::isfinite(x) && x >= 0 && x <= 360) v.deg = x;
    }
    const size_t k = s.find(" kmh=");
    if (k != std::string::npos) {
        char *end = nullptr;
        const double x = std::strtod(s.c_str() + k + 5, &end);
        if (end != s.c_str() + k + 5 && std::isfinite(x) && x >= 0 && x < 400) v.kmh = x;
    }
    const auto num = [&](const char *key, double lo, double hi) -> double {
        const size_t at = s.find(key);
        if (at == std::string::npos) return NAN;
        const char *b = s.c_str() + at + std::strlen(key);
        char *end = nullptr;
        const double x = std::strtod(b, &end);
        return end != b && std::isfinite(x) && x >= lo && x <= hi ? x : NAN;
    };
    const double W = num(" w=", kMinSide, kMaxW), H = num(" h=", kMinSide, kMaxH), z = num(" zoom=", 1.0, 3.0);
    if (!std::isnan(W) && !std::isnan(H)) {
        v.W = (int)W & ~1;
        v.H = (int)H & ~1;
    }
    if (!std::isnan(z)) v.zoom = z;
    return v;
}
}

int main()
{
    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    report("state=starting");
    int queue[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, queue) < 0) {
        report("state=queue-failed");
        return 1;
    }
    int capacity = 512 * 1024;
    setsockopt(queue[1], SOL_SOCKET, SO_SNDBUF, &capacity, sizeof capacity);
    woc::AvbSource source;
    woc::RtpH264 rtp;
    woc::Decoder decoder;
    ytdec::Mgvf frames;
    std::string err, warning, joinError;
    using Clock = std::chrono::steady_clock;
    bool joined = false;
    auto nextJoin = Clock::now(), joinedAt = Clock::now();
    auto rejoinAfter = std::chrono::duration_cast<Clock::duration>(kRejoin);
    uint64_t rejoins = 0;
    const auto join = [&]() {
        std::string e;
        joined = source.start("media_transport.avb_streaming.15", [&](const uint8_t *p, size_t n) {
            if (n <= 65535) send(queue[1], p, n, MSG_DONTWAIT | MSG_NOSIGNAL);
        }, &e);
        if (!joined && e != joinError) std::fprintf(stderr, "%s (retrying every second)\n", e.c_str());
        joinError = joined ? std::string() : e;
        nextJoin = Clock::now() + std::chrono::seconds(1);
        joinedAt = Clock::now();
    };
    join();
    bool ready = false, failed = false;
    auto lastFrame = Clock::now(), nextStatus = lastFrame;
    // The live stream: when its first packet came, when the latest did, whether its SPS has.
    Clock::time_point streamStart, lastPacket;
    bool live = false, streamSps = false;
    uint64_t frameCount = 0, decodeErrors = 0;
    bool sps = false, pps = false, idr = false;
    std::string lastStatus, coding = cluster_coding(), woc;
    uint64_t wocPackets = 0;
    auto nextProbe = Clock::now();
    const char *failure = "poll-failed";
    // the last picture (NV12, dense), turned again while a new heading eases in
    std::vector<uint8_t> last((size_t)width * height * 3 / 2);
    bool haveLast = false;
    View view;
    double shown = 0;                 // the heading the frame on screen is turned by
    // which way up the phone draws it (motion.h): thumbs of the last picture a second ago and now
    mapmotion::Orient orient;
    mapmotion::Thumb prevT, prevQ, curT, curQ;
    bool havePrev = false;
    double prevDeg = NAN;
    auto prevAt = Clock::now();
    uint64_t judged = 0;              // seconds of motion told (the status line's, with the verdict)
    // turned: heading-up wanted and the phone's picture north-up
    const auto turned = [&]() { return view.heading && orient.north(); };
    // filling the half (the app said its size): turned, or the bird's-eye view cropped to it
    const auto filled = [&]() { return view.heading && view.fill(); };
    auto nextView = Clock::now(), lastTurn = Clock::now(), lastStep = Clock::now();
    // the picture made ready for the filled, turned frame (labels.h): as sent and with its labels erased, the
    // labels, the car's mark; at most every kPrep, and only when the picture changed (a sample of its luma)
    constexpr auto kPrep = std::chrono::milliseconds(300);
    uint64_t preparedSum = 0;
    const auto checksum = [&]() {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < (size_t)width * height; i += 61) h = (h ^ last[i]) * 1099511628211ull;
        return h;
    };
    std::vector<uint8_t> porig(last.size()), pbg(last.size());
    maplabel::Scene scene;
    maplabel::Work work;
    mapmarker::Track mark;
    bool prepared = false;
    auto lastPrep = Clock::now() - std::chrono::seconds(1);
    const auto seconds = [](Clock::time_point t) { return std::chrono::duration<double>(t.time_since_epoch()).count(); };
    const auto prepare = [&](Clock::time_point now) {
        std::memcpy(porig.data(), last.data(), last.size());
        const uint8_t *y = porig.data(), *uv = y + (size_t)width * height;
        double mx = 0, my = 0, mr = 0;
        const bool seen = mapmarker::find(y, uv, width, width, height, &mx, &my, &mr);
        mark.see(seen, mx, my, seconds(now));
        const double avoid[3] = {mx, my, mr};
        maplabel::find(y, uv, width, width, height, scene, work, seen ? avoid : nullptr);
        std::memcpy(pbg.data(), porig.data(), porig.size());
        maplabel::erase(pbg.data(), pbg.data() + (size_t)width * height, width, width, height, scene, work);
        prepared = true;
        lastPrep = now;
    };
    // the turned frame's pose, eased towards its target: the car's mark low on the frame, else the middle
    struct { double cx, cy, ay, zoom; bool set; } pose = {0, 0, 0, 0, false};
    size_t placed = 0;
    std::vector<mapview::Rect> rects;
    const auto target = [&](Clock::time_point now, double deg) {
        mapview::Pose p;
        const bool car = mark.have(seconds(now));
        p.deg = deg;
        p.cx = car ? mark.x() : width / 2.0;
        p.cy = car ? mark.y() : height / 2.0;
        p.ax = view.W / 2.0;
        p.ay = view.H * (car ? 0.64 : 0.5);
        const double lo = view.zoom * view.H / 720.0;
        p.zoom = mapview::fit_zoom(p, width, height, view.W, view.H, lo, lo * 1.4, 0.88);
        return p;
    };
    // eases the pose a step of dt seconds; true when it moved enough to be drawn again
    const auto ease = [&](Clock::time_point now, double dt) {
        const mapview::Pose t = target(now, shown);
        if (!pose.set) { pose = {t.cx, t.cy, t.ay, t.zoom, true}; return true; }
        const double k = std::min(1.0, dt / 0.5), kz = std::min(1.0, dt / 1.5);
        const double cx = pose.cx + (t.cx - pose.cx) * k, cy = pose.cy + (t.cy - pose.cy) * k;
        const double ay = pose.ay + (t.ay - pose.ay) * k, zoom = pose.zoom + (t.zoom - pose.zoom) * kz;
        const bool moved = std::fabs(cx - pose.cx) * zoom > 0.3 || std::fabs(cy - pose.cy) * zoom > 0.3 ||
                           std::fabs(ay - pose.ay) > 0.3 || std::fabs(zoom - pose.zoom) * view.H > 0.3;
        pose = {cx, cy, ay, zoom, true};
        return moved;
    };
    // the frame file from the last picture: north-up the whole picture; heading-up the turned frame (filling the
    // half, labels upright) or, from an older app, the turned disc; the bird's-eye view cropped to the half
    const auto render = [&]() {
        const bool fill = filled();
        const uint32_t w = fill ? (uint32_t)view.W : turned() ? disc_size : width;
        const uint32_t h = fill ? (uint32_t)view.H : turned() ? disc_size : height;
        if (!ready) {
            if (!frames.open(output, w, h, 3, &err, &warning)) { failure = "output-failed"; failed = true; return; }
        } else if ((frames.w() != w || frames.h() != h) && !frames.resize(w, h, &err)) {
            failure = "output-failed";
            failed = true;
            return;
        }
        const uint8_t *y = last.data(), *uv = y + (size_t)width * height;
        if (fill && turned()) {
            if (!prepared) prepare(Clock::now());
            if (!pose.set) ease(Clock::now(), 0);
            mapview::Pose p;
            p.deg = shown;
            p.cx = pose.cx;
            p.cy = pose.cy;
            p.ax = view.W / 2.0;
            p.ay = pose.ay;
            p.zoom = pose.zoom;
            p.lzoom = std::max(0.75, std::min(1.6, pose.zoom * 0.7));
            mapview::render(pbg.data(), porig.data(), width, width, height, scene, p, view.W, view.H, frames.begin(), &rects);
            placed = rects.size();
        } else if (fill) {
            // heading-up already: the picture cropped to the half's shape, as large as it fills it
            maplabel::Scene none;
            mapview::Pose p;
            p.cx = width / 2.0;
            p.cy = height / 2.0;
            p.ax = view.W / 2.0;
            p.ay = view.H / 2.0;
            p.zoom = p.lzoom = std::max((double)view.W / width, (double)view.H / height);
            mapview::render(y, y, width, width, height, none, p, view.W, view.H, frames.begin());
        } else if (turned()) mapturn::disc(y, uv, width, width, height, shown, disc_size, frames.begin(), disc_bg);
        else ytdec::nv12_to_i420(y, uv, width, width, height, frames.begin());
        frames.commit();
        ready = true;
        lastTurn = Clock::now();
    };
    const auto picture = [&](const woc::VideoFrame &f) {
        if (!f.y || !f.uv || f.w != width || f.h != height) return;
        uint8_t *y = last.data(), *uv = y + (size_t)width * height;
        for (unsigned r = 0; r < height; r++) std::memcpy(y + (size_t)r * width, f.y + (size_t)r * f.pitch, width);
        for (unsigned r = 0; r < height / 2; r++) std::memcpy(uv + (size_t)r * width, f.uv + (size_t)r * f.pitch, width);
        haveLast = true;
        // a second on: how the picture moved since, told only driving straight, fast enough, off north
        const auto now = Clock::now();
        if (view.heading && now - prevAt >= std::chrono::seconds(1)) {
            mapmotion::thumb(y, width, width, height, curT);
            mapmotion::half(curT, curQ);
            const bool steady = havePrev && now - prevAt <= std::chrono::milliseconds(1600) && std::isfinite(view.deg) &&
                                std::isfinite(prevDeg) && std::fabs(mapturn::delta(prevDeg, view.deg)) < kSteadyDeg &&
                                std::isfinite(view.kmh) && view.kmh >= kJudgeKmh;
            if (steady) {
                const int v = mapmotion::judge(mapmotion::match(prevT, curT, prevQ, curQ), view.deg);
                if (v) judged++;
                const bool was = orient.north();
                orient.vote(v);
                if (orient.north() != was) {
                    std::fprintf(stderr, "mytube-map: the phone's map is %s\n", orient.north() ? "north-up: turned" : "heading-up: shown as sent");
                    if (orient.north()) shown = view.deg;   // the disc comes back at the heading
                }
            }
            std::swap(prevT, curT);
            std::swap(prevQ, curQ);
            havePrev = true;
            prevAt = now;
            prevDeg = view.deg;
        }
        // turned and filling the half: drawn again only once a changed picture is made ready anew (steer() eases
        // between)
        if (filled() && turned()) {
            if (!prepared || (now - lastPrep >= kPrep && checksum() != preparedSum)) {
                preparedSum = checksum();
                prepare(now);
                ease(now, std::chrono::duration<double>(now - lastStep).count());
                render();
            }
        } else render();
        if (failed) return;
        ++frameCount;
        lastFrame = Clock::now();
    };
    // the view file, 4 times a second; a new heading eased in at up to 30 frames a second
    const auto steer = [&](Clock::time_point now) {
        if (now >= nextView) {
            const View v = read_view();
            const bool modeChanged = v.heading != view.heading;
            const bool sized = v.W != view.W || v.H != view.H || v.zoom != view.zoom;
            if (modeChanged) havePrev = false;   // the motion told afresh
            // a fresh disc, or the first heading known, starts at the heading (no swing in from north)
            const bool snap = v.heading && !std::isnan(v.deg) && (modeChanged || std::isnan(view.deg));
            if (snap) shown = v.deg;
            else if (modeChanged && v.heading) shown = 0;
            view = v;
            if (modeChanged || sized) pose.set = false;   // a new frame: its pose taken at once
            nextView = now + std::chrono::milliseconds(250);
            if ((modeChanged || snap || sized) && haveLast && ready) render();
        }
        if (!turned() || !haveLast || !ready) { lastStep = now; return false; }
        const bool fill = filled();
        // filled: drawn at most 20 times a second (its frame costs more), the disc 30
        const auto step = std::chrono::milliseconds(fill ? 50 : 33);
        const double want = std::isnan(view.deg) ? shown : view.deg, d = mapturn::delta(shown, want);
        if (std::fabs(d) < 0.2 && !fill) { lastStep = now; return false; }
        if (now - lastStep < step) return true;
        // eased by the time since the last step, whatever drew the frames in between (new pictures do)
        const double dt = std::min(0.2, std::chrono::duration<double>(now - lastStep).count());
        lastStep = now;
        const bool turning = std::fabs(d) >= 0.2;
        if (turning) {
            shown += std::fabs(d) < 1 ? d : d * std::min(1.0, dt / 0.15);
            shown = std::fmod(shown + 360.0, 360.0);
        }
        const bool moved = fill && ease(now, dt);
        if ((turning || moved) && now - lastTurn >= step - std::chrono::milliseconds(3)) render();
        return turning || moved;
    };
    // Bound a malformed or incomplete access unit, including repeated parameter sets.
    std::vector<uint8_t> au;
    bool drop = false, initialized = false;
    const auto nal = [&](const uint8_t *p, size_t n, bool end) {
        if (!end) {
            const auto type = p[0] & 31;
            sps |= type == 7;
            streamSps |= type == 7;
            pps |= type == 8;
            idr |= type == 5;
            if (au.size() + n + 4 > woc::RtpH264::kMaxFuBytes) drop = true;
            if (!drop) {
                au.insert(au.end(), {0, 0, 0, 1});
                au.insert(au.end(), p, p + n);
            }
            return;
        }
        if (!drop && !au.empty()) {
            if (!initialized) initialized = decoder.init("/dev/dri/renderD128", width, height, false, false, &err, false);
            if (!initialized) { failure = "decoder-init-failed"; failed = true; }
            else if (!decoder.feed(au.data(), au.size(), picture, &err, true)) {
                ++decodeErrors;
                static auto lastWarning = Clock::now() - std::chrono::minutes(1);
                if (Clock::now() - lastWarning >= std::chrono::minutes(1)) {
                    std::fprintf(stderr, "map decode: %s\n", err.c_str());
                    lastWarning = Clock::now();
                }
            }
        }
        au.clear();
        drop = false;
    };
    pollfd fd = {queue[0], POLLIN, 0};
    uint8_t packet[65536];
    bool turning = false;
    while (!stopping && !failed) {
        int r = poll(&fd, 1, rtp.has_open_vcl_au() ? 15 : turning ? 33 : 250);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 || fd.revents & (POLLERR | POLLHUP | POLLNVAL)) { failed = true; break; }
        auto now = Clock::now();
        if (r == 0) rtp.flush_au(nal);
        else {
            ssize_t n = recv(queue[0], packet, sizeof packet, 0);
            if (n > 0) {
                if (!live || now - lastPacket >= kSilence) {
                    // A new stream (or the first we see): it should open with its SPS.
                    live = true;
                    streamStart = now;
                    streamSps = false;
                }
                lastPacket = now;
                rtp.push(packet, static_cast<size_t>(n), nal);
            }
        }
        now = Clock::now();
        turning = steer(now);
        if (failed) break;
        if (!joined && now >= nextJoin) join();
        if (joined && source.packets() == 0 && now - joinedAt >= rejoinAfter) {
            // Nothing since this join: make the receiver again.
            source.stop();
            joined = false;
            ++rejoins;
            std::fprintf(stderr, "avb: no packet in %lld s, joining again\n",
                         static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(rejoinAfter).count()));
            rejoinAfter = std::min(rejoinAfter * 2, std::chrono::duration_cast<Clock::duration>(kRejoinMax));
            join();
        }
        if (now >= nextProbe) {
            if (coding == "?") coding = cluster_coding();
            woc = woc_state(&wocPackets);
            nextProbe = now + std::chrono::seconds(5);
        }
        if (live && now - lastPacket >= kSilence) live = false;
        if (ready && now - lastFrame > std::chrono::seconds(10)) {
            // Never leave an outdated location on screen after the phone goes away.
            frames.close();
            unlink(output);
            ready = false;
            haveLast = false;
            havePrev = false;
            orient.reset();   // a new stream: north-up assumed again
            mark.reset();
            prepared = false;
            pose.set = false;
        }
        if (now >= nextStatus || failed) {
            const char *state = !joined ? "joining"
                : ready ? "showing"
                : !live ? "no-stream"
                : !streamSps && now - streamStart >= kNoKeyframe ? "no-keyframe"
                : "decoding";
            std::string status = std::string("state=") + state + " packets=" + std::to_string(source.packets()) +
                " nal=" + std::to_string(rtp.stats().nals) + " sps=" + std::to_string(sps) +
                " pps=" + std::to_string(pps) + " idr=" + std::to_string(idr) +
                " frames=" + std::to_string(frameCount) + " errors=" + std::to_string(decodeErrors) +
                " rejoins=" + std::to_string(rejoins) + " ki=" + coding + " woc=" + woc +
                " wocpk=" + std::to_string(wocPackets) +
                (view.heading ? " up=heading deg=" + (std::isnan(view.deg) ? std::string("-") : std::to_string((int)std::lround(shown) % 360)) +
                                    " pic=" + (orient.north() ? "north" : "ahead") + " told=" + std::to_string(judged) +
                                    (view.fill() ? " fill=" + std::to_string(view.W) + "x" + std::to_string(view.H) +
                                                       " car=" + (mark.have(seconds(now)) ? "1" : "0") + " lbl=" + std::to_string(placed)
                                                 : std::string())
                              : std::string(" up=north"));
            if (status != lastStatus) { report(status); lastStatus = status; }
            // the daemon's directory came (or came back) after the line was written: write it again
            else if (access(status_file, F_OK) != 0) publish(status);
            nextStatus = now + std::chrono::seconds(1);
        }
    }
    if (failed) report(std::string("state=") + failure);
    source.stop();
    if (ready) unlink(output);
    close(queue[0]);
    close(queue[1]);
    if (failed) std::fprintf(stderr, "map receiver stopped: %s\n", err.c_str());
    return failed ? 1 : 0;
}
