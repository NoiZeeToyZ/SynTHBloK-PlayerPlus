#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "MidiFile.hpp"

struct PlayerLink {
    std::mutex m;
    std::vector<std::shared_ptr<synthblok::MidiSong>> songs;
    std::vector<int> starts;
    std::vector<std::string> laneNames;
    std::vector<double> clock;
    int lanes = 0;
    double length = 0.0, bpm = 120.0;
    std::string label;
    std::atomic<uint32_t> version{0};
    std::atomic<float> playPos{0.f}, elapsed{0.f};
    std::atomic<int> barNow{0}, barsTotal{0};
    std::atomic<uint32_t> activeMask{0};
    std::atomic<bool> running{false};
    std::atomic<float> pitchNow[16];

    std::atomic<uint32_t> muteMask{0};
    std::atomic<int> loopStart{0}, loopLen{0};
    PlayerLink() { for (auto& a : pitchNow) a = 0.f; }
};

struct PlayerLinkProvider {
    virtual PlayerLink* playerLink() = 0;
    virtual ~PlayerLinkProvider() {}
};
