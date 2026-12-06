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
#include "avb_source.h"
#include "rtp_h264.h"
#include "decoder_msdk.h"
#include "mgvf.h"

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
    while (!stopping && !failed) {
        int r = poll(&fd, 1, rtp.has_open_vcl_au() ? 15 : joined ? 500 : 250);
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
                " wocpk=" + std::to_string(wocPackets);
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
