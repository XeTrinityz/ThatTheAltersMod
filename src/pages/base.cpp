#include "pages/common.h"
#include "pages/pages.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>

#include "xt/core/log.h"

namespace ttam::pages
{
    namespace
    {
        constexpr const char* Maintenance = "P9BaseMaintenanceConfig";

        void RepairAll(const Missing& missing)
        {
            const auto system = game::Maintenance();
            std::vector<ue::UObject*> broken;
            const bool there = game::Call(
                system, "GetAllModulesToFix", [](game::Params& params) { return params.Set("bIgnoreShowLowFailureRisk", true); },
                [&broken](game::Params& params) { broken = params.Array<ue::UObject*>("ReturnValue"); });
            if (!there)
            {
                *missing = system != nullptr;
                return Alert(L"Couldn't read the modules");
            }
            for (const auto module : broken)
                game::Call(system, "FixModule", [module](game::Params& params) { return params.Set<ue::UObject*>("Module", module); });
            Tell(broken.empty() ? L"Nothing to repair" : std::format(L"Repaired {}", broken.size()));
        }

        struct Space
        {
            int32_t whole = 0;
            int32_t rest = 0;
        };

        enum class Storage : uint8_t
        {
            General = 0,
            Organics = 1,
        };

        // The total is kept in the save, so it goes back to the game's own right before one is written.
        struct Held
        {
            engine::Weak system;
            int32_t original = 0;
            int32_t written = 0;
        };

        std::optional<int32_t> Total(ue::UObject* system, Storage type)
        {
            const auto space = game::Return<Space>(system, "GetTotalSpace", [type](game::Params& params) { return params.Set("StorageType", type); });
            return space ? std::optional(space->whole) : std::nullopt;
        }

        void SetTotal(ue::UObject* system, Storage type, int32_t total)
        {
            game::Call(system, "SetStorageSpace",
                [&](game::Params& params) { return params.Set("StorageType", type) && params.Set("Amount", Space{total}); });
        }

        void Lower(Held& held, Storage type)
        {
            const auto system = held.system.Get();
            if (!system)
                return;
            if (const auto now = Total(system, type))
                SetTotal(system, type, held.original + *now - held.written);
            held = {};
        }

        Slider* StorageSize(const char* id, const char* label, const char* help, Storage type)
        {
            auto* row = catalog::Make<Slider>(id, label, help, 100.0f, 1000.0f, 25.0f, 100.0f, "%");
            Lock(*row);
            const auto held = std::make_shared<Held>();
            row->tick = [row, held, type] {
                const auto system = game::HasSave() && !game::Saving() ? game::Resources() : nullptr;
                const auto now = system ? Total(system, type) : std::nullopt;
                if (!now || *now <= 0)
                    return;
                if (held->system.Get() != system)
                    *held = {engine::MakeWeak(system), *now, *now};
                // A storage module was built or taken down.
                held->original += *now - held->written;
                held->written = static_cast<int32_t>(held->original * row->Value() / 100.0f);
                if (held->written != *now)
                {
                    SetTotal(system, type, held->written);
                    log::Info("storage {} is {}, now {}", static_cast<int>(type), held->original, Total(system, type).value_or(0));
                }
            };
            row->restore = [held, type] { Lower(*held, type); };
            game::BeforeSave([held, type] { Lower(*held, type); });
            return row;
        }

        // Every job someone is working on, in the base and at the outposts.
        std::vector<ue::UObject*> Jobs()
        {
            std::vector<ue::UObject*> jobs;
            for (const auto place : game::Assets("P9WorkplaceComponent"))
                if (game::Read<bool>(place, "P9WorkplaceComponent", "bIsWorkOngoing").value_or(false))
                    if (const auto job = game::Return<ue::UObject*>(place, "GetOngoingTask").value_or(nullptr))
                        jobs.push_back(job);
            return jobs;
        }

        // Adds to each job in step with what it gains by itself, so it's the same for research, crafting, repairs
        // and mining. The last minute is left to the game, which then finishes the job its own way.
        Slider* WorkSpeed()
        {
            auto* row = catalog::Make<Slider>("base.work.speed", "Work Speed", "Every job, for you and the alters", 100.0f, 2000.0f, 50.0f,
                100.0f, "%");
            Lock(*row);
            struct Seen
            {
                engine::Weak job;
                float progress;
            };
            const auto seen = std::make_shared<std::map<ue::UObject*, Seen>>();
            row->tick = [row, seen, pace = Pace(100)]() mutable {
                if (!game::HasSave() || !pace.Due())
                    return;
                std::map<ue::UObject*, Seen> next;
                for (const auto job : Jobs())
                {
                    float now = game::Return<float>(job, "GetProgress").value_or(0);
                    const auto it = seen->find(job);
                    const float gained = it != seen->end() && it->second.job.Get() == job ? now - it->second.progress : 0;
                    const float part = game::Return<float>(job, "GetProgressPercent").value_or(0);
                    if (gained > 0 && part > 0 && part < 1)
                    {
                        const float left = now / part - now - 1;
                        const float extra = std::min(gained * (row->Value() / 100.0f - 1), left);
                        if (extra > 0)
                            game::Call(job, "AddProgress", [extra](game::Params& params) { return params.Set("Amount", extra); });
                        now = game::Return<float>(job, "GetProgress").value_or(now);
                    }
                    next.emplace(job, Seen{engine::MakeWeak(job), now});
                }
                *seen = std::move(next);
            };
            row->restore = [seen] { seen->clear(); };
            return row;
        }

        Toggle* NoBreakdowns()
        {
            auto* row = catalog::Make<Toggle>("base.upkeep.wear", "No Breakdowns", "Modules stay in the shape they're in");
            constexpr const char* Component = "P9ModuleMaintenanceComponent";
            // The game takes the highest number as forever. The day count is held as well, or everything would break at
            // once when the row is turned off.
            HoldOutsideSaves(row, {{Component, "DaysCountToKeepCurrentMaintenanceState"}},
                [](Toggle*, double) { return static_cast<double>(std::numeric_limits<int32_t>::max()); });
            HoldOutsideSaves(row, {{Component, "DaysCountInCurrentMaintenanceState"}}, [](Toggle*, double) { return 0.0; });
            return row;
        }

        Slider* MiningYield()
        {
            auto* row = catalog::Make<Slider>("base.work.yield", "Mining Yield", "How much each load of ore brings", 100.0f,
                1000.0f, 25.0f, 100.0f, "%");
            // The deposits you mine by hand belong to the map, which is saved.
            HoldOutsideSaves(row, {{"P9ResourceOutput", "OutResources", "Mining"}, {"P9OrganicResource", "OutResources", "Mining"}},
                [](Slider* slider, double original) { return original * slider->Value() / 100.0; });
            return row;
        }

        void FinishJobs(const Missing&)
        {
            const auto jobs = Jobs();
            for (const auto job : jobs)
                game::Call(job, "FinishTask");
            if (jobs.empty())
                Alert(L"Nobody's working");
            else
                Tell(std::format(L"Finished {}", jobs.size()));
        }

        Toggle* EndlessFilters()
        {
            auto* row = catalog::Make<Toggle>("base.upkeep.filters", "Infinite Filters", "The radiation filter never burns out");
            Lock(*row);
            row->tick = [row, pace = Pace(1000)]() mutable {
                const auto shield = game::HasSave() && pace.Due() ? game::System("P9RadiationShieldSubsystem") : nullptr;
                const auto full = shield ? game::Return<float>(shield, "GetItemRefillValue") : std::nullopt;
                const auto at = reflect::Offset("P9RadiationShieldSubsystem", "CurrentItemCapacity");
                // An empty one stays empty, so the shield still has to be started with a filter.
                if (full && at && ue::Read<float>(shield, *at) > 0 && ue::Read<float>(shield, *at) < *full)
                    std::memcpy(reinterpret_cast<uint8_t*>(shield) + *at, &*full, sizeof(float));
            };
            return row;
        }

        Slider* More(const char* id, const char* label, const char* help, float most, float step, const char* unit, double scale,
            const char* property)
        {
            auto* row = catalog::Make<Slider>(id, label, help, 0.0f, most, step, 0.0f, unit);
            Hold(row, {{"P9PolygonalScannerConfig", property}},
                [scale](Slider* slider, double original) { return original + slider->Value() * scale; });
            return row;
        }
    }

    void AddBase()
    {
        auto& page = catalog::AddPage("Base", "home");
        auto& tab = catalog::AddTab(page, "General");
        catalog::Add(tab, "Upkeep",
            {PostButton("base.upkeep.repair", "Repair Everything", "Fixes every worn module, free", &game::HasSave, &RepairAll),
                NoBreakdowns(),
                FixedToggle("base.upkeep.refund", "Full Refund", "Worn modules refund in full", 1,
                    {{Maintenance, "ModuleRefundCostMultiplierByMaintenanceState"}}),
                EndlessFilters()})
            .Look("wrench", "amber");
        catalog::Add(tab, "Work",
            {WorkSpeed(), MiningYield(), PostButton("base.work.finish", "Finish Jobs", "Completes what everyone is working on", &game::HasSave, &FinishJobs)})
            .Look("hammer", "blue");
        catalog::Add(tab, "Storage",
            {StorageSize("base.storage.general", "General", "Room for resources and items", Storage::General),
                StorageSize("base.storage.organics", "Organics Tank", "Room for organics", Storage::Organics)})
            .Look("crate", "teal");
        catalog::Add(tab, "Scanning",
            {More("base.scan.probes", "Extra Probes", "On top of what you can place now", 50, 1, "", 1, "PlacedScannersMaxCountDefaultValue"),
                More("base.scan.range", "Extra Range", "How much further probes connect", 100, 5, " m", 100,
                    "ScannerConnectionMaxDistanceInCentimetersDefaultValue")})
            .Look("radio", "purple");
    }
}
