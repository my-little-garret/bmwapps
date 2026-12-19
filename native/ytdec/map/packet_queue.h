// SPDX-License-Identifier: GPL-3.0-or-later
/* The map receiver's packets, from the AVB bridge's callback thread to the decode loop (MyTube 0.1.26,
 * service 0.1.20).
 *
 * Until then a socketpair carried them, with SO_SNDBUF 512 KiB: the kernel holds about 185 datagrams of
 * 1.4 KB in that (less where net.core.wmem_max is the default), a fifth of a second of the cluster
 * stream. A decode held up longer (the movie's decoder restarting on the same GPU when the split
 * screen changes, ytd.js rect) lost packets, and as the phone sends one keyframe per stream the map
 * showed smudges from then on (the car, 0.1.25). waze-on-cluster queues about 4 s of the same stream
 * for the same reason (its video_producer.h, 4096 packets or 6 MiB); so does this.
 *
 * A push copies the datagram and returns at once; past either bound the oldest packets go (counted:
 * dropped()). A pop waits up to a timeout for the oldest. Buffers are reused (at most kKeep of them
 * kept). Thread-safe. */
#ifndef MYTUBE_MAP_PACKET_QUEUE_H
#define MYTUBE_MAP_PACKET_QUEUE_H

#include <stddef.h>
#include <stdint.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <vector>

namespace mytube {

class PacketQueue {
public:
    static const size_t kPackets = 4096;
    static const size_t kBytes = 6u << 20;
    static const size_t kKeep = 64;

    explicit PacketQueue(size_t maxPackets = kPackets, size_t maxBytes = kBytes)
        : maxPackets_(maxPackets), maxBytes_(maxBytes) {}

    void push(const uint8_t *p, size_t n)
    {
        if (!p || !n) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (n > maxBytes_) { ++dropped_; return; }
        while (!queue_.empty() && (queue_.size() + 1 > maxPackets_ || bytes_ + n > maxBytes_)) {
            bytes_ -= queue_.front().size();
            recycle(&queue_.front());
            queue_.pop_front();
            ++dropped_;
        }
        std::vector<uint8_t> b;
        if (!free_.empty()) { b.swap(free_.back()); free_.pop_back(); }
        b.assign(p, p + n);
        bytes_ += n;
        queue_.push_back(std::move(b));
        if (queue_.size() > highWater_) highWater_ = queue_.size();
        ready_.notify_one();
    }

    /* The oldest packet into *out (its old buffer reused), or false when none came within timeoutMs. */
    bool pop(std::vector<uint8_t> *out, int timeoutMs)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (queue_.empty() && !ready_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return !queue_.empty(); }))
            return false;
        recycle(out);
        out->swap(queue_.front());
        bytes_ -= out->size();
        queue_.pop_front();
        return true;
    }

    uint64_t dropped() const { std::lock_guard<std::mutex> lock(mutex_); return dropped_; }
    size_t highWater() const { std::lock_guard<std::mutex> lock(mutex_); return highWater_; }

private:
    void recycle(std::vector<uint8_t> *b)   // under mutex_
    {
        if (b->capacity() && b->capacity() <= 4096 && free_.size() < kKeep) {
            b->clear();
            free_.push_back(std::vector<uint8_t>());
            free_.back().swap(*b);
        } else {
            std::vector<uint8_t>().swap(*b);
        }
    }

    const size_t maxPackets_, maxBytes_;
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::vector<uint8_t>> queue_;
    std::vector<std::vector<uint8_t>> free_;
    size_t bytes_ = 0, highWater_ = 0;
    uint64_t dropped_ = 0;
};

}  // namespace mytube

#endif
