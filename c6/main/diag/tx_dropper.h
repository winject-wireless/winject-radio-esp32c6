#ifndef WINJECT_DIAG_TX_DROPPER_H_
#define WINJECT_DIAG_TX_DROPPER_H_

#include <stdint.h>

// test_tx_drop: TX-side packet dropper that emulates loss on the sender.
// Drops come in bursts of consecutive frames, each of a random size in
// [burst_low, burst_high]. Two independent droppers, off when their rate is 0:
//
//  - fixed_rate: drops that many frames/s on average, whatever the traffic.
//    Runs stay within the burst range (at least one frame passes between two
//    bursts), so light traffic caps the rate actually reached.
//  - max_rate: lets at most that many frames/s through (token bucket holding
//    100 ms, at least burst_high frames). Excess is dropped at least a whole
//    burst at a time; under heavy overload bursts run back to back, so a run
//    can then exceed burst_high. The bucket starts at one frame, but after an
//    idle period it refills to its depth, so up to that many frames pass at
//    once (burst_high frames when that is more than 100 ms of max_rate).
//  Neither catches up after the traffic pauses longer than 100 ms.
//
// A frame goes through fixed_rate first, then max_rate. No IDF dependencies;
// not thread-safe.

constexpr uint32_t k_tx_drop_burst_max = 1000;
constexpr uint32_t k_tx_drop_rate_max = 100000;

struct tx_drop_config
{
    uint32_t burst_low = 1;
    uint32_t burst_high = 1;
    uint32_t fixed_rate = 0;  // frames/s dropped
    uint32_t max_rate = 0;    // frames/s passed

    bool active() const
    {
        return fixed_rate != 0 || max_rate != 0;
    }
};

struct tx_drop_stats
{
    uint64_t passed = 0;         // frames let through while active
    uint64_t dropped_fixed = 0;  // by fixed_rate
    uint64_t dropped_rate = 0;   // by max_rate
    uint64_t bursts = 0;         // bursts started by either
};

class tx_dropper
{
public:
    // Restarts both droppers; keeps the counters. seed drives the burst sizes.
    void configure(const tx_drop_config& cfg, uint32_t seed, int64_t now_us);
    const tx_drop_config& config() const
    {
        return cfg_;
    }
    // One frame about to be sent: true = drop it.
    bool drop(int64_t now_us);
    tx_drop_stats stats(bool clear);

private:
    bool drop_fixed();
    bool drop_over_rate();
    uint32_t pick_burst();

    tx_drop_config cfg_;
    tx_drop_stats stats_;
    uint32_t rng_ = 1;
    int64_t last_us_ = 0;
    // Credits and tokens are in 1e-6 frames: elapsed us * frames/s.
    uint64_t fixed_credit_ = 0;
    uint32_t fixed_next_ = 1;  // size of the next fixed_rate burst
    uint32_t fixed_left_ = 0;  // frames still to drop in the current one
    bool fixed_gap_ = false;   // a burst just ended: pass one frame
    uint64_t tokens_ = 0;
    uint32_t rate_left_ = 0;
};

#endif  // WINJECT_DIAG_TX_DROPPER_H_
