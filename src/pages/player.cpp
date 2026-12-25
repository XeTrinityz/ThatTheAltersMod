#include "pages/common.h"
#include "pages/pages.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ttam::pages
{
    namespace
    {
        constexpr const char* Exploration = "P9ExplorationConfig";
        constexpr const char* Radiation = "P9RadiationConfig";
        constexpr const char* Climb = "P9HookClimb";

        Toggle* InfiniteEnergy()
        {
            auto* row = catalog::Make<Toggle>("player.suit.energy", "Infinite Energy", "Your suit's battery stays full");
            Lock(*row);
            row->tick = [] {
                const auto suit = game::Statistics();
                const auto most = suit ? game::Return<float>(suit, "GetMaxEnergy") : std::nullopt;
                const auto at = reflect::Offset("P9ExplorationPawnStatistics", "Energy");
                if (most && at && ue::Read<float>(suit, *at) < *most)
                    game::Call(suit, "AddEnergy", [&](game::Params& params) { return params.Set("Value", *most); });
            };
            return row;
        }

        // The game only redraws the bars when the suit is upgraded, one bar for each unit.
        void DrawBattery(ue::UObject* suit)
        {
            const auto most = game::Return<float>(suit, "GetMaxEnergy");
            if (!most)
                return;
            for (const char* name : {"WBP_Energy_C", "WBP_FlashlightEnergy_C"})
                for (const auto widget : game::Assets(name))
                {
                    const auto box = game::Read<ue::UObject*>(widget, name, "EnergyBarsHorizontalBox").value_or(nullptr);
                    const auto bars = box ? game::Return<int32_t>(box, "GetChildrenCount") : std::nullopt;
                    if (bars && *bars != static_cast<int32_t>(*most))
                        game::Call(widget, "GenerateEnergyBars",
                            [most](game::Params& params) { return params.Set("MaxEnergy", static_cast<double>(*most)); });
                }
        }

        Slider* BatterySize()
        {
            constexpr const char* Statistics = "P9ExplorationPawnStatistics";
            // More than this and the bars of an upgraded suit run into the resources on the HUD.
            constexpr float Most = 300.0f;
            auto* row = catalog::Make<Slider>("player.suit.battery", "Battery Size", "How much your suit's battery holds", 100.0f,
                Most, 25.0f, 100.0f, "%");
            HoldOutsideSaves(row, {{Statistics, "MaxEnergy"}},
                [](Slider* slider, double original) { return std::round(original * slider->Value() / 100.0); });
            row->tick = [hold = std::move(row->tick), pace = Pace(500)]() mutable {
                hold();
                const auto suit = pace.Due() && !game::Saving() ? game::Statistics() : nullptr;
                if (suit)
                    DrawBattery(suit);
            };
            row->restore = [drop = std::move(row->restore)] {
                drop();
                // The game only checks the limit when it adds energy, so what no longer fits is taken off here.
                const auto suit = game::Statistics();
                const auto most = suit ? game::Return<float>(suit, "GetMaxEnergy") : std::nullopt;
                const auto at = reflect::Offset(Statistics, "Energy");
                if (!most || !at)
                    return;
                if (ue::Read<float>(suit, *at) > *most)
                    std::memcpy(reinterpret_cast<uint8_t*>(suit) + *at, &*most, sizeof(float));
                DrawBattery(suit);
            };
            return row;
        }

        Toggle* EndlessShield()
        {
            auto* row = catalog::Make<Toggle>("player.suit.shield", "Infinite Anomaly Shield", "Its charges never run out");
            Lock(*row);
            row->tick = [pace = Pace(500)]() mutable {
                if (!pace.Due() || !game::Outside())
                    return;
                const auto shield = game::PlayerComponent("P9AnomalyProtector");
                if (shield && game::Return<bool>(shield, "CanBeCharged").value_or(false))
                    game::Call(shield, "FullRecharge");
            };
            return row;
        }

        // Jan walks by root motion, so the game's speed numbers only change the animation.
        Slider* MoveSpeed()
        {
            auto* row = catalog::Make<Slider>("player.move.speed", "Move Speed", "How fast you get around outside", 50.0f, 300.0f,
                10.0f, 100.0f, "%");
            const auto missing = NewMissing();
            Lock(*row, missing);
            row->tick = [row, missing] {
                const auto pawn = game::Outside() ? game::Pawn() : nullptr;
                if (!pawn)
                    return;
                if (const auto offset = reflect::Offset("Character", "AnimRootMotionTranslationScale"))
                    track::Write<float>(row, pawn, *offset, track::Original<float>(row, pawn, *offset) * row->Value() / 100.0f);
                else
                    *missing = true;
            };
            return row;
        }

        Toggle* NoRadiation()
        {
            auto* row = catalog::Make<Toggle>("player.suit.radiation", "No Radiation", "You take none, and still recover");
            // Rates below zero are how you recover, so only the ones that hurt are held.
            Hold(row,
                {{Radiation, "PlayerRadiationPerHourWhenBarrierOff_Difficulty"},
                    {Radiation, "PlayerRadiationPerHourWhenBarrierOffDuringDisaster_Difficulty"},
                    {Radiation, "PlayerRadiationPerHourWhenExploringDuringDisaster_Difficulty"},
                    {Radiation, "PlayerRadiationPerHourWhenExploringDuringNight_Difficulty"},
                    {Radiation, "PlayerRadiationPerRealSecondsAfterSeeDeadCrew_Difficulty"}},
                [](Toggle*, double original) { return std::min(original, 0.0); });
            return row;
        }
    }

    void AddPlayer()
    {
        auto& page = catalog::AddPage("Player", "user");
        auto& tab = catalog::AddTab(page, "General");
        catalog::Add(tab, "Suit",
            {InfiniteEnergy(), BatterySize(),
                ScaleSlider("player.suit.recharge", "Recharge Speed", "How fast stations fill the battery", 100, 1000, 50,
                    {{Exploration, "ExplorationRechargerUnitsOfEnergyPerMinuteInGame"},
                        {Exploration, "InBaseRechargerUnitsOfEnergyPerMinuteInGame"}}),
                NoRadiation(), EndlessShield()})
            .Look("shield", "emerald");
        catalog::Add(tab, "Movement", {MoveSpeed(),
                FixedToggle("player.move.climb", "Free Climbing", "Climbs cost no energy", 0,
                    {{Climb, "EnergyCostMediumClimb"}, {Climb, "EnergyCostHighClimb"}, {Climb, "CheaperEnergyCostMediumClimb"},
                        {Climb, "CheaperEnergyCostHighClimb"}})}).Look("footsteps", "cyan");
        catalog::Add(tab, "Luminator",
            {ScaleSlider("player.light.damage", "Damage", "How fast it breaks anomalies", 100, 1000, 50,
                 {{Exploration, "FlashlightDamagePerSecond"}, {Exploration, "UpgradedFlashlightDamagePerSecond"}}),
                ScaleSlider("player.light.range", "Range", "How far the beam works", 100, 500, 25,
                    {{Exploration, "FlashlightMaxRange"}, {Exploration, "UpgradedFlashlightMaxRange"},
                        {Exploration, "FlashlightVisualMaxRange"}, {Exploration, "UpgradedFlashlightVisualMaxRange"},
                        {Exploration, "FlashlightIlluminationMaxRange"}, {Exploration, "UpgradedFlashlightIlluminationMaxRange"}}),
                ScaleSlider("player.light.cost", "Energy Use", "What the beam takes from the battery", 0, 200, 10,
                    {{Exploration, "FlashlightEnergyCostPerSecond"}})})
            .Look("bolt", "amber");
    }
}
