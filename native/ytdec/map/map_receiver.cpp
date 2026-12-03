// SPDX-License-Identifier: GPL-3.0-or-later
// A second, receive-only AVB subscriber for the central display.
#include "avb_source.h"
#include "rtp_h264.h"
#include "decoder_msdk.h"
#include "mgvf.h"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
constexpr char output[] = "/dev/shm/mgu-video-mytube-map";
constexpr unsigned width = 816, height = 360;
volatile sig_atomic_t stopping = 0;
void stop(int) { stopping = 1; }
}

int main()
{
    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    int queue[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, queue) < 0)
        return 1;
    int capacity = 512 * 1024;
    setsockopt(queue[1], SOL_SOCKET, SO_SNDBUF, &capacity, sizeof capacity);
    woc::AvbSource source;
    woc::RtpH264 rtp;
    woc::Decoder decoder;
    ytdec::Mgvf frames;
    std::string err, warning;
    if (!source.start("media_transport.avb_streaming.15", [&](const uint8_t *p, size_t n) {
            if (n <= 65535) send(queue[1], p, n, MSG_DONTWAIT | MSG_NOSIGNAL);
        }, &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    bool ready = false, failed = false;
    using Clock = std::chrono::steady_clock;
    auto lastFrame = Clock::now();
    const auto picture = [&](const woc::VideoFrame &f) {
        if (!f.y || !f.uv || f.w != width || f.h != height) return;
        if (!ready && !frames.open(output, width, height, 3, &err, &warning)) {
            failed = true;
            return;
        }
        ytdec::nv12_to_i420(f.y, f.uv, f.pitch, width, height, frames.begin());
        frames.commit();
        ready = true;
        lastFrame = Clock::now();
    };
    // Bound a malformed or incomplete access unit, including repeated parameter sets.
    std::vector<uint8_t> au;
    bool drop = false, initialized = false;
    const auto nal = [&](const uint8_t *p, size_t n, bool end) {
        if (!end) {
            if (au.size() + n + 4 > woc::RtpH264::kMaxFuBytes) drop = true;
            if (!drop) {
                au.insert(au.end(), {0, 0, 0, 1});
                au.insert(au.end(), p, p + n);
            }
            return;
        }
        if (!drop && !au.empty()) {
            if (!initialized) initialized = decoder.init("/dev/dri/renderD128", width, height, false, false, &err, false);
            if (!initialized) failed = true;
            else if (!decoder.feed(au.data(), au.size(), picture, &err, true)) {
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
        int r = poll(&fd, 1, rtp.has_open_vcl_au() ? 15 : 500);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 || fd.revents & (POLLERR | POLLHUP | POLLNVAL)) { failed = true; break; }
        if (r == 0) rtp.flush_au(nal);
        else {
            ssize_t n = recv(queue[0], packet, sizeof packet, 0);
            if (n > 0) rtp.push(packet, static_cast<size_t>(n), nal);
        }
        if (ready && Clock::now() - lastFrame > std::chrono::seconds(10)) {
            // Never leave an outdated location on screen after the phone goes away.
            frames.close();
            unlink(output);
            ready = false;
        }
    }
    source.stop();
    if (ready) unlink(output);
    close(queue[0]);
    close(queue[1]);
    if (failed) std::fprintf(stderr, "map receiver stopped: %s\n", err.c_str());
    return failed ? 1 : 0;
}
