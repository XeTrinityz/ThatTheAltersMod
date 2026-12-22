#include "pages/common.h"
#include "pages/jobs.h"
#include "pages/pages.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "xt/core/log.h"

namespace ttam::pages
{
    namespace
    {
        constexpr float Strong = 0.9f;
        constexpr int32_t EveryAlter = 10;

        using jobs::Everyone;

        ue::UObject* Mood(ue::UObject* alter)
        {
            return game::Return<ue::UObject*>(alter, "GetMoodComponent").value_or(nullptr);
        }

        ue::UObject* RadiationOf(ue::UObject* alter)
        {
            const auto found = game::ComponentsOf(alter, "P9RadiationComponent");
            return found.empty() ? nullptr : found.front();
        }

        std::vector<ue::UObject*> Afflictions(ue::UObject* alter)
        {
            std::vector<ue::UObject*> found;
            if (const auto component = game::Read<ue::UObject*>(alter, "P9CloneCharacterBase", "AfflictionsComponent").value_or(nullptr))
                game::Call(
                    component, "GetCurrentAfflictions", [](game::Params&) { return true; },
                    [&found](game::Params& params) { found = params.Array<ue::UObject*>("ReturnValue"); });
            return found;
        }

        std::vector<ue::UObject*> ArrayOf(ue::UObject* object, const char* className, const char* field)
        {
            const auto list = object ? game::Read<ue::TArray<ue::UObject*>>(object, className, field) : std::nullopt;
            if (!list || !list->Data || list->Num <= 0)
                return {};
            return std::vector<ue::UObject*>(list->Data, list->Data + list->Num);
        }

        struct Feeling
        {
            const char* name;
            const char* group;
        };
        constexpr std::array<Feeling, 4> Feelings{{
            {"Happy", "BP_EmotionGroupSatisfaction_C"},
            {"Sad", "BP_EmotionGroupSadness_C"},
            {"Angry", "BP_EmotionGroupAnger_C"},
            {"Afraid", "BP_EmotionGroupFear_C"},
        }};

        std::vector<std::string> FeelingNames()
        {
            std::vector<std::string> names;
            for (const auto& feeling : Feelings)
                names.push_back(feeling.name);
            return names;
        }

        // Leaves them with one feeling and none of the others, then has the game work out the mood again.
        void Feel(ue::UObject* alter, int which)
        {
            const auto mood = Mood(alter);
            const auto wantedGroup = engine::FindClass(Feelings[static_cast<size_t>(which)].group);
            if (!mood || !wantedGroup)
                return;
            std::vector<ue::UObject*> groups;
            game::Call(
                mood, "GetEmotionsGroups", [](game::Params&) { return true; },
                [&groups](game::Params& params) { groups = params.Array<ue::UObject*>("ReturnValue"); });
            bool changed = false;
            for (const auto group : groups)
            {
                const bool chosen = group && engine::IsA(group, wantedGroup);
                for (const auto emotion : ArrayOf(group, "P9EmotionGroup", "Emotions"))
                {
                    const float now = game::Read<float>(emotion, "P9Emotion", "EmotionValue").value_or(0);
                    const float wanted = chosen ? std::max(now, Strong) : 0.0f;
                    if (now == wanted)
                        continue;
                    changed = true;
                    game::Call(emotion, "SetValue", [wanted](game::Params& params) { return params.Set("Value", wanted); });
                }
            }
            if (changed)
                game::Call(mood, "FindDominantEmotionGroups");
        }

        void Cleanse(ue::UObject* alter)
        {
            const auto component = RadiationOf(alter);
            const float now = component ? game::Read<float>(component, "P9RadiationComponent", "Radiation").value_or(0) : 0;
            if (now > 0)
                game::Call(component, "AddRadiation", [now](game::Params& params) { return params.Set("Value", -now); });
        }

        void Heal(ue::UObject* alter)
        {
            Cleanse(alter);
            const auto component = game::Read<ue::UObject*>(alter, "P9CloneCharacterBase", "AfflictionsComponent").value_or(nullptr);
            constexpr uint8_t Healing = 1;
            for (const auto affliction : Afflictions(alter))
                if (const auto data = game::Read<ue::UObject*>(affliction, "P9Affliction", "AfflictionData").value_or(nullptr))
                    game::Call(component, "RemoveAffliction", [data](game::Params& params) {
                        return params.Set<ue::UObject*>("AfflictionData", data) && params.Set("AfflictionCause", Healing);
                    });
        }

        Toggle* Keep(const char* id, const char* label, const char* help, void (*act)(ue::UObject*))
        {
            auto* row = catalog::Make<Toggle>(id, label, help);
            Lock(*row);
            row->tick = [act, pace = Pace(1000)]() mutable {
                if (game::HasSave() && pace.Due())
                    for (const auto alter : Everyone())
                        act(alter);
            };
            return row;
        }

        Choice* KeepMood()
        {
            auto names = FeelingNames();
            names.insert(names.begin(), "Off");
            auto* row = catalog::Make<Choice>("alters.mood.keep", "Keep Mood", "Everyone stays in one mood", std::move(names));
            Lock(*row);
            row->tick = [row, pace = Pace(1000)]() mutable {
                if (const int which = row->Index() - 1; which >= 0 && game::HasSave() && pace.Due())
                    for (const auto alter : Everyone())
                        Feel(alter, which);
            };
            return row;
        }

        Choice* SetMood()
        {
            auto* row = catalog::Make<Choice>("alters.mood.set", "Set Mood", "Changes everyone's mood now", FeelingNames());
            row->saved = false;
            Lock(*row);
            row->run = [row] {
                PostJob([which = row->Index()] {
                    const auto alters = Everyone();
                    for (const auto alter : alters)
                        Feel(alter, which);
                    if (alters.empty())
                        Alert(L"No alters yet");
                });
            };
            Reporting(*row);
            return row;
        }

        // The game ends the wait itself, the way it does when the time is up.
        Toggle* InstantAlter()
        {
            auto* row = catalog::Make<Toggle>("alters.womb.instant", "Instant Alter", "Ready as soon as you start one");
            Lock(*row);
            row->tick = [pace = Pace(500)]() mutable {
                constexpr uint8_t InProgress = 1;
                const auto womb = game::HasSave() && !game::Saving() && pace.Due() ? game::System("P9ClonariumSystem") : nullptr;
                if (womb && game::Return<uint8_t>(womb, "GetClonariumState").value_or(0) == InProgress)
                    log::Info("womb finished {}", game::Return<bool>(womb, "FinishCreatingCloneImmediately").value_or(false));
            };
            return row;
        }

        // Written and read on the game thread. An entry's key is its place here plus one.
        std::vector<engine::Weak> listed;

        void Refill(Browser* browser)
        {
            std::vector<xt::browse::Entry> entries;
            listed.clear();
            for (const auto alter : Everyone())
            {
                listed.push_back(engine::MakeWeak(alter));
                xt::browse::Entry entry;
                entry.key = listed.size();
                entry.name = jobs::NameOf(alter);
                const auto mood = Mood(alter);
                if (const auto about = mood ? game::Return<ue::FText>(mood, "GetDescription") : std::nullopt)
                    entry.about = game::TextString(*about);
                const std::string job = jobs::JobOf(alter);
                entry.about += (entry.about.empty() ? "" : "\n") + (job.empty() ? std::string("No job.") : "Works at " + job + ".");
                for (const auto affliction : Afflictions(alter))
                    if (const auto data = game::Read<ue::UObject*>(affliction, "P9Affliction", "AfflictionData").value_or(nullptr))
                        if (const auto name = game::Read<ue::FText>(data, "P9AfflictionData", "Name"))
                            entry.detail += (entry.detail.empty() ? "" : ", ") + game::TextString(*name);
                if (entry.detail.empty())
                    entry.detail = "Healthy";
                const auto radiation = RadiationOf(alter);
                entry.values[0] = mood ? game::Return<float>(mood, "GetMoodValue").value_or(0) * 100.0f : 0;
                entry.values[1] = radiation ? game::Read<float>(radiation, "P9RadiationComponent", "Radiation").value_or(0) : 0;
                entries.push_back(std::move(entry));
            }
            browser->Set(std::move(entries));
        }

        template <class Do>
        xt::browse::Outcome Act(Browser* browser, const xt::browse::Entry& entry, Do act, const char* said)
        {
            const auto alter = entry.key && entry.key <= listed.size() ? listed[entry.key - 1].Get() : nullptr;
            if (!alter || !game::HasSave())
                return {"Load a save first", true};
            act(alter);
            Refill(browser);
            return {said};
        }

        // The limit is kept in the save and each upgrade of the Womb adds one, so the game's own goes back before a save.
        Toggle* AlterLimit()
        {
            struct Limit
            {
                engine::Weak system;
                int32_t original = 0;
                int32_t written = 0;
            };
            auto* row = catalog::Make<Toggle>("alters.womb.limit", "Room for All Ten", "Create every alter in one run");
            Lock(*row);
            const auto held = std::make_shared<Limit>();
            const auto lower = [held] {
                const auto system = held->system.Get();
                const auto at = reflect::Offset("P9ClonariumSystem", "MaxNumberOfAlter");
                if (system && at)
                {
                    const int32_t limit = held->original + ue::Read<int32_t>(system, *at) - held->written;
                    std::memcpy(reinterpret_cast<uint8_t*>(system) + *at, &limit, sizeof(limit));
                }
                *held = {};
            };
            row->tick = [held, pace = Pace(250)]() mutable {
                const auto system = game::HasSave() && !game::Saving() && pace.Due() ? game::System("P9ClonariumSystem") : nullptr;
                const auto at = reflect::Offset("P9ClonariumSystem", "MaxNumberOfAlter");
                const int32_t now = system && at ? ue::Read<int32_t>(system, *at) : 0;
                if (now <= 0)
                    return;
                if (held->system.Get() != system)
                    *held = {engine::MakeWeak(system), now, now};
                held->original += now - held->written;
                held->written = std::max(held->original, EveryAlter);
                if (held->written != now)
                {
                    std::memcpy(reinterpret_cast<uint8_t*>(system) + *at, &held->written, sizeof(int32_t));
                    log::Info("alter limit is {}, now {}", held->original, held->written);
                }
            };
            row->restore = lower;
            game::BeforeSave(lower);
            return row;
        }

        void ForAll(void (*act)(ue::UObject*), const wchar_t* said)
        {
            const auto alters = Everyone();
            for (const auto alter : alters)
                act(alter);
            if (alters.empty())
                Alert(L"No alters yet");
            else
                Tell(said);
        }
    }

    void AddAlters()
    {
        auto& page = catalog::AddPage("Alters", "users");
        auto& tab = catalog::AddTab(page, "General");
        catalog::Add(tab, "Mood",
            {KeepMood(), SetMood()})
            .Look("heart", "rose");
        catalog::Add(tab, "Health",
            {Keep("alters.health.radiation", "No Radiation", "Alters never build any up", &Cleanse),
                PostButton("alters.health.heal", "Heal Everyone", "Cures injuries, illness and radiation", &game::HasSave,
                    [](const Missing&) { ForAll(&Heal, L"Everyone's healthy"); })})
            .Look("medkit", "emerald");

        jobs::AddWork(tab);
        catalog::Add(tab, "The Womb", {AlterLimit(), InstantAlter()}).Look("users", "purple");

        auto* browser = catalog::Make<Browser>("alters.list.all", "Alters", "Everyone in the base");
        browser->categories = {{"Alter", "user", "cyan"}};
        browser->columns = {{"Mood", "%", {}}, {"Radiation", "%", {}}};
        browser->primary.label = "Heal";
        browser->primary.help = "Cures injuries, illness and radiation";
        browser->primary.run = [browser](const xt::browse::Entry& entry, int) { return Act(browser, entry, &Heal, "Healed"); };
        static Choice mood("alters.list.mood", "Mood", "What Set Mood changes it to", FeelingNames());
        mood.saved = false;
        browser->more = [](const xt::browse::Entry&) { return std::vector<Feature*>{&mood}; };
        browser->secondary.label = "Set Mood";
        browser->secondary.help = "Changes how they feel now";
        browser->secondary.run = [browser](const xt::browse::Entry& entry, int) {
            const int which = mood.Index();
            return Act(browser, entry, [which](ue::UObject* alter) { Feel(alter, which); }, Feelings[static_cast<size_t>(which)].name);
        };
        browser->wait = NeedsGame();
        catalog::AddBrowser(page, "Everyone", browser);
        jobs::AddList(page);
        ticker::WhileMenuOpen([browser, pace = Pace(1000)]() mutable {
            if (browser->Listed() && game::HasSave() && pace.Due())
                Refill(browser);
        });
    }
}
