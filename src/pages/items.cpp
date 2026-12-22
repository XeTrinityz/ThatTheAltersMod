#include "pages/common.h"
#include "pages/pages.h"

#include "xt/core/log.h"

namespace ttam::pages
{
    namespace
    {
        bool Flag(ue::UObject* type, const char* className, const char* field)
        {
            const auto defaults = ue::Read<ue::UObject*>(type, ue::off::ClassDefaultObject);
            return defaults && game::Read<bool>(defaults, className, field).value_or(false);
        }

        std::vector<ue::UObject*> Classes(const char* function, const char* out)
        {
            std::vector<ue::UObject*> found;
            game::Call(
                game::Resources(), function, [](game::Params&) { return true; },
                [&](game::Params& params) { found = params.Array<ue::UObject*>(out); });
            return found;
        }

        // The game's own GetAllItemClasses reads the asset folders and finds none in a packed build.
        std::vector<ue::UObject*> ItemClasses()
        {
            std::vector<ue::UObject*> found;
            const auto item = reinterpret_cast<const ue::UStruct*>(engine::FindClass("P9Item"));
            for (const auto type : game::Assets("BlueprintGeneratedClass"))
            {
                auto walk = reinterpret_cast<const ue::UStruct*>(type);
                while (walk && walk != item)
                    walk = ue::SuperOf(walk);
                // The base types have no name.
                const auto defaults = item && walk ? ue::Read<ue::UObject*>(type, ue::off::ClassDefaultObject) : nullptr;
                const auto name = defaults ? game::Read<ue::FText>(defaults, "P9Item", "Name") : std::nullopt;
                if (name && !engine::Name(type).starts_with("SKEL_") && game::TypeName(type) != engine::Name(type))
                    found.push_back(type);
            }
            return found;
        }

        int32_t Count(const char* function, const char* param, ue::UObject* type)
        {
            return game::Return<int32_t>(game::Resources(), function,
                [&](game::Params& params) { return params.Set<ue::UObject*>(param, type); }).value_or(0);
        }

        enum Kind
        {
            Resource,
            Item,
            Collectible,
        };

        // Written and read on the game thread. An entry's key is its place here plus one.
        std::vector<std::pair<engine::Weak, Kind>> listed;

        void Refill(Browser* browser)
        {
            std::vector<xt::browse::Entry> entries;
            listed.clear();
            const auto add = [&](ue::UObject* type, Kind kind) {
                if (!type)
                    return;
                const bool item = kind != Resource;
                const char* className = item ? "P9Item" : "P9ResourceType";
                // A story item in the wrong place can block its quest.
                if (Flag(type, className, item ? "bQuestItem" : "bQuestResource"))
                    return;
                listed.emplace_back(engine::MakeWeak(type), kind);
                xt::browse::Entry entry;
                entry.key = listed.size();
                entry.name = game::TypeName(type);
                entry.tags = engine::Name(type);
                entry.category = kind;
                entry.values[0] = static_cast<float>(item ? Count("GetItemCount", "ItemToFind", type)
                                                                  : Count("GetResourceCount", "ResourceType", type));
                entries.push_back(std::move(entry));
            };
            for (const auto type : Classes("GetAllResourceClasses", "ResourceTypes"))
                add(type, Resource);
            for (const auto type : ItemClasses())
            {
                const auto name = engine::Name(type);
                // The ALX ones are recipes that turn it into something else. The other two were cut and have no real name.
                const auto is = [&name](const char* part) { return name.find(part) != std::string::npos; };
                if (!is("_ALX_") && !is("EasterEgg") && !is("FirstAidKit"))
                    add(type, is("Collectible") ? Collectible : Item);
            }
            browser->Set(std::move(entries));
        }

        xt::browse::Outcome Give(const xt::browse::Entry& entry, int count)
        {
            const auto system = game::Resources();
            const auto type = entry.key && entry.key <= listed.size() ? listed[entry.key - 1].first.Get() : nullptr;
            if (!system || !type)
                return {"Load a save first", true};
            const bool item = listed[entry.key - 1].second != Resource;
            const char* counter = item ? "GetItemCount" : "GetResourceCount";
            const char* param = item ? "ItemToFind" : "ResourceType";
            const auto before = Count(counter, param, type);
            if (item)
                game::Call(system, "AddItem", [&](game::Params& params) {
                    return params.Set<ue::UObject*>("ItemToAdd", type) && params.Set<int32_t>("Amount", count);
                });
            else
            {
                struct ResourceAmount
                {
                    ue::UObject* type;
                    int32_t amount;
                    int32_t pad = 0;
                };
                const auto reason = game::MakeText(L"");
                game::Call(system, "AddResource", [&](game::Params& params) {
                    return reason && params.Set("ResourceAmount", ResourceAmount{type, count}) && params.Set("ChangeReason", *reason) &&
                           params.Set("bSuppressEvents", false);
                });
            }
            const auto added = Count(counter, param, type) - before;
            log::Info("added {} of {} {}", added, count, engine::Name(type));
            if (added <= 0)
                return {"No room in storage", true};
            return {std::format("Added {} {}", added, entry.name)};
        }
    }

    void AddItems()
    {
        auto& page = catalog::AddPage("Items", "package");
        auto* browser = catalog::Make<Browser>("items.list.all", "Items", "Everything the base can store");
        browser->categories = {{"Resources", "box", "amber"}, {"Items", "package", "cyan"}, {"Collectibles", "heart", "rose"}};
        browser->columns = {{"Stored", "", {}}};
        browser->primary.label = "Add";
        browser->primary.help = "Puts it in the base's storage";
        browser->primary.most = 100;
        browser->primary.run = [browser](const xt::browse::Entry& entry, int count) {
            const auto said = Give(entry, count);
            Refill(browser);
            return said;
        };
        browser->wait = NeedsGame();
        catalog::AddBrowser(page, "Storage", browser);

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
