#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace consoleAnalog
{
// Randomness controls coefficients only. No random samples enter the audio path.
// Fixed 64-sample control intervals keep trajectories independent of host blocks.
class Drift
{
public:
    using Frame = std::array<std::array<float, 3>, 2>;
    void reset(double sampleRate, int channel, int group) noexcept
    {
        rate = std::max(1.0, sampleRate);
        constexpr std::array<double,3> smoothingSeconds {8.0,2.5,4.0};
        for (size_t i=0;i<3;++i)
            poles[i] = static_cast<float>(std::exp(-64.0 / (rate * smoothingSeconds[i])));
        setIdentity(channel,group);
        values = {}; smooth = {}; targets = {}; increments = {}; remaining = {};
        countdown = 0;
    }
    void setIdentity(int channel,int group) noexcept
    {
        for (size_t side = 0; side < 2; ++side)
            seeds[side] = 0xa39b21d5u ^ (static_cast<uint32_t>(channel) * 0x9e3779b9u)
                       ^ (static_cast<uint32_t>(group + 1) * 0x85ebca6bu)
                       ^ (static_cast<uint32_t>(side + 1) * 0xc2b2ae35u);
        remaining = {};
    }
    const Frame& advance() noexcept
    {
        if (countdown == 0)
        {
            for (size_t side = 0; side < 2; ++side)
            {
                for (size_t i = 0; i < 3; ++i)
                {
                    // Broad gain is deliberately quieter/slower than tonal drift.
                    // Each component has its own schedule, avoiding a shared pulse.
                    constexpr std::array<float,3> depth {0.000575f,0.0046f,0.0046f};
                    constexpr std::array<double,3> centreSeconds {33.0,11.0,19.0};
                    constexpr std::array<double,3> spreadSeconds {15.0,6.0,9.0};
                    if (remaining[side][i] <= 0)
                    {
                        targets[side][i] = random(side) * depth[i];
                        remaining[side][i] = static_cast<int>(rate * (centreSeconds[i] + spreadSeconds[i] * random(side)));
                    }
                    remaining[side][i] -= 64;
                    smooth[side][i] = targets[side][i] + poles[i] * (smooth[side][i] - targets[side][i]);
                    increments[side][i] = (smooth[side][i] - values[side][i]) * (1.0f / 64.0f);
                }
            }
            countdown = 64;
        }
        --countdown;
        for (size_t side = 0; side < 2; ++side)
            for (size_t i = 0; i < 3; ++i) values[side][i] += increments[side][i];
        return values;
    }
private:
    float random(size_t side) noexcept
    {
        auto& state = seeds[side];
        state ^= state << 13; state ^= state >> 17; state ^= state << 5;
        return 2.0f * static_cast<float>(state >> 8) * (1.0f / 16777215.0f) - 1.0f;
    }
    double rate = 48000;
    std::array<float,3> poles {};
    Frame values {}, smooth {}, targets {}, increments {};
    std::array<uint32_t, 2> seeds {};
    std::array<std::array<int,3>,2> remaining {};
    int countdown = 0;
};
}
