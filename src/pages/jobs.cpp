#include "pages/jobs.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>

#include "pages/common.h"
#include "xt/core/log.h"

namespace ttam::pages::jobs
{
    namespace
    {
        constexpr const char* Place = "P9WorkplaceComponent";
        constexpr const char* BestFit = "Best Fit";

        // Reading an FText leaves a little memory behind, so each name is read once.
        std::string Remembered(std::map<ue::UObject*, std::pair<engine::Weak, std::string>>& known, ue::UObject* object,
            const std::function<std::optional<ue::FText>()>& read)
        {
            const auto it = known.find(object);
            if (it != known.end() && it->second.first.Get() == object)
                return it->second.second;
            const auto text = read();
            std::string name = text ? game::TextString(*text) : std::string{};
            std::ranges::replace(name, '\n', ' ');
            if (!name.empty())
                known[object] = {engine::MakeWeak(object), name};
            return name;
        }

        std::string PlaceName(ue::UObject* place)
        {
            static std::map<ue::UObject*, std::pair<engine::Weak, std::string>> known;
            return Remembered(known, place, [place] {
                return game::Return<ue::FText>(place, "GetWorkplaceName", [](game::Params& params) { return params.Set("bWithModuleIndex", true); });
            });
        }

        bool Is(ue::UObject* object, const char* function)
        {
            return game::Return<bool>(object, function).value_or(false);
        }

        ue::UObject* WorkerAt(ue::UObject* place)
        {
            return game::Return<ue::UObject*>(place, "GetAssignedClone").value_or(nullptr);
        }

        ue::UObject* PlaceOf(ue::UObject* alter)
        {
            return game::Return<ue::UObject*>(game::Work(), "GetAssignedWorkplace", [alter](game::Params& params) {
                return params.Set<ue::UObject*>("Clone", alter);
            }).value_or(nullptr);
        }

        bool Fits(ue::UObject* place, ue::UObject* alter)
        {
            return game::Return<bool>(place, "CanCloneBeAssigned", [alter](game::Params& params) {
                return params.Set<ue::UObject*>("Clone", alter);
            }).value_or(false);
        }

        // False for someone the game keeps in a bed or a cell.
        bool CanLeave(ue::UObject* place)
        {
            return game::Return<bool>(game::Work(), "CanDismissAlterFromWorkplace", [place](game::Params& params) {
                return params.Set<ue::UObject*>("Workplace", place);
            }).value_or(false);
        }

        // The jobs the game's own assignment screen shows. The rest are deposits mined by hand and storm repairs.
        std::vector<ue::UObject*> Places()
        {
            std::vector<ue::UObject*> all;
            game::Call(
                game::Work(), "GetAllWorkplaces", [](game::Params&) { return true; },
                [&all](game::Params& params) { all = params.Array<ue::UObject*>("ReturnValue"); });
            std::erase_if(all, [](ue::UObject* place) {
                return !place || !game::Read<bool>(place, Place, "bIsConstructed").value_or(false) ||
                       !game::Read<bool>(place, Place, "bIsEnabled").value_or(false) || !Is(place, "CanBeVisibleOnUI") ||
                       !Is(place, "CanBeAssigned");
            });
            return all;
        }

        // How much an alter's skills help with a job, by the game's own numbers.
        float SkillAt(ue::UObject* alter, ue::UObject* place)
        {
            struct Impact
            {
                ue::UObject* type;
                float value;
            };
            const auto wanted = game::Return<ue::UObject*>(place, "GetEfficiencyType").value_or(nullptr);
            const auto component = game::Read<ue::UObject*>(alter, "P9CloneCharacterBase", "SkillComponent").value_or(nullptr);
            const auto skills = component ? game::Read<ue::TArray<ue::UObject*>>(component, "P9SkillComponent", "OwnedSkills") : std::nullopt;
            float total = 0;
            for (int32_t i = 0; wanted && skills && skills->Data && i < skills->Num; ++i)
                if (const auto impacts = skills->Data[i] ? game::Read<ue::TArray<Impact>>(skills->Data[i], "P9Skill", "SkillImpact") : std::nullopt)
                    for (int32_t j = 0; impacts->Data && j < impacts->Num; ++j)
                        if (impacts->Data[j].type == wanted)
                            total += impacts->Data[j].value;
            return total;
        }

        // Nothing to do, or a job with nothing left in it.
        bool Idle(ue::UObject* alter)
        {
            if (Is(alter, "IsInHospital") || Is(alter, "IsInIsolationRoom"))
                return false;
            const auto place = PlaceOf(alter);
            return !place || (CanLeave(place) && !Is(place, "HasAnyWorkToBeDone"));
        }

        void SendOff(ue::UObject* alter, bool tell)
        {
            game::Call(game::Work(), "DismissCloneFromWorkplace", [&](game::Params& params) {
                return params.Set<ue::UObject*>("Clone", alter) && params.Set("bBroadcastAssignmentChanged", tell);
            });
        }

        bool Assign(ue::UObject* alter, ue::UObject* place)
        {
            return game::Return<bool>(game::Work(), "AssignCloneToWorkplace", [&](game::Params& params) {
                return params.Set<ue::UObject*>("Clone", alter) && params.Set<ue::UObject*>("Workplace", place);
            }).value_or(false);
        }

        xt::browse::Outcome Put(ue::UObject* alter, ue::UObject* place)
        {
            const std::string name = NameOf(alter);
            const auto before = PlaceOf(alter);
            const auto other = WorkerAt(place);
            if (before == place)
                return {name + " already works there", true};
            if (before && !CanLeave(before))
                return {name + " can't leave right now", true};
            if (!Fits(place, alter))
                return {name + " can't work there right now", true};
            if (other)
                game::Call(game::Work(), "SwapClonesAssignment", [&](game::Params& params) {
                    return params.Set<ue::UObject*>("NewClone", alter) && params.Set<ue::UObject*>("PreviousClone", other) &&
                           params.Set<ue::UObject*>("Workplace", place);
                });
            else
            {
                // The game turns away anyone who still has a job.
                if (before)
                    SendOff(alter, false);
                if (!Assign(alter, place) && before)
                    Assign(alter, before);
            }
            if (WorkerAt(place) != alter)
                return {"The game won't allow it", true};
            log::Info("{} now works at {}", name, PlaceName(place));
            return {std::format("{} is on it", name)};
        }

        ue::UObject* Best(ue::UObject* place, const std::vector<ue::UObject*>& alters)
        {
            ue::UObject* best = nullptr;
            std::pair<bool, float> most;
            for (const auto alter : alters)
            {
                const auto before = PlaceOf(alter);
                if (before == place || (before && !CanLeave(before)) || !Fits(place, alter))
                    continue;
                const std::pair rank{Idle(alter), SkillAt(alter, place)};
                if (!best || rank > most)
                {
                    best = alter;
                    most = rank;
                }
            }
            return best;
        }

        // Gives idle alters the open jobs that have work, the best match first.
        int FillOpen()
        {
            auto idle = Everyone();
            std::erase_if(idle, [](ue::UObject* alter) { return !Idle(alter); });
            if (idle.empty())
                return 0;
            auto open = Places();
            std::erase_if(open, [](ue::UObject* place) {
                return WorkerAt(place) || Is(place, "IsWorkCurrentlyOngoing") || !Is(place, "HasAnyWorkToBeDone");
            });

            struct Match
            {
                ue::UObject* alter;
                ue::UObject* place;
                float skill;
            };
            std::vector<Match> matches;
            for (const auto place : open)
                for (const auto alter : idle)
                    if (Fits(place, alter))
                        matches.push_back({alter, place, SkillAt(alter, place)});
            std::ranges::stable_sort(matches, std::ranges::greater{}, &Match::skill);
            std::vector<ue::UObject*> taken;
            int filled = 0;
            for (const auto& [alter, place, skill] : matches)
            {
                if (std::ranges::find_first_of(taken, std::array{alter, place}) != taken.end() || Put(alter, place).failed)
                    continue;
                taken.insert(taken.end(), {alter, place});
                ++filled;
            }
            return filled;
        }

        const char* Problem(ue::UObject* place)
        {
            constexpr std::array Warnings{"Storage is full.", "Nothing is queued.", "Work is waiting for someone.",
                "The module is broken.", "Needs a repair kit.", "Nothing to repair."};
            const auto warning = game::Return<uint8_t>(place, "GetWorkplaceWarning").value_or(255);
            return warning < Warnings.size() ? Warnings[warning] : nullptr;
        }

        const char* Glyph(ue::UObject* place)
        {
            constexpr std::pair<const char*, const char*> Glyphs[]{{"Production", "hammer"}, {"Cooking", "campfire"},
                {"Research", "flask"}, {"Refining", "flame"}, {"Maintenance", "wrench"}, {"Mining", "crosshair"},
                {"Medic", "medkit"}, {"Botany", "tree"}};
            const auto type = game::Return<ue::UObject*>(place, "GetEfficiencyType").value_or(nullptr);
            const std::string name = type ? engine::Name(type) : std::string{};
            for (const auto& [part, glyph] : Glyphs)
                if (name.find(part) != std::string::npos)
                    return glyph;
            return "";
        }

        enum State
        {
            Staffed,
            Open,
        };

        struct Listed
        {
            engine::Weak place;
            std::vector<engine::Weak> alters;
            std::vector<std::string> names;
        };

        // The list is made on the game thread and the picker reads it on the render thread.
        std::mutex lock;
        std::map<uint64_t, Listed> listed;
        // Who the picker is on, or null for the best fit.
        engine::Weak picked;
        std::unique_ptr<Choice> picker;

        void Refill(Browser* browser)
        {
            const auto alters = Everyone();
            std::vector<xt::browse::Entry> entries;
            std::map<uint64_t, Listed> fresh;
            std::map<std::string, int> seen;
            for (const auto place : Places())
            {
                xt::browse::Entry entry;
                entry.key = reinterpret_cast<uint64_t>(place);
                entry.name = PlaceName(place);
                if (const int count = ++seen[entry.name]; count > 1)
                    entry.name += std::format(" {}", count);
                entry.category = game::Return<ue::UObject*>(place, "GetModule").value_or(nullptr) ? 0 : 1;
                entry.symbol = Glyph(place);
                const auto worker = WorkerAt(place);
                entry.state = worker ? Staffed : Open;
                entry.detail = worker ? NameOf(worker) : "Open";
                entry.about = worker ? NameOf(worker) + " works here." : std::string("Nobody works here.");
                if (const auto problem = Problem(place))
                    entry.about += std::string(" ") + problem;

                Listed row{engine::MakeWeak(place), {{}}, {BestFit}};
                for (const auto alter : alters)
                    if (alter != worker && Fits(place, alter))
                    {
                        row.alters.push_back(engine::MakeWeak(alter));
                        row.names.push_back(NameOf(alter));
                    }
                fresh.emplace(entry.key, std::move(row));
                entries.push_back(std::move(entry));
            }
            {
                std::scoped_lock guard(lock);
                listed = std::move(fresh);
            }
            browser->Set(std::move(entries));
        }

        std::vector<Feature*> Picker(const xt::browse::Entry& entry)
        {
            std::scoped_lock guard(lock);
            const auto it = listed.find(entry.key);
            if (it == listed.end())
                return {};
            static uint64_t shown = 0;
            picker->SetOptions(it->second.names);
            if (shown != entry.key)
                picker->Pick(0);
            shown = entry.key;
            picked = it->second.alters[static_cast<size_t>(picker->Index())];
            return {picker.get()};
        }

        ue::UObject* PlaceFor(const xt::browse::Entry& entry)
        {
            std::scoped_lock guard(lock);
            const auto it = listed.find(entry.key);
            return it != listed.end() && game::HasSave() ? it->second.place.Get() : nullptr;
        }

        xt::browse::Outcome Staff(const xt::browse::Entry& entry)
        {
            const auto place = PlaceFor(entry);
            if (!place)
                return {"That job is gone", true};
            engine::Weak chosen;
            {
                std::scoped_lock guard(lock);
                chosen = picked;
            }
            const auto alter = chosen.object ? chosen.Get() : Best(place, Everyone());
            return alter ? Put(alter, place) : xt::browse::Outcome{"Nobody can take it", true};
        }

        xt::browse::Outcome Clear(const xt::browse::Entry& entry)
        {
            const auto place = PlaceFor(entry);
            const auto worker = place ? WorkerAt(place) : nullptr;
            if (!worker)
                return {"Nobody works there", true};
            if (!CanLeave(place))
                return {NameOf(worker) + " can't leave right now", true};
            SendOff(worker, true);
            if (WorkerAt(place) == worker)
                return {"The game won't allow it", true};
            return {NameOf(worker) + " is free"};
        }
    }

    std::vector<ue::UObject*> Everyone()
    {
        std::vector<ue::UObject*> alters;
        game::Call(
            game::Characters(), "GetSpawnedClones", [](game::Params& params) { return params.Set("IncludeOutsiders", false); },
            [&alters](game::Params& params) { alters = params.Array<ue::UObject*>("ReturnValue"); });
        std::erase(alters, nullptr);
        return alters;
    }

    std::string NameOf(ue::UObject* alter)
    {
        static std::map<ue::UObject*, std::pair<engine::Weak, std::string>> known;
        return Remembered(known, alter, [alter] { return game::Read<ue::FText>(alter, "P9CloneCharacterBase", "AlterName"); });
    }

    std::string JobOf(ue::UObject* alter)
    {
        const auto place = PlaceOf(alter);
        return place ? PlaceName(place) : std::string{};
    }

    void AddWork(xt::catalog::Tab& tab)
    {
        auto* busy = catalog::Make<Toggle>("alters.work.busy", "Keep Everyone Busy", "Idle alters take jobs that have work");
        Lock(*busy);
        busy->tick = [pace = Pace(5000)]() mutable {
            if (game::HasSave() && !game::Saving() && pace.Due())
                FillOpen();
        };
        catalog::Add(tab, "Work",
            {PostButton("alters.work.fill", "Fill Open Jobs", "Puts idle alters where there's work", &game::HasSave,
                 [](const Missing&) {
                     if (const int filled = FillOpen())
                         Tell(std::format(L"Filled {}", filled));
                     else
                         Alert(L"No idle alter fits an open job");
                 }),
                busy,
                // The most the game's own overtime gives, so nobody counts as overworked either.
                FixedToggle("alters.work.shifts", "Full Shifts", "Everyone can work 12 hours a day", 12, {{"P9WorkCapacity", "WorkHours"}})})
            .Look("clipboard", "blue");
    }

    void AddList(xt::catalog::Page& page)
    {
        picker = std::make_unique<Choice>("alters.jobs.alter", "Alter", "Who gets the job", std::vector<std::string>{BestFit});
        picker->saved = false;

        auto* browser = catalog::Make<Browser>("alters.jobs.list", "Jobs", "Every job an alter can have");
        browser->categories = {{"Base", "home", "blue"}, {"Outposts", "beacon", "amber"}};
        browser->states = {"Staffed", "Open"};
        browser->more = &Picker;
        browser->primary.label = "Assign";
        browser->primary.help = "Whoever has it now is freed";
        browser->primary.run = [browser](const xt::browse::Entry& entry, int) {
            const auto said = Staff(entry);
            Refill(browser);
            return said;
        };
        browser->secondary.label = "Clear Job";
        browser->secondary.help = "Frees whoever works there";
        browser->secondary.run = [browser](const xt::browse::Entry& entry, int) {
            const auto said = Clear(entry);
            Refill(browser);
            return said;
        };
        browser->wait = NeedsGame();
        catalog::AddBrowser(page, "Jobs", browser);
        browser->runSecond->block = Also(browser->runSecond->block, [browser]() -> std::string {
            const auto entry = browser->SelectedEntry();
            return entry && entry->state == Open ? "Nobody works here" : "";
        });
        ticker::WhileMenuOpen([browser, pace = Pace(1000)]() mutable {
            if (browser->Listed() && game::HasSave() && pace.Due())
                Refill(browser);
        });
    }
}
