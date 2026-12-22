#include "pages/common.h"
#include "pages/pages.h"

#include <algorithm>
#include <array>
#include <map>

namespace ttam::pages
{
    namespace
    {
        // The research being worked on, or null.
        ue::UObject* Task()
        {
            const auto research = game::Research();
            const auto task = research ? game::Return<ue::UObject*>(research, "GetResearchTaskInProgress").value_or(nullptr) : nullptr;
            return task && game::Return<bool>(task, "WasStarted").value_or(false) ? task : nullptr;
        }

        bool Finish(ue::UObject* task)
        {
            return game::Call(task, "FinishTask") && game::Return<bool>(task, "WasFinished").value_or(false);
        }

        Toggle* Instant()
        {
            auto* row = catalog::Make<Toggle>("research.speed.instant", "Instant Research", "Done as soon as someone starts it");
            Lock(*row);
            row->tick = [] {
                if (const auto task = Task())
                    Finish(task);
            };
            return row;
        }

        std::vector<ue::UObject*> Technologies(ue::UObject* research)
        {
            std::vector<ue::UObject*> found;
            // The rest of the config's lists are story research, which can break a quest out of order.
            for (const auto config : game::Assets("P9ResearchConfig"))
                for (const char* list : {"ResearchAvailableFromStartGame", "ResearchDiscoveredFromStartGame"})
                    if (const auto types = game::Read<ue::TArray<ue::UObject*>>(config, "P9ResearchConfig", list))
                        for (int32_t i = 0; types->Data && i < types->Num; ++i)
                            if (types->Data[i] && std::ranges::find(found, types->Data[i]) == found.end())
                                found.push_back(types->Data[i]);
            return research ? found : std::vector<ue::UObject*>{};
        }

        // Written and read on the game thread. An entry's key is its place here plus one.
        std::vector<engine::Weak> listed;

        std::string TextOf(ue::UObject* object, const char* className, const char* field)
        {
            const auto text = object ? game::Read<ue::FText>(object, className, field) : std::nullopt;
            return text ? game::TextString(*text) : std::string{};
        }

        enum Known
        {
            Researched,
            Queued,
            NotYet,
        };

        int State(ue::UObject* research, ue::UObject* type)
        {
            const auto state = game::Return<uint8_t>(research, "GetResearchState", [type](game::Params& params) {
                return params.Set<ue::UObject*>("Technology", type);
            }).value_or(0);
            return state == 4 ? Researched : state == 3 ? Queued : NotYet;
        }

        // An index into the browser's categories, or -1 for a kind that isn't listed.
        int CategoryIndex(ue::UObject* category)
        {
            const std::string name = category ? engine::Name(category) : std::string{};
            constexpr std::array Kinds{"_Base", "_Exploration", "_Mining"};
            const auto it = std::ranges::find_if(Kinds, [&](const char* kind) { return name.ends_with(kind); });
            return it == Kinds.end() ? -1 : static_cast<int>(it - Kinds.begin());
        }

        void Refill(Browser* browser)
        {
            struct About
            {
                std::string name;
                std::string about;
                std::string group;
                int category = -1;
            };
            static std::map<ue::UObject*, About> known;
            const auto research = game::Research();
            std::vector<xt::browse::Entry> entries;
            listed.clear();
            for (const auto type : Technologies(research))
            {
                const auto it = known.find(type);
                if (it == known.end())
                {
                    const auto defaults = ue::Read<ue::UObject*>(type, ue::off::ClassDefaultObject);
                    const auto category = game::Read<ue::UObject*>(defaults, "P9Technology", "Category").value_or(nullptr);
                    // The game's own getter fills in the numbers the raw text leaves as names.
                    const auto about = game::Return<ue::FText>(defaults, "GetDescription");
                    About fresh{TextOf(defaults, "P9Technology", "Name"), about ? game::TextString(*about) : std::string{},
                        TextOf(category, "P9TechnologyCategory", "Name"), CategoryIndex(category)};
                    if (fresh.name.empty())
                        fresh.name = engine::Name(type);
                    known.emplace(type, std::move(fresh));
                }
                const auto& about = known.at(type);
                listed.push_back(engine::MakeWeak(type));
                xt::browse::Entry entry;
                entry.key = listed.size();
                entry.name = about.name;
                entry.about = about.about;
                entry.group = about.group;
                entry.category = about.category;
                entry.tags = engine::Name(type);
                entry.state = State(research, type);
                if (entry.state != NotYet)
                    entry.detail = browser->states[static_cast<size_t>(entry.state)];
                entries.push_back(std::move(entry));
            }
            std::ranges::stable_sort(entries, {}, &xt::browse::Entry::group);
            browser->Set(std::move(entries));
        }

        xt::browse::Outcome Learn(const xt::browse::Entry& entry, int)
        {
            const auto research = game::Research();
            const auto type = entry.key && entry.key <= listed.size() ? listed[entry.key - 1].Get() : nullptr;
            if (!research || !type)
                return {"Load a save first", true};
            // One in the lab's queue is finished there, so its task doesn't stay behind.
            if (State(research, type) == Queued)
                if (const auto queue = game::Return<ue::TArray<ue::UObject*>>(research, "GetAllTaskInQueue"))
                    Finish(game::Return<ue::UObject*>(research, "GetTaskWithTechnology", [&](game::Params& params) {
                        return params.Set("TaskArray", *queue) && params.Set<ue::UObject*>("Technology", type);
                    }).value_or(nullptr));
            if (State(research, type) != Researched)
                game::Call(research, "DiscoverTechnology", [type](game::Params& params) { return params.Set<ue::UObject*>("Technology", type); });
            if (State(research, type) != Researched)
                return {"The game won't allow it yet", true};
            return {entry.name + " is done"};
        }
    }

    void AddResearch()
    {
        auto& page = catalog::AddPage("Research", "flask");
        auto& tab = catalog::AddTab(page, "General");
        catalog::Add(tab, "Speed",
            {Instant(), PostButton("research.speed.finish", "Finish Current", "Completes the research in progress",
                            &game::HasSave, [](const Missing&) {
                                const auto task = Task();
                                if (!task)
                                    Alert(L"No research in progress");
                                else if (!Finish(task))
                                    Alert(L"Couldn't finish it");
                            })})
            .Look("flask", "purple");

        auto* browser = catalog::Make<Browser>("research.list.all", "Technologies", "Everything that can be researched");
        browser->categories = {{"Base", "home", "blue"}, {"Exploration", "compass", "emerald"}, {"Economy", "hammer", "amber"}};
        browser->states = {"Researched", "Queued", "Missing"};
        browser->primary.label = "Research";
        browser->primary.help = "Done at once, for free";
        browser->primary.confirm = "Researches this now, for free. It stays in your save.";
        browser->primary.run = [browser](const xt::browse::Entry& entry, int count) {
            const auto said = Learn(entry, count);
            Refill(browser);
            return said;
        };
        browser->lock = [](const xt::browse::Entry& entry) { return entry.state == Researched ? std::string("Already researched") : std::string(); };
        browser->wait = NeedsGame();
        catalog::AddBrowser(page, "Technologies", browser);
        ticker::WhileMenuOpen([browser] {
            static ULONGLONG last = 0;
            const ULONGLONG now = GetTickCount64();
            if (!browser->Listed() || now - last < 1000 || !game::HasSave())
                return;
            last = now;
            Refill(browser);
        });
    }
}
