#include "pages/common.h"
#include "pages/pages.h"

#include "game/markers.h"
#include "xt/ui/markers.h"

#include <utility>

namespace ttam::pages
{
    namespace
    {
        // The game keeps the length of an hour apart from the config, so it has to be told to read it again.
        void ReadHour()
        {
            if (const auto time = game::Time())
                game::Call(time, "UpdateGameHourDurationSeconds");
        }

        Slider* DayLength()
        {
            auto* row = catalog::Make<Slider>("world.time.length", "Day Length", "How long each day lasts", 25.0f, 1000.0f, 25.0f,
                100.0f, "%");
            Lock(*row);
            const auto held = std::make_shared<tuning::Held>(std::vector<tuning::Source>{
                {"P9TimeSystemConfig", "GameHourDurationSeconds_Difficulty"},
                {"P9TimeSystemConfig", "GameHourDurationSecondsDuringWork_Difficulty"}});
            row->tick = [row, held] {
                held->Keep([row](double original) { return original * row->Value() / 100.0; });
                ReadHour();
            };
            row->restore = [held] {
                held->Drop();
                ReadHour();
            };
            return row;
        }

        Toggle* Freeze()
        {
            auto* row = catalog::Make<Toggle>("world.time.freeze", "Freeze Clock", "The clock stops and you don't");
            Lock(*row);
            const auto suspend = [](bool on) {
                if (const auto time = game::Time())
                    game::Call(time, "SetTimeFlowSuspended", [on](game::Params& params) { return params.Set("bSuspended", on); });
            };
            const auto ours = std::make_shared<bool>(false);
            row->tick = [suspend, ours, pace = Pace(250)]() mutable {
                if (!game::HasSave() || !pace.Due())
                    return;
                const auto stopped = game::Return<bool>(game::Time(), "IsTimeFlowSuspended");
                if (stopped && !*stopped)
                {
                    suspend(true);
                    *ours = true;
                }
            };
            row->restore = [suspend, ours] {
                if (std::exchange(*ours, false))
                    suspend(false);
            };
            return row;
        }

        void SkipHour(const Missing&)
        {
            const auto skipped = game::Return<bool>(game::Time(), "SkipTime", [](game::Params& params) {
                return params.Set<int32_t>("Hours", 1) && params.Set<int32_t>("Minutes", 0) && params.Set("NoFadeIn", false) &&
                       params.Set("NoFadeOut", false);
            });
            if (!skipped.value_or(false))
                Alert(L"The game won't skip time right now");
        }

        void EndStorm(const Missing&)
        {
            const auto storms = game::System("P9DisasterSubsystem");
            if (!storms || !game::Return<bool>(storms, "IsDuringDisaster").value_or(false))
                return Alert(L"No storm right now");
            game::Call(storms, "EndDisaster");
            Tell(L"The storm is over");
        }

        Readout* Clock()
        {
            return catalog::Make<Readout>("world.time.clock", "Time of Day", "", []() -> std::string {
                struct DateTime
                {
                    int32_t day, hour, minute;
                    float overflow;
                };
                const auto now = game::Return<DateTime>(game::Time(), "GetCurrentDateTime");
                return now ? std::format("Day {}, {:02}:{:02}", now->day, now->hour, now->minute) : std::string{};
            });
        }
    }

    void AddMarkers(catalog::Page& page)
    {
        auto& tab = catalog::AddTab(page, "Markers");
        // `range` is how far this kind shows at first, and `spent` names the row for what's been used up.
        const auto kind = [](const std::string& key, const char* label, const char* help, float range, const char* spent,
                              const char* spentHelp) {
            const std::string id = "world.markers." + key;
            markers::Rows rows;
            rows.shown = catalog::Make<Toggle>(id, label, help);
            Lock(*rows.shown);
            if (range > 0)
            {
                rows.range = catalog::Make<Slider>(id + "range", "Range", "How far away they show", 50.0f, 2000.0f, 50.0f, range, " m");
                rows.shown->options.push_back(rows.range);
            }
            if (spent)
            {
                rows.spent = catalog::Make<Toggle>(id + "spent", spent, spentHelp);
                rows.shown->options.push_back(rows.spent);
            }
            rows.style = xt::markers::ShowRow(id + "style");
            rows.shown->options.push_back(rows.style);
            return rows;
        };
        const auto base = kind("base", "The Base", "The way back in, at any distance", 0, nullptr, nullptr);
        const auto anomalies = kind("anomalies", "Anomalies", "Every one that's still around", 300, nullptr, nullptr);
        const auto items = kind("items", "Items", "What you can pick up, and how much", 200, "Show Taken", "The ones you picked up, in grey");
        const auto collectibles = kind("collectibles", "Collectibles", "Keepsakes and videos to find", 1000, "Show Taken",
            "The ones you have, in grey");
        const auto surface = kind("surface", "Surface Deposits", "The ones you mine by hand", 500, "Show Mined Out", "The empty ones, in grey");
        const auto deep = kind("deep", "Deep Deposits", "Where an outpost can go, no scan needed", 2000, "Show Built On",
            "The ones with an outpost, in grey");
        const auto outposts = kind("outposts", "Outposts", "The ones you've built", 2000, nullptr, nullptr);
        catalog::Add(tab, "Show Outside",
            {base.shown, anomalies.shown, items.shown, collectibles.shown, surface.shown, deep.shown, outposts.shown})
            .Look("map-pin", "amber");
        xt::markers::AddRows(tab, "world.look");
        markers::Use({anomalies, items, collectibles, surface, deep, outposts, base});
    }

    void AddWorld()
    {
        auto& page = catalog::AddPage("World", "globe");
        auto& tab = catalog::AddTab(page, "General");
        auto* skip = PostButton("world.time.skip", "Skip an Hour", "Everyone keeps working", &game::HasSave, &SkipHour);
        skip->confirm = "Moves the clock on by an hour. You can't get it back without loading a save.";
        catalog::Add(tab, "Time", {DayLength(), Freeze(), skip})
            .Show(Clock(), "clock").Look("clock", "blue");
        catalog::Add(tab, "Storms",
            {PostButton("world.storm.end", "End Storm", "Stops the magnetic storm", &game::HasSave, &EndStorm)})
            .Look("storm", "cyan");
        AddMarkers(page);
    }
}
