#include "tx_dropper.h"

namespace
{
constexpr uint64_t k_frame = 1000000;
// What fixed_rate may catch up on after a pause in the traffic, and the
// least max_rate may let through at once.
constexpr uint64_t k_window_us = 100000;
// Only keeps elapsed * rate from overflowing; the caps above bound the credit.
constexpr int64_t k_elapsed_max_us = 1000000;

uint64_t token_depth(const tx_drop_config& cfg)
{
    const uint64_t window = k_window_us * cfg.max_rate;
    const uint64_t burst = k_frame * cfg.burst_high;
    return window > burst ? window : burst;
}
}  // namespace

void tx_dropper::configure(const tx_drop_config& cfg, uint32_t seed, int64_t now_us)
{
    cfg_ = cfg;
    rng_ = seed != 0 ? seed : 1;
    last_us_ = now_us;
    fixed_credit_ = 0;
    fixed_next_ = pick_burst();
    fixed_left_ = 0;
    fixed_gap_ = false;
    // Starts nearly empty so a fresh setting cannot let a whole bucket through.
    tokens_ = k_frame;
    rate_left_ = 0;
}

uint32_t tx_dropper::pick_burst()
{
    if (cfg_.burst_high <= cfg_.burst_low)
    {
        return cfg_.burst_low;
    }
    // xorshift32, reduced with its high bits.
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    const uint64_t range = cfg_.burst_high - cfg_.burst_low + 1;
    return cfg_.burst_low + static_cast<uint32_t>((static_cast<uint64_t>(rng_) * range) >> 32);
}

bool tx_dropper::drop(int64_t now_us)
{
    if (!cfg_.active())
    {
        return false;
    }
    int64_t elapsed = now_us - last_us_;
    last_us_ = now_us;
    elapsed = elapsed < 0 ? 0 : (elapsed > k_elapsed_max_us ? k_elapsed_max_us : elapsed);

    if (cfg_.fixed_rate != 0)
    {
        fixed_credit_ += static_cast<uint64_t>(elapsed) * cfg_.fixed_rate;
        const uint64_t cap = k_frame * cfg_.burst_high + k_window_us * cfg_.fixed_rate;
        fixed_credit_ = fixed_credit_ > cap ? cap : fixed_credit_;
    }
    if (cfg_.max_rate != 0)
    {
        tokens_ += static_cast<uint64_t>(elapsed) * cfg_.max_rate;
        const uint64_t depth = token_depth(cfg_);
        tokens_ = tokens_ > depth ? depth : tokens_;
    }

    if (cfg_.fixed_rate != 0 && drop_fixed())
    {
        ++stats_.dropped_fixed;
        return true;
    }
    if (cfg_.max_rate != 0 && drop_over_rate())
    {
        ++stats_.dropped_rate;
        return true;
    }
    ++stats_.passed;
    return false;
}

bool tx_dropper::drop_fixed()
{
    if (fixed_left_ == 0)
    {
        if (fixed_gap_)
        {
            fixed_gap_ = false;
            return false;
        }
        if (fixed_credit_ < k_frame * fixed_next_)
        {
            return false;
        }
        fixed_credit_ -= k_frame * fixed_next_;
        fixed_left_ = fixed_next_;
        fixed_next_ = pick_burst();
        ++stats_.bursts;
    }
    fixed_gap_ = --fixed_left_ == 0;
    return true;
}

bool tx_dropper::drop_over_rate()
{
    if (rate_left_ == 0)
    {
        if (tokens_ >= k_frame)
        {
            tokens_ -= k_frame;
            return false;
        }
        rate_left_ = pick_burst();
        ++stats_.bursts;
    }
    --rate_left_;
    return true;
}

tx_drop_stats tx_dropper::stats(bool clear)
{
    const tx_drop_stats out = stats_;
    if (clear)
    {
        stats_ = tx_drop_stats{};
    }
    return out;
}
