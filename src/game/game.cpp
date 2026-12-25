#include "game/game.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>
#include <windows.h>

#include "core/engine.h"
#include "core/gamethread.h"
#include "ttam.h"
#include "xt/core/log.h"

namespace ttam::game
{
    namespace
    {
        // A subsystem of the world being played. The one of the last world stays around until the engine collects it, so
        // the world is checked too.
        struct Cached
        {
            const char* className;
            engine::Weak weak;
            ULONGLONG lastSearch = 0;
            bool ready = false;
        };

        Cached timeSystem{"P9TimeSystem"};
        Cached resourceSystem{"P9ResourceSubsystem"};
        Cached researchSystem{"P9ResearchSubsystem"};
        Cached characterSystem{"P9CharacterManagerSubsystem"};
        Cached maintenanceSystem{"P9BaseMaintenanceSubsystem"};
        Cached workSystem{"P9WorkSubsystem"};

        // Node based, so a Cached stays where it is.
        std::map<std::string, Cached, std::less<>> otherSystems;

        std::vector<std::function<void()>> lowered;
        ULONGLONG savedAt = 0;

        void OnPreSave()
        {
            savedAt = GetTickCount64();
            for (const auto& lower : lowered)
                lower();
            log::Info("the game is saving");
        }

        std::atomic<bool> inSave = false;
        std::atomic<bool> outside = false;
        // Game thread. What Refresh last found.
        bool loading = false;

        // Game thread. A broken name would otherwise log on every tick that runs into it.
        void WarnOnce(std::string text)
        {
            static std::unordered_set<std::string> said;
            if (said.insert(text).second)
                log::Warn("{}", text);
        }

        void NoFunction(const ue::UObject* object, std::string_view function)
        {
            WarnOnce(std::format("{} has no function {}",
                object ? engine::Name(reinterpret_cast<const ue::UObject*>(ue::ClassOf(object))) : "null", function));
        }

        ue::UObject* Follow(ue::UObject* object, std::string_view className, std::string_view property)
        {
            return object ? Read<ue::UObject*>(object, className, property).value_or(nullptr) : nullptr;
        }

        // The world makes its subsystems long before the game sets them up. Until then they have no config, and their
        // functions read through null.
        ue::UObject* Ready(Cached& cached, ue::UObject* object)
        {
            if (!cached.ready)
                cached.ready = Return<bool>(object, "IsInitialized").value_or(true);
            return cached.ready ? object : nullptr;
        }

        // A save or a chapter is still coming in. The pawn is there from the start, well before the base and its modules.
        bool Loading()
        {
            const auto managers = Assets("P9ChaptersManager");
            if (managers.empty())
                return false;
            return Return<bool>(managers.front(), "IsLoadingChapter").value_or(false) ||
                   !Return<bool>(managers.front(), "IsLevelsReadyToUse").value_or(true);
        }

        ue::UObject* Resolve(Cached& cached)
        {
            const auto world = engine::World();
            if (!world || !engine::Ready())
                return nullptr;
            if (const auto object = cached.weak.Get(); object && ue::OuterOf(object) == world)
                return Ready(cached, object);

            const ULONGLONG now = GetTickCount64();
            if (now - cached.lastSearch < 1000)
                return nullptr;
            cached.lastSearch = now;

            const auto type = engine::FindClass(cached.className);
            for (int32_t i = 0, count = engine::ObjectCount(); type && i < count; ++i)
            {
                const auto object = engine::ObjectAt(i);
                if (!object || ue::OuterOf(object) != world || reinterpret_cast<ue::UObject*>(ue::ClassOf(object)) != type)
                    continue;
                cached.weak = engine::MakeWeak(object);
                cached.ready = false;
                log::Info("found {} at {}", cached.className, static_cast<void*>(object));
                return Ready(cached, object);
            }
            return nullptr;
        }
    }

    ue::UObject* GameMode()
    {
        const auto mode = Follow(engine::World(), "World", "AuthorityGameMode");
        const auto type = mode ? engine::FindClass("P9PlayableGameMode") : nullptr;
        return type && engine::IsA(mode, type) ? mode : nullptr;
    }

    ue::UObject* Controller()
    {
        const auto instance = Follow(engine::World(), "World", "OwningGameInstance");
        const auto players = instance ? Read<ue::TArray<ue::UObject*>>(instance, "GameInstance", "LocalPlayers") : std::nullopt;
        if (!players || !players->Data || players->Num < 1)
            return nullptr;
        return Follow(players->Data[0], "Player", "PlayerController");
    }

    ue::UObject* Pawn()
    {
        return GameMode() ? Follow(Controller(), "Controller", "Pawn") : nullptr;
    }

    ue::UObject* Statistics()
    {
        const auto pawn = Pawn();
        const auto type = engine::FindClass("P9PlayableCharacterExploration");
        return !loading && pawn && type && engine::IsA(pawn, type) ? PlayerComponent("P9ExplorationPawnStatistics") : nullptr;
    }

    ue::UObject* PlayerComponent(std::string_view className)
    {
        struct Found
        {
            engine::Weak owner;
            engine::Weak component;
        };
        static std::map<std::string, Found, std::less<>> known;
        const auto state = Follow(Controller(), "Controller", "PlayerState");
        if (!state)
            return nullptr;
        auto it = known.find(className);
        if (it == known.end())
            it = known.emplace(std::string(className), Found{}).first;
        auto& found = it->second;
        if (const auto component = found.component.Get(); component && found.owner.Get() == state)
            return component;
        const auto components = ComponentsOf(state, className);
        if (components.empty())
            return nullptr;
        found = {engine::MakeWeak(state), engine::MakeWeak(components.front())};
        return components.front();
    }

    void Refresh(bool)
    {
        loading = Loading();
        const bool loaded = Pawn() != nullptr && !loading;
        if (loaded != inSave)
            log::Info("{}", loaded ? "the save is ready" : "no save now");
        inSave = loaded;
        outside = Statistics() != nullptr;
        if (const auto time = Time())
            gamethread::Watch(engine::FindFunction(time, "OnPreSave"), &OnPreSave);
    }

    ue::UObject* Time()
    {
        return Resolve(timeSystem);
    }

    ue::UObject* Resources()
    {
        return Resolve(resourceSystem);
    }

    ue::UObject* Research()
    {
        return Resolve(researchSystem);
    }

    ue::UObject* Characters()
    {
        return Resolve(characterSystem);
    }

    ue::UObject* Maintenance()
    {
        return Resolve(maintenanceSystem);
    }

    ue::UObject* Work()
    {
        return Resolve(workSystem);
    }

    ue::UObject* System(const char* className)
    {
        auto it = otherSystems.find(className);
        if (it == otherSystems.end())
            it = otherSystems.emplace(className, Cached{className}).first;
        return Resolve(it->second);
    }

    void BeforeSave(std::function<void()> lower)
    {
        lowered.push_back(std::move(lower));
    }

    bool Saving()
    {
        if (!savedAt)
            return false;
        const auto systems = Assets("P9SaveSystem");
        const bool busy = !systems.empty() && Read<bool>(systems.front(), "P9SaveSystem", "bIsSavingGame").value_or(false);
        if (busy || GetTickCount64() - savedAt < 2000)
            return true;
        savedAt = 0;
        return false;
    }

    bool HasSave()
    {
        return inSave;
    }

    bool Outside()
    {
        return outside;
    }

    std::vector<ue::UObject*> Assets(std::string_view className)
    {
        struct Found
        {
            std::vector<engine::Weak> objects;
            ULONGLONG searched = 0;
        };
        static std::map<std::string, Found, std::less<>> known;
        auto it = known.find(className);
        if (it == known.end())
            it = known.emplace(std::string(className), Found{}).first;
        auto& found = it->second;

        std::vector<ue::UObject*> live;
        for (const auto& weak : found.objects)
            if (const auto object = weak.Get())
                live.push_back(object);
        const ULONGLONG now = GetTickCount64();
        if (now - found.searched < (live.empty() ? 1000u : 10000u))
            return live;
        found.searched = now;

        const auto type = engine::FindClass(className);
        live.clear();
        found.objects.clear();
        for (int32_t i = 0, count = engine::ObjectCount(); type && i < count; ++i)
        {
            const auto object = engine::ObjectAt(i);
            if (!object || engine::IsTemplate(object) || !engine::IsA(object, type))
                continue;
            live.push_back(object);
            found.objects.push_back(engine::MakeWeak(object));
        }
        return live;
    }

    std::string TypeName(ue::UObject* type)
    {
        static std::map<ue::UObject*, std::string> known;
        if (const auto it = known.find(type); it != known.end())
            return it->second;
        const auto defaults = ue::Read<ue::UObject*>(type, ue::off::ClassDefaultObject);
        std::string name;
        const auto item = engine::FindClass("P9Item");
        const bool isItem = item && engine::IsA(defaults, item);
        if (const auto text = isItem ? Read<ue::FText>(defaults, "P9Item", "Name") : std::nullopt)
            name = TextString(*text);
        if (name.empty())
            if (const auto text = Read<ue::FText>(defaults, "P9ResourceObject", "DisplayName"))
                name = TextString(*text);
        if (name.empty())
            name = engine::Name(type);
        known.emplace(type, name);
        return name;
    }

    ue::UObject* Defaults(std::string_view className)
    {
        const auto type = engine::FindClass(className);
        return type ? ue::Read<ue::UObject*>(type, ue::off::ClassDefaultObject) : nullptr;
    }

    ue::UObject* Spawn(ue::UObject* context, std::string_view className, const ue::FTransform& transform)
    {
        const auto defaults = Defaults("GameplayStatics");
        const auto type = engine::FindClass(className);
        if (!defaults || !type)
            return nullptr;
        constexpr uint8_t AlwaysSpawn = 1;
        const auto actor = Return<ue::UObject*>(defaults, "BeginDeferredActorSpawnFromClass", [&](Params& params) {
            return params.Set<ue::UObject*>("WorldContextObject", context) && params.Set<ue::UObject*>("ActorClass", type) &&
                   params.Set("SpawnTransform", transform) && params.Set("CollisionHandlingOverride", AlwaysSpawn);
        }).value_or(nullptr);
        if (!actor)
            return nullptr;
        Call(defaults, "FinishSpawningActor", [&](Params& params) {
            return params.Set<ue::UObject*>("Actor", actor) && params.Set("SpawnTransform", transform);
        });
        return actor;
    }

    std::optional<ue::FName> MakeName(std::wstring_view text)
    {
        const auto library = Defaults("KismetStringLibrary");
        if (!library)
            return std::nullopt;
        const std::wstring terminated(text);
        const auto size = static_cast<int32_t>(terminated.size() + 1);
        const ue::FString string{terminated.c_str(), size, size};
        return Return<ue::FName>(library, "Conv_StringToName", [&string](Params& params) { return params.Set("inString", string); });
    }

    std::optional<ue::FText> MakeText(std::wstring_view text)
    {
        const auto library = Defaults("KismetTextLibrary");
        if (!library)
            return std::nullopt;
        const std::wstring terminated(text);
        const auto size = static_cast<int32_t>(terminated.size() + 1);
        const ue::FString string{terminated.c_str(), size, size};
        return Return<ue::FText>(library, "Conv_StringToText", [&string](Params& params) { return params.Set("inString", string); });
    }

    std::string TextString(const ue::FText& text)
    {
        const auto library = Defaults("KismetTextLibrary");
        const auto string = library ? Return<ue::FString>(library, "Conv_TextToString",
                                          [&text](Params& params) { return params.Set("InText", text); })
                                    : std::nullopt;
        if (!string || !string->Data)
            return {};
        int length = 0;
        while (length < string->Num && string->Data[length])
            ++length;
        const int size = WideCharToMultiByte(CP_UTF8, 0, string->Data, length, nullptr, 0, nullptr, nullptr);
        std::string out(static_cast<size_t>(std::max(size, 0)), '\0');
        if (size > 0)
            WideCharToMultiByte(CP_UTF8, 0, string->Data, length, out.data(), size, nullptr, nullptr);
        return out;
    }

    std::vector<ue::UObject*> ComponentsOf(ue::UObject* actor, std::string_view className)
    {
        const auto type = engine::FindClass(className);
        std::vector<ue::UObject*> components;
        Call(
            actor, "K2_GetComponentsByClass", [type](Params& params) { return type && params.Set<ue::UObject*>("ComponentClass", type); },
            [&components](Params& params) { components = params.Array<ue::UObject*>("ReturnValue"); });
        return components;
    }

    Params::Params(ue::UFunction* target)
        // The game reads the parameters buffer even for functions that take none.
        : function(target), buffer(static_cast<size_t>(std::max(ue::Read<int32_t>(target, ue::off::StructSize), 1)))
    {
    }

    void* Params::Data()
    {
        return buffer.data();
    }

    bool Params::Missing(std::string_view name) const
    {
        WarnOnce(std::format("{} has no parameter {}", engine::Name(reinterpret_cast<const ue::UObject*>(function)), name));
        return false;
    }

    bool Call(ue::UObject* object, std::string_view function, const std::function<bool(Params&)>& fill,
        const std::function<void(Params&)>& after)
    {
        const auto target = engine::FindFunction(object, function);
        if (!target)
        {
            NoFunction(object, function);
            return false;
        }
        Params params(target);
        if (fill && !fill(params))
            return false;
        gamethread::ProcessEvent(object, target, params.Data());
        if (after)
            after(params);
        return true;
    }

    bool Call(ue::UObject* object, std::string_view function)
    {
        return Call(object, function, {}, {});
    }
}
