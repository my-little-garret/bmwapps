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
// MyTube 0.1.26 (service 0.1.20): the packets wait in a queue of about 4 s (packet_queue.h), not a
// socketpair that held a fifth of a second, so a decode held up while the movie's decoder restarts on
// the same GPU loses nothing; a loss, or a join after the stream's start, asks the phone for a keyframe
// through Maps on cluster's CarPlay hook (keyframe_ask.h), so smudges clear and a late join shows the map
// without a reconnect. The line adds the losses (lost= packets missing by sequence number, drop= of them
// dropped by the queue), the requests (kf=, off: no request folder) and what Maps on cluster's own map
// on the cluster does (wocmap= its state, wocwhy= why, from its status.json; wocver= its version).
//
// MyTube 0.1.28 (service 0.1.21): with Maps on cluster 0.18.0+ the phone's picture is 1920x720 and the map
// one area of it (view_area.h): that area alone is taken, wherever it is and whenever it changes. The line
// adds src= (the phone's picture) and view= (the map in it, <w>x<h>-<x>-<y>, or whole). The keyframe
// request reaches the phone at last: its folder is Maps on cluster's service account's (hmi_5000), and
// 0.1.26 took only root's.
#include "avb_source.h"
#include "rtp_h264.h"
#include "decoder_msdk.h"
#include "mgvf.h"
#include "packet_queue.h"
#include "keyframe_ask.h"
#include "view_area.h"

#include <algorithm>
#include <chrono>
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
// Maps on cluster 0.16.10+: the folder its render makes, which carplay's hook watches for a request.
#ifndef MAP_KEYFRAME_DIR
#define MAP_KEYFRAME_DIR MAP_WOC_DIR "/keyframe"
#endif
// Maps on cluster 0.18.0+: the areas its CarPlay patch declared to the phone, and the active one (view_area.h).
#ifndef MAP_LAYOUT_DIR
#define MAP_LAYOUT_DIR MAP_WOC_DIR "/layouts"
#endif
#ifndef MAP_PROC
#define MAP_PROC "/proc"
#endif
#ifndef MAP_WOC_COMPONENT
#define MAP_WOC_COMPONENT "/var/opt/waze-on-cluster/current/component.json"
#endif
constexpr char output[] = MAP_OUTPUT;
// driveview-d's RuntimeDirectory (root, 0755): the app reads it, only its owner (root) writes it.
constexpr char status_dir[] = MAP_STATUS_DIR;
constexpr char status_file[] = MAP_STATUS_DIR "/map-status";
constexpr char status_tmp[] = MAP_STATUS_DIR "/.map-status.tmp";
constexpr unsigned width = 816, height = 360;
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

// A string value of a top-level key ("key": "value", spaces allowed around the colon: status.json has
// none, a component.json has them), up to the next quote (no escaped quote matters here), or "".
std::string json_str(const std::string &j, const char *key)
{
    const std::string k = std::string("\"") + key + "\"";
    for (size_t a = j.find(k); a != std::string::npos; a = j.find(k, a + 1)) {
        size_t i = a + k.size();
        while (i < j.size() && (j[i] == ' ' || j[i] == '\t')) ++i;
        if (i >= j.size() || j[i] != ':') continue;
        ++i;
        while (i < j.size() && (j[i] == ' ' || j[i] == '\t')) ++i;
        if (i >= j.size() || j[i] != '"') continue;
        const size_t b = j.find('"', i + 1);
        return b == std::string::npos ? "" : j.substr(i + 1, b - i - 1);
    }
    return "";
}

// What Maps on cluster does with the map on the cluster, from its status.json (main.cpp status_line,
// map_feed.cpp status): its state (showing, idle, starting, frozen, error, off; "none": no file) and why
// as a code (its reason is free text): bmw-route (BMW's own route takes the map off), cluster-off (the
// app's cluster switch), alert, stock-slot, app-slot (the slot held by a warning, the stock map, another
// app), frozen, host-hidden (an app that hosts the map hides it), lost (its stream lost), waiting (a blank
// picture: no navigation view yet), no-renderer, none (no reason given) or other.
std::string woc_map(std::string *why)
{
    const std::string j = slurp(MAP_WOC_DIR "/status.json", 8192);
    *why = "none";
    if (j.empty()) return "none";
    std::string state = json_str(j, "state");
    bool ok = !state.empty() && state.size() <= 16;
    for (char c : state) ok = ok && c >= 'a' && c <= 'z';
    if (!ok) return "?";
    const std::string r = json_str(j, "reason");
    const auto has = [&](const char *s) { return r.find(s) != std::string::npos; };
    if (j.find("\"bmw_route\":1") != std::string::npos) *why = "bmw-route";
    else if (j.find("\"cluster\":0") != std::string::npos) *why = "cluster-off";
    else if (r.empty()) *why = "none";
    else if (has("alert")) *why = "alert";
    else if (has("stock map")) *why = "stock-slot";
    else if (has("another app")) *why = "app-slot";
    else if (has("froze")) *why = "frozen";
    else if (has("hidden by the app")) *why = "host-hidden";
    else if (has("lost") || has("Lost")) *why = "lost";
    else if (has("renderer")) *why = "no-renderer";
    else if (has("aiting")) *why = "waiting";
    else *why = "other";
    return state;
}

// Maps on cluster's version (its component.json), or "?".
std::string woc_version()
{
    const std::string j = slurp(MAP_WOC_COMPONENT, 16384);
    const std::string v = json_str(j, "version");
    bool ok = !v.empty() && v.size() <= 16;
    for (char c : v) ok = ok && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '.' || c == '-');
    return ok ? v : "?";
}

// The keyframe request's folder, opened, or -1: a real folder of root's or of the account Maps on cluster's
// service runs as (hmi_5000: the owner of its runtime directory, which systemd makes), not writable by others.
int open_keyframe_folder()
{
    struct stat run, st;
    if (lstat(MAP_WOC_DIR, &run) != 0 || !S_ISDIR(run.st_mode)) return -1;
    const int dir = open(MAP_KEYFRAME_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return -1;
    if (fstat(dir, &st) == 0 && (st.st_uid == geteuid() || st.st_uid == run.st_uid) && !(st.st_mode & S_IWOTH)) return dir;
    close(dir);
    return -1;
}

bool keyframe_folder()
{
    const int dir = open_keyframe_folder();
    if (dir >= 0) close(dir);
    return dir >= 0;
}

// A request carplay's hook reads ("keyframe <seq>"), written whole and renamed into place as Maps on
// cluster's render writes its own (keyframe_ask.cpp write_request), from a temporary name of our own.
// MyTube's numbers start at 900000001, so carplay's journal tells them from the render's.
// The folder is another account's, so the file is made new in the opened folder: nothing put there is followed.
bool ask_keyframe(uint64_t seq, std::string *err)
{
    static const char tmp[] = ".mytube-request.tmp";
    const int dir = open_keyframe_folder();
    if (dir < 0) { *err = "no folder " MAP_KEYFRAME_DIR; return false; }
    const std::string text = "keyframe " + std::to_string(900000000ULL + seq) + "\n";
    unlinkat(dir, tmp, 0);
    const int fd = openat(dir, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    bool ok = fd >= 0 && fchmod(fd, 0644) == 0 && write(fd, text.data(), text.size()) == (ssize_t)text.size();
    if (!ok) *err = std::string(tmp) + ": " + std::strerror(errno);
    if (fd >= 0 && close(fd) != 0 && ok) { *err = std::string(tmp) + ": " + std::strerror(errno); ok = false; }
    if (ok && renameat(dir, tmp, dir, "request") != 0) { *err = std::string("request: ") + std::strerror(errno); ok = false; }
    if (!ok && fd >= 0) unlinkat(dir, tmp, 0);
    close(dir);
    return ok;
}

// The part of the phone's picture its map is in (view_area.h), from the files Maps on cluster's CarPlay patch
// writes; each read again only when it is another file.
class MapView {
public:
    void look()
    {
        std::string text;
        if (changed(MAP_LAYOUT_DIR "/carplay.session", &session_stamp_, &text)) {
            mytube::ViewSession s;
            if (mytube::parse_view_session(text, &s)) session_ = s;
        }
        if (changed(MAP_LAYOUT_DIR "/carplay.active", &active_stamp_, &text)) active_ = mytube::parse_view_active(text);
        // the areas are the carplay's that declared them, while it runs (the files may go before it does)
        const mytube::ViewArea *a = runs() ? mytube::view_area(session_, active_) : nullptr;
        woc::SourceArea now;
        if (a) {
            now.seq_w = session_.stream_w, now.seq_h = session_.stream_h;
            now.x = a->x, now.y = a->y, now.w = a->w, now.h = a->h;
        }
        area_ = now;
    }
    const woc::SourceArea &area() const { return area_; }

private:
    struct Stamp {
        ino_t ino = 0;
        off_t size = -1;
        int64_t ns = 0;
        bool operator==(const Stamp &o) const { return ino == o.ino && size == o.size && ns == o.ns; }
    };
    static bool changed(const char *path, Stamp *last, std::string *text)
    {
        struct stat st;
        if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
        Stamp now;
        now.ino = st.st_ino, now.size = st.st_size;
        now.ns = (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
        if (now == *last) return false;
        *last = now;
        *text = slurp(path, 4u << 20);
        return true;
    }
    bool runs() const
    {
        return session_.pid > 0 && slurp((MAP_PROC "/" + std::to_string(session_.pid) + "/comm").c_str(), 64) == "carplay\n";
    }
    mytube::ViewSession session_;
    int active_ = -1;
    Stamp session_stamp_, active_stamp_;
    woc::SourceArea area_;
};
}

int main()
{
    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    report("state=starting");
    mytube::PacketQueue queue;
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
            if (n <= 65535) queue.push(p, n);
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
    std::string lastStatus, coding = cluster_coding(), woc, wocMap = "none", wocWhy = "none", wocVer = "?";
    uint64_t wocPackets = 0;
    auto nextProbe = Clock::now();
    const char *failure = "poll-failed";
    // A loss since the last keyframe (keyframe_ask.h): from when, and the requests it led to.
    bool damaged = false, kfFolder = keyframe_folder();
    Clock::time_point damagedAt;
    mytube::KeyframeAsk keyframes;
    MapView view;
    auto nextView = Clock::now();
    std::string saidView;
    const auto lookView = [&]() {
        nextView = Clock::now() + std::chrono::milliseconds(500);
        view.look();   // (the decoder gets it with each access unit)
    };
    const auto t0 = Clock::now();
    const auto msOf = [&](Clock::time_point t) { return (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(t - t0).count(); };
    uint64_t lostPackets = 0;
    bool firstOfStream = false;
    rtp.on_gap = [&](const woc::RtpH264::Gap &g) {
        if (firstOfStream) return;   // a new stream's numbers (after silence: the phone again), not a loss
        lostPackets += g.lost;
        if (!damaged) damagedAt = Clock::now();
        damaged = true;
        static auto lastSaid = Clock::now() - std::chrono::minutes(1);
        if (Clock::now() - lastSaid >= std::chrono::seconds(10)) {
            std::fprintf(stderr, "map: %u packets lost (expected %u, got %u)\n", g.lost, g.expected, g.got);
            lastSaid = Clock::now();
        }
    };
    const auto picture = [&](const woc::VideoFrame &f) {
        if (!f.y || !f.uv || f.w != width || f.h != height) return;
        if (!ready && !frames.open(output, width, height, 3, &err, &warning)) {
            failure = "output-failed";
            failed = true;
            return;
        }
        ytdec::nv12_to_i420(f.y, f.uv, f.pitch, width, height, frames.begin());
        frames.commit();
        ++frameCount;
        ready = true;
        lastFrame = Clock::now();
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
            if (type == 7) lookView();        // a new stream: its areas before its first picture
            if (type == 5) damaged = false;   // a keyframe: whatever a loss smudged is drawn again
            if (au.size() + n + 4 > woc::RtpH264::kMaxFuBytes) drop = true;
            if (!drop) {
                au.insert(au.end(), {0, 0, 0, 1});
                au.insert(au.end(), p, p + n);
            }
            return;
        }
        if (!drop && !au.empty()) {
            if (!initialized) initialized = decoder.init("/dev/dri/renderD128", width, height, false, false, &err, false);
            if (initialized) decoder.set_area(view.area());
            if (!initialized) { failure = "decoder-init-failed"; failed = true; }
            else if (!decoder.feed(au.data(), au.size(), picture, &err, true)) {
                ++decodeErrors;
                static auto lastWarning = Clock::now() - std::chrono::minutes(1);
                if (Clock::now() - lastWarning >= std::chrono::minutes(1)) {
                    std::fprintf(stderr, "map decode: %s\n", err.c_str());
                    lastWarning = Clock::now();
                }
            }
            // the decoder gave the sequence up: it waits for the next SPS, so for a keyframe
            if (initialized && !failed && streamSps && !decoder.decoding() && !damaged) {
                damaged = true;
                damagedAt = Clock::now();
            }
        }
        au.clear();
        drop = false;
    };
    std::vector<uint8_t> packet;
    std::string kfError;
    while (!stopping && !failed) {
        const bool got = queue.pop(&packet, rtp.has_open_vcl_au() ? 15 : joined ? 500 : 250);
        auto now = Clock::now();
        if (!got) rtp.flush_au(nal);
        else if (!packet.empty()) {
            firstOfStream = !live || now - lastPacket >= kSilence;
            if (firstOfStream) {
                // A new stream (or the first we see): it should open with its SPS.
                live = true;
                streamStart = now;
                streamSps = false;
            }
            lastPacket = now;
            rtp.push(packet.data(), packet.size(), nal);
            firstOfStream = false;
        }
        now = Clock::now();
        if (now >= nextView) lookView();
        // A keyframe from the phone while the picture needs one: after a loss (settled: a new stream's
        // jump comes with its IDR), or when no SPS came at all (joined after the stream's start).
        if (got || now >= nextStatus) {
            const bool need = live && kfFolder &&
                ((damaged && now - damagedAt >= std::chrono::milliseconds(mytube::KeyframeAsk::kSettleMs)) ||
                 (!sps && now - streamStart >= std::chrono::milliseconds(mytube::KeyframeAsk::kStartMs)));
            if (keyframes.sample(msOf(now), need)) {
                if (ask_keyframe(keyframes.count(), &kfError))
                    std::fprintf(stderr, "map: asked the phone for a keyframe (%llu, %s)\n", (unsigned long long)keyframes.count(),
                                 !sps ? "no stream start seen" : "after a loss");
                else
                    std::fprintf(stderr, "map: the keyframe request could not be written: %s\n", kfError.c_str());
            }
        }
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
            wocMap = woc_map(&wocWhy);
            wocVer = woc == "none" ? "?" : woc_version();
            kfFolder = keyframe_folder();
            nextProbe = now + std::chrono::seconds(5);
        }
        if (live && now - lastPacket >= kSilence) live = false;
        if (ready && now - lastFrame > std::chrono::seconds(10)) {
            // Never leave an outdated location on screen after the phone goes away.
            frames.close();
            unlink(output);
            ready = false;
        }
        if (now >= nextStatus || failed) {
            const char *state = !joined ? "joining"
                : ready ? "showing"
                : !live ? "no-stream"
                : !streamSps && now - streamStart >= kNoKeyframe ? "no-keyframe"
                : "decoding";
            const uint32_t sw = decoder.source_w(), sh = decoder.source_h();
            const woc::SourceArea &a = view.area();
            const std::string src = sw ? std::to_string(sw) + "x" + std::to_string(sh) : "?";
            const std::string part = !sw ? "?" : !a.applies(sw, sh) ? "whole"
                : std::to_string(a.w) + "x" + std::to_string(a.h) + "-" + std::to_string(a.x) + "-" + std::to_string(a.y);
            if (sw && src + part != saidView) {
                std::fprintf(stderr, "map: the phone's picture %s, the map in it %s\n", src.c_str(), part.c_str());
                saidView = src + part;
            }
            std::string status = std::string("state=") + state + " packets=" + std::to_string(source.packets()) +
                " nal=" + std::to_string(rtp.stats().nals) + " sps=" + std::to_string(sps) +
                " pps=" + std::to_string(pps) + " idr=" + std::to_string(idr) +
                " frames=" + std::to_string(frameCount) + " errors=" + std::to_string(decodeErrors) +
                " rejoins=" + std::to_string(rejoins) + " ki=" + coding + " woc=" + woc +
                " wocpk=" + std::to_string(wocPackets) + " lost=" + std::to_string(lostPackets) +
                " drop=" + std::to_string(queue.dropped()) + " kf=" + (kfFolder ? std::to_string(keyframes.count()) : "off") +
                " wocmap=" + wocMap + " wocwhy=" + wocWhy + " wocver=" + wocVer + " src=" + src + " view=" + part;
            if (status != lastStatus) { report(status); lastStatus = status; }
            // the daemon's directory came (or came back) after the line was written: write it again
            else if (access(status_file, F_OK) != 0) publish(status);
            nextStatus = now + std::chrono::seconds(1);
        }
    }
    if (failed) report(std::string("state=") + failure);
    source.stop();
    if (ready) unlink(output);
    if (failed) std::fprintf(stderr, "map receiver stopped: %s\n", err.c_str());
    return failed ? 1 : 0;
}
