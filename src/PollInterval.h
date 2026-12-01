#pragma once
#include <algorithm>
#include <random>

constexpr unsigned MinPollSeconds=5;
constexpr unsigned MaxPollSeconds=1800;

// Millisecond precision keeps the 10% range meaningful for short intervals.
inline unsigned PollDelayMs(unsigned seconds,bool jitter,std::mt19937& random){
    const unsigned base=std::clamp(seconds,MinPollSeconds,MaxPollSeconds)*1000;
    if(!jitter)return base;
    const unsigned spread=base/10;
    const auto first=std::max(MinPollSeconds*1000,base-spread);
    const auto last=std::min(MaxPollSeconds*1000,base+spread);
    return std::uniform_int_distribution<unsigned>(first,last)(random);
}
