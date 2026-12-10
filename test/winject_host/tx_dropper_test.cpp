#include "tx_dropper.h"

#include <gtest/gtest.h>

#include <vector>

namespace
{
struct run_result
{
    uint64_t passed = 0;
    uint64_t dropped = 0;
    std::vector<uint32_t> runs;  // lengths of consecutive drops
};

// `frames` frames, one every `gap_us`, starting at t=0.
run_result feed(tx_dropper& d, uint32_t frames, int64_t gap_us)
{
    run_result r;
    uint32_t run = 0;
    for (uint32_t i = 0; i < frames; ++i)
    {
        if (d.drop(i * gap_us))
        {
            ++r.dropped;
            ++run;
            continue;
        }
        ++r.passed;
        if (run != 0)
        {
            r.runs.push_back(run);
            run = 0;
        }
    }
    return r;
}

tx_dropper make(uint32_t low, uint32_t high, uint32_t fixed, uint32_t max)
{
    tx_dropper d;
    d.configure({low, high, fixed, max}, 1234, 0);
    return d;
}

TEST(TxDropperTest, OffByDefault)
{
    tx_dropper d;
    EXPECT_EQ(feed(d, 1000, 10).dropped, 0u);
    EXPECT_EQ(d.stats(false).passed, 0u);
}

TEST(TxDropperTest, FixedRateWithinBurstRange)
{
    tx_dropper d = make(2, 5, 100, 0);
    const run_result r = feed(d, 10000, 1000);  // 1000 frames/s for 10 s
    EXPECT_NEAR(static_cast<double>(r.dropped), 1000.0, 10.0);
    ASSERT_FALSE(r.runs.empty());
    uint32_t low = 100;
    uint32_t high = 0;
    for (const uint32_t n : r.runs)
    {
        low = n < low ? n : low;
        high = n > high ? n : high;
    }
    EXPECT_EQ(low, 2u);
    EXPECT_EQ(high, 5u);
}

TEST(TxDropperTest, FixedRateDoesNotMergeBurstsOnClumpedTraffic)
{
    tx_dropper d = make(1, 1, 300, 0);
    uint32_t dropped = 0;
    bool last = false;
    for (int clump = 0; clump < 300; ++clump)  // 30 frames every 33 ms
    {
        for (int i = 0; i < 30; ++i)
        {
            const bool now = d.drop(clump * 33333 + i);
            EXPECT_FALSE(now && last);
            dropped += now ? 1 : 0;
            last = now;
        }
    }
    EXPECT_NEAR(static_cast<double>(dropped), 3000.0, 30.0);
}

TEST(TxDropperTest, MaxRateLimitsPassedFrames)
{
    tx_dropper d = make(3, 8, 0, 400);
    const run_result r = feed(d, 10000, 1000);  // 1000 frames/s for 10 s
    EXPECT_NEAR(static_cast<double>(r.passed), 4000.0, 100.0);
    for (const uint32_t n : r.runs)
    {
        EXPECT_GE(n, 3u);
    }
}

TEST(TxDropperTest, MaxRateHoldsUnderHeavyOverload)
{
    tx_dropper d = make(1, 1, 0, 100);
    const run_result r = feed(d, 100000, 100);  // 10000 frames/s for 10 s
    EXPECT_NEAR(static_cast<double>(r.passed), 1000.0, 20.0);
}

TEST(TxDropperTest, MaxRateWithHugeBurstStartsEmpty)
{
    tx_dropper d = make(1000, 1000, 0, 10);
    const run_result r = feed(d, 5000, 2000);  // 500 frames/s for 10 s
    EXPECT_NEAR(static_cast<double>(r.passed), 100.0, 25.0);
}

TEST(TxDropperTest, BurstSizesCoverTheWholeRange)
{
    tx_dropper d = make(1, 8, 300, 0);
    const run_result r = feed(d, 100000, 1000);
    uint32_t seen[9] = {};
    for (const uint32_t n : r.runs)
    {
        ASSERT_GE(n, 1u);
        ASSERT_LE(n, 8u);
        ++seen[n];
    }
    for (uint32_t n = 1; n <= 8; ++n)
    {
        EXPECT_GT(seen[n], 50u) << "size " << n;
    }
}

TEST(TxDropperTest, MaxRateLeavesSlowerTrafficAlone)
{
    tx_dropper d = make(1, 10, 0, 1000);
    EXPECT_EQ(feed(d, 5000, 2000).dropped, 0u);  // 500 frames/s
}

TEST(TxDropperTest, StatsClearAndReconfigure)
{
    tx_dropper d = make(4, 4, 100, 0);
    const run_result r = feed(d, 2000, 1000);
    const tx_drop_stats s = d.stats(true);
    EXPECT_EQ(s.passed, r.passed);
    EXPECT_EQ(s.dropped_fixed, r.dropped);
    EXPECT_EQ(s.dropped_rate, 0u);
    EXPECT_EQ(s.bursts, (r.dropped + 3) / 4);
    EXPECT_EQ(d.stats(false).passed, 0u);
    d.configure({}, 1, 0);
    EXPECT_EQ(feed(d, 100, 1000).dropped, 0u);
}
}  // namespace
