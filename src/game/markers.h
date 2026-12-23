#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/ue.h"
#include "ttam.h"

namespace xt
{
    class Choice;
    class Slider;
    class Toggle;
}

// Points of interest outside, drawn over the game by the kit.
namespace ttam::markers
{
    enum class Kind
    {
        Anomaly,
        Item,
        Collectible,
        Surface,
        Deep,
        Outpost,
        Base,
        Count,
    };
    inline constexpr size_t Kinds = static_cast<size_t>(Kind::Count);

    // The rows of one kind. `range` is in metres. `spent` also shows what's been taken, mined out or built on. Either can
    // be null, for a kind that shows at any distance or has nothing to use up. `style` is the kit's, for how much of each
    // marker shows.
    struct Rows
    {
        xt::Toggle* shown = nullptr;
        xt::Slider* range = nullptr;
        xt::Toggle* spent = nullptr;
        xt::Choice* style = nullptr;
    };

    // Before the first frame. In the order of Kind.
    void Use(const std::array<Rows, Kinds>& rows);

    struct Place
    {
        uint64_t key = 0;
        Kind kind{};
        std::string label;
        ue::FVector at;
        float metres = 0;
    };

    // Game thread. Everything out there that isn't used up, whether its row is on or not. Asking keeps the search going
    // for a moment, so the first answers are short.
    std::vector<Place> Places();

    // Game thread, every tick. Does nothing while every row is off and nobody asked for the places.
    void Update();
}
