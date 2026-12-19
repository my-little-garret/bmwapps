// SPDX-License-Identifier: GPL-3.0-or-later
/* Host stand-in for the unit's IAS AVB bridge receiver API, for test/map_receiver_test.sh.
 *
 * It replays test/data/stream15_start.rtp (10 RTP packets of AVB stream 15 captured on a car by
 * waze-on-cluster: 3 fragments of the previous stream, then the new stream's SPS, PPS, IDR and 4 P
 * slices), renumbering sequence numbers and timestamps so packets can repeat. FAKE_JOIN_FAILS=N:
 * the first N joins fail. FAKE_STALE_JOINS=N: the next N joins succeed but get nothing (a receiver
 * that does not see the stream). FAKE_SCENARIO:
 *   none      joined, the phone sends nothing (CarPlay not patched for a cluster display)
 *   full      the stream starts after the join: SPS, PPS, IDR, then P slices at 30 fps
 *   late      joined mid-stream: P slices only, never an SPS
 *   reconnect late for 5 s, 4 s of silence (the phone reconnects), then full
 *   startup   the stream starts FAKE_START_MS after the process starts (whatever has joined by then
 *             sees its SPS), then P slices
 *   lossy     full, with one packet lost (a sequence number skipped) 1 s in
 *   burst     the stream starts, then 1500 P slices at once (a phone's burst while the decode is held up:
 *             FAKE_DECODE_STALL_MS in the fake decoder), then P slices at 30 fps
 * FAKE_KF_REQUEST=<file>: the phone answers a keyframe request (that file replaced) with SPS, PPS, IDR,
 * as carplay's ForceKeyframe makes it do. */
#include <sys/stat.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

extern "C" {
struct IasAvbPacket {
    uint32_t size;
    void *data;
};
typedef void (*IasAvbH264Cb)(void *handle, const IasAvbPacket *pkt, void *user);
}

namespace {
struct Receiver {
    bool stale = false;
    IasAvbH264Cb cb = nullptr;
    void *user = nullptr;
    std::atomic<bool> run{true};
    std::thread t;
};
std::vector<std::vector<uint8_t>> packets;
int joins = 0;
const auto t0 = std::chrono::steady_clock::now();

void load()
{
    const char *f = std::getenv("FAKE_RTP");
    FILE *in = f ? std::fopen(f, "rb") : nullptr;
    if (!in) { std::fprintf(stderr, "fake_avb: FAKE_RTP unreadable\n"); std::exit(3); }
    uint8_t len[4];
    while (std::fread(len, 1, 4, in) == 4) {
        const uint32_t n = len[0] | len[1] << 8 | len[2] << 16 | (uint32_t)len[3] << 24;
        std::vector<uint8_t> p(n);
        if (std::fread(p.data(), 1, n, in) != n) break;
        packets.push_back(p);
    }
    std::fclose(in);
}

void stream(Receiver *r)
{
    const std::string sc = std::getenv("FAKE_SCENARIO") ? std::getenv("FAKE_SCENARIO") : "none";
    uint16_t seq = 1000;
    uint32_t ts = 90000;
    const auto send = [&](const std::vector<uint8_t> &src, bool newFrame) {
        std::vector<uint8_t> p = src;
        if (newFrame) ts += 3000;
        p[2] = seq >> 8; p[3] = seq & 255; seq++;
        p[4] = ts >> 24; p[5] = ts >> 16; p[6] = ts >> 8; p[7] = ts;
        IasAvbPacket pkt{(uint32_t)p.size(), p.data()};
        r->cb(r, &pkt, r->user);
    };
    const auto sleep = [&](int ms) {
        for (int i = 0; i < ms / 10 && r->run; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    };
    // packets[3..5]: SPS, PPS, IDR (one timestamp); [6..9]: P slices; each P its own frame
    const auto start = [&]() { send(packets[3], true); send(packets[4], false); send(packets[5], false); };
    const char *kf = std::getenv("FAKE_KF_REQUEST");
    ino_t kfIno = 0;
    const auto answer = [&]() {   // a new request file: a keyframe, as the phone sends for ForceKeyframe
        struct stat st;
        if (!kf || stat(kf, &st) != 0 || st.st_ino == kfIno) return;
        kfIno = st.st_ino;
        std::fprintf(stderr, "fake_avb: keyframe request seen, sending SPS, PPS, IDR\n");
        start();
    };
    const auto pframes = [&](int ms) {
        for (int i = 0; i * 33 < ms && r->run; i++) { answer(); send(packets[6 + i % 4], true); sleep(33); }
    };
    if (sc == "none" || r->stale) return;
    if (sc == "full") { sleep(300); start(); pframes(1 << 30); }
    if (sc == "lossy") { sleep(300); start(); pframes(1000); seq++; pframes(1 << 30); }
    if (sc == "burst") {
        sleep(300);
        start();
        for (int i = 0; i < 1500 && r->run; i++) send(packets[6 + i % 4], true);
        pframes(1 << 30);
    }
    if (sc == "late") pframes(1 << 30);
    if (sc == "reconnect") { pframes(5000); sleep(4000); start(); pframes(1 << 30); }
    if (sc == "startup") {
        const char *ms = std::getenv("FAKE_START_MS");
        const auto at = t0 + std::chrono::milliseconds(ms ? std::atoi(ms) : 400);
        while (std::chrono::steady_clock::now() < at && r->run) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        start();
        pframes(1 << 30);
    }
}
}

extern "C" void *ias_avbbridge_create_receiver(const char *, const char *stream)
{
    if (packets.empty()) load();
    const char *f = std::getenv("FAKE_JOIN_FAILS");
    if (++joins <= (f ? std::atoi(f) : 0)) return nullptr;
    if (std::strcmp(stream, "media_transport.avb_streaming.15") != 0) return nullptr;
    const char *st = std::getenv("FAKE_STALE_JOINS");
    Receiver *r = new Receiver;
    r->stale = joins - (f ? std::atoi(f) : 0) <= (st ? std::atoi(st) : 0);
    std::fprintf(stderr, "fake_avb: joined at %lld ms (join %d%s)\n",
                 (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(), joins,
                 r->stale ? ", stale" : "");
    return r;
}

extern "C" int ias_avbbridge_register_H264_cb(void *h, IasAvbH264Cb cb, void *user)
{
    Receiver *r = static_cast<Receiver *>(h);
    r->cb = cb;
    r->user = user;
    r->t = std::thread(stream, r);
    return 0;
}

extern "C" void ias_avbbridge_destroy_receiver(void *h)
{
    Receiver *r = static_cast<Receiver *>(h);
    r->run = false;
    if (r->t.joinable()) r->t.join();
    delete r;
}
