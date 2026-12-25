#include "game/markers.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <windows.h>

#include <imgui.h>

#include "core/engine.h"
#include "core/reflect.h"
#include "game/game.h"
#include "xt/core/log.h"
#include "xt/features/feature.h"
#include "xt/ui/markers.h"

namespace ttam::markers
{
    namespace
    {
        constexpr const char* Name = "world";
        // The game has hundreds of thousands of objects, so each tick looks through this many.
        constexpr int32_t SearchStep = 4096;
        constexpr ULONGLONG SearchRest = 2000;
        constexpr ULONGLONG DrawStep = 30;
        // A list on screen is waiting for these, so they're looked for faster.
        constexpr int32_t AskedStep = 16384;
        constexpr ULONGLONG AskedFor = 3000;

        struct Type
        {
            const char* className;
            ImU32 colour;
            const char* glyph;
            // Set on the object once it's been used up.
            const char* spent;
        };
        constexpr std::array<Type, Kinds> Types{{
            {"P9Anomaly", IM_COL32(255, 92, 122, 255), "zap", "bIsDead"},
            {"P9Pickable", IM_COL32(93, 217, 255, 255), "box", "bPickedUp"},
            {"P9CollectibleActor", IM_COL32(255, 140, 220, 255), "star", "bCollected"},
            {"BP_ShallowDeposit_C", IM_COL32(255, 196, 84, 255), "hammer", nullptr},
            {"BP_PolygonalScannerResource_C", IM_COL32(178, 140, 255, 255), "crosshair", "IsOutpostBuilt"},
            {"P9Outpost", IM_COL32(110, 231, 150, 255), "beacon", nullptr},
            {"BP_Terminal_AirLockToBase_C", IM_COL32(255, 255, 255, 255), "home", nullptr},
        }};

        struct Point
        {
            engine::Weak actor;
            Kind kind;
            ue::FVector at;
            std::string label;
        };

        struct View
        {
            ue::FVector location;
            ue::FRotator rotation;
            float fov = 90;
        };

        std::array<Rows, Kinds> rows{};

        // Game thread. What the last whole search found, and what the one going on has so far.
        std::vector<Point> points;
        std::vector<Point> next;
        std::unordered_map<const void*, int> kindOf;
        int32_t searchAt = 0;
        ULONGLONG searchAgain = 0;
        engine::Weak searchedWorld;
        ULONGLONG drawnAt = 0;
        // The markers on screen, and which of them are on something that moves.
        struct Mover
        {
            size_t marker;
            engine::Weak actor;
        };
        std::vector<xt::markers::Marker> drawn;
        std::vector<Mover> movers;
        ULONGLONG askedUntil = 0;

        std::mutex lock;
        engine::Weak camera;
        int32_t povLocation = -1;
        int32_t povRotation = -1;
        int32_t povFov = -1;
        bool shown = false;

        bool Asked()
        {
            return GetTickCount64() < askedUntil;
        }

        float Metres(const ue::FVector& a, const ue::FVector& b)
        {
            const double x = a.X - b.X, y = a.Y - b.Y, z = a.Z - b.Z;
            return static_cast<float>(std::sqrt(x * x + y * y + z * z) / 100);
        }

        const Rows& RowsOf(Kind kind)
        {
            return rows[static_cast<size_t>(kind)];
        }

        struct Amount
        {
            ue::UObject* type;
            int32_t count;
        };

        std::string Contents(ue::UObject* actor)
        {
            struct Item
            {
                Amount amount;
                int32_t hashNext;
                int32_t hashIndex;
            };
            static_assert(sizeof(Item) == 0x18);
            std::vector<Amount> inside;
            const auto read = [&](const char* resources, const char* items) {
                if (const auto list = game::Read<ue::TArray<Amount>>(actor, "P9Pickable", resources); list && list->Data)
                    inside.insert(inside.end(), list->Data, list->Data + list->Num);
                if (const auto at = reflect::Offset("P9Pickable", items))
                    for (const auto& item : ue::LiveElements<Item>(actor, static_cast<size_t>(*at)))
                        inside.push_back(item.amount);
            };
            read("OverridePickableResources", "OverridePickableItems");
            if (inside.empty())
                read("PickableResources", "PickableItems");
            std::string text;
            for (const auto& [type, count] : inside)
                if (type)
                    text += std::format("{}{} {}", text.empty() ? "" : ", ", count, game::TypeName(type));
            return text.empty() ? "Item" : text;
        }

        std::string Label(ue::UObject* actor, Kind kind)
        {
            switch (kind)
            {
            case Kind::Anomaly:
                return "Anomaly";
            case Kind::Item:
                return Contents(actor);
            case Kind::Collectible:
                return game::Read<uint8_t>(actor, "P9CollectibleActor", "CollectibleActorType").value_or(0) == 1 ? "Video" : "Collectible";
            case Kind::Surface:
            {
                const auto resource = game::Read<Amount>(actor, "BP_ShallowDeposit_C", "Resource");
                return resource && resource->type ? game::TypeName(resource->type) : "Deposit";
            }
            case Kind::Deep:
            {
                const auto type = game::Read<ue::UObject*>(actor, "BP_PolygonalScannerResource_C", "ResourceType").value_or(nullptr);
                return type ? "Deep " + game::TypeName(type) : "Deep deposit";
            }
            case Kind::Base:
                return "Base";
            default:
            {
                const auto type = game::Return<ue::UObject*>(actor, "GetProducedResource").value_or(nullptr);
                return type ? game::TypeName(type) + " outpost" : "Outpost";
            }
            }
        }

        bool Spent(Kind kind, ue::UObject* actor)
        {
            const auto& type = Types[static_cast<size_t>(kind)];
            if (kind == Kind::Surface)
                return game::Read<int32_t>(actor, type.className, "ResourcesLeft").value_or(1) <= 0;
            return type.spent && game::Read<bool>(actor, type.className, type.spent).value_or(false);
        }

        // In the level, but not something the player can find.
        bool Fake(Kind kind, ue::UObject* actor)
        {
            switch (kind)
            {
            case Kind::Deep:
                // Each group has several spots and the game keeps one at random. The rest stay, switched off.
                return game::Read<bool>(actor, "BP_PolygonalScannerResource_C", "IsFakeDestroyed").value_or(false);
            case Kind::Item:
                // The ones that aren't out today have their collision off. So does one that's been picked up.
                return !Spent(kind, actor) && !game::Return<bool>(actor, "GetActorEnableCollision").value_or(true);
            case Kind::Outpost:
                // The outline shown while you place one.
                return game::Read<bool>(actor, "P9Building", "bIsGhost").value_or(false);
            default:
                return false;
            }
        }

        void Search()
        {
            const auto world = engine::World();
            if (searchedWorld.Get() != world)
            {
                searchedWorld = engine::MakeWeak(world);
                points.clear();
                next.clear();
                searchAt = 0;
                searchAgain = 0;
            }
            if (searchAt == 0)
            {
                if (GetTickCount64() < searchAgain)
                    return;
                // A class can be unloaded and its memory used by another, so this only lasts one search.
                kindOf.clear();
            }
            std::array<const ue::UObject*, Kinds> classes{};
            for (size_t i = 0; i < Kinds; ++i)
                classes[i] = engine::FindClass(Types[i].className);

            const int32_t count = engine::ObjectCount();
            const int32_t end = std::min(count, searchAt + (Asked() ? AskedStep : SearchStep));
            for (; searchAt < end; ++searchAt)
            {
                const auto object = engine::ObjectAt(searchAt);
                if (!object)
                    continue;
                const auto [it, added] = kindOf.try_emplace(ue::ClassOf(object), -1);
                if (added)
                    for (size_t i = 0; i < Kinds; ++i)
                        if (classes[i] && engine::IsA(object, classes[i]))
                            it->second = static_cast<int>(i);
                if (it->second < 0 || engine::IsTemplate(object))
                    continue;
                Point point{engine::MakeWeak(object), static_cast<Kind>(it->second), {}, {}};
                if (!(Asked() || RowsOf(point.kind).shown->On()) || Fake(point.kind, object))
                    continue;
                const auto at = game::Return<ue::FVector>(object, "K2_GetActorLocation");
                if (!at)
                    continue;
                point.at = *at;
                point.label = Label(object, point.kind);
                next.push_back(std::move(point));
            }
            if (searchAt < count)
                return;

            static size_t logged = 0;
            if (next.size() != logged)
                log::Info("markers found {}", logged = next.size());
            points = std::exchange(next, {});
            searchAt = 0;
            searchAgain = GetTickCount64() + SearchRest;
        }

        void Hide()
        {
            if (!shown)
                return;
            xt::markers::Set(Name, {});
            drawn.clear();
            movers.clear();
            std::scoped_lock guard(lock);
            shown = false;
            camera = {};
        }

        // Render thread. The camera is read as each frame is drawn, since one from the last tick makes the markers shake.
        bool OnScreen(const float* position, float& x, float& y)
        {
            static int readAt = -1;
            static std::optional<View> view;
            if (const int frame = ImGui::GetFrameCount(); frame != readAt)
            {
                readAt = frame;
                view.reset();
                std::scoped_lock guard(lock);
                if (const auto manager = shown ? camera.Get() : nullptr)
                    view = View{ue::Read<ue::FVector>(manager, static_cast<size_t>(povLocation)),
                        ue::Read<ue::FRotator>(manager, static_cast<size_t>(povRotation)),
                        ue::Read<float>(manager, static_cast<size_t>(povFov))};
            }
            const ImVec2 screen = ImGui::GetIO().DisplaySize;
            if (!view || screen.x < 1 || screen.y < 1)
                return false;

            constexpr double Radians = std::numbers::pi / 180.0;
            const double cp = std::cos(view->rotation.Pitch * Radians), sp = std::sin(view->rotation.Pitch * Radians);
            const double cy = std::cos(view->rotation.Yaw * Radians), sy = std::sin(view->rotation.Yaw * Radians);
            const double cr = std::cos(view->rotation.Roll * Radians), sr = std::sin(view->rotation.Roll * Radians);
            const double dx = position[0] - view->location.X, dy = position[1] - view->location.Y, dz = position[2] - view->location.Z;
            const double depth = dx * cp * cy + dy * cp * sy + dz * sp;
            if (depth < 1)
                return false;
            const double right = dx * (sr * sp * cy - cr * sy) + dy * (sr * sp * sy + cr * cy) - dz * sr * cp;
            const double up = -dx * (cr * sp * cy + sr * sy) + dy * (cy * sr - cr * sp * sy) + dz * cr * cp;
            const double wide = std::tan(view->fov * Radians / 2) * depth;
            x = static_cast<float>(0.5 + right / wide / 2);
            y = static_cast<float>(0.5 - up / wide / 2 * screen.x / screen.y);
            return x >= 0 && x <= 1 && y >= 0 && y <= 1;
        }

        // Every frame, or a marker stutters behind whoever it's on.
        void Move()
        {
            if (movers.empty())
                return;
            for (const auto& mover : movers)
            {
                const auto actor = mover.actor.Get();
                const auto at = actor ? game::Return<ue::FVector>(actor, "K2_GetActorLocation") : std::nullopt;
                if (!at)
                    continue;
                auto& position = drawn[mover.marker].position;
                position[0] = static_cast<float>(at->X);
                position[1] = static_cast<float>(at->Y);
                position[2] = static_cast<float>(at->Z);
            }
            xt::markers::Set(Name, drawn);
        }

        void Show()
        {
            const ULONGLONG now = GetTickCount64();
            if (now - drawnAt < DrawStep)
                return Move();
            drawnAt = now;
            const auto manager = game::Read<ue::UObject*>(game::Controller(), "PlayerController", "PlayerCameraManager").value_or(nullptr);
            const auto me = manager ? game::Return<ue::FVector>(game::Pawn(), "K2_GetActorLocation") : std::nullopt;
            if (!me)
                return Hide();
            if (povLocation < 0)
            {
                const auto at = [](std::string_view field) {
                    return reflect::NestedOffset("PlayerCameraManager", {"CameraCachePrivate", "POV", field}).value_or(-1);
                };
                const auto rotation = at("Rotation"), fov = at("FOV"), location = at("Location");
                if (location < 0 || rotation < 0 || fov < 0)
                    return;
                std::scoped_lock guard(lock);
                povRotation = rotation;
                povFov = fov;
                povLocation = location;
            }

            drawn.clear();
            movers.clear();
            for (auto& point : points)
            {
                const auto actor = point.actor.Get();
                const auto& row = RowsOf(point.kind);
                if (!actor || !row.shown->On())
                    continue;
                const bool spent = Spent(point.kind, actor);
                if (spent && (!row.spent || !row.spent->On()))
                    continue;
                if (point.kind == Kind::Anomaly)
                    point.at = game::Return<ue::FVector>(actor, "K2_GetActorLocation").value_or(point.at);
                const float metres = Metres(point.at, *me);
                if (row.range && metres > row.range->Value())
                    continue;
                xt::markers::Marker marker;
                marker.position[0] = static_cast<float>(point.at.X);
                marker.position[1] = static_cast<float>(point.at.Y);
                marker.position[2] = static_cast<float>(point.at.Z);
                const auto& type = Types[static_cast<size_t>(point.kind)];
                marker.colour = type.colour;
                marker.glyph = point.label == "Video" ? "play" : type.glyph;
                marker.spent = spent;
                if (row.style)
                    marker.show = xt::markers::Picked(*row.style);
                marker.label = point.label;
                marker.distance = metres;
                if (point.kind == Kind::Anomaly)
                    movers.push_back({drawn.size(), engine::MakeWeak(actor)});
                drawn.push_back(std::move(marker));
            }
            {
                std::scoped_lock guard(lock);
                camera = engine::MakeWeak(manager);
                shown = true;
            }
            xt::markers::Set(Name, drawn);
        }
    }

    void Use(const std::array<Rows, Kinds>& each)
    {
        rows = each;
        xt::markers::SetProjector(&OnScreen);
    }

    void Update()
    {
        bool any = false;
        for (const auto& row : rows)
            any |= row.shown && row.shown->On();
        if ((!any && !Asked()) || !game::Outside())
            return Hide();
        Search();
        if (any)
            Show();
        else
            Hide();
    }

    std::vector<Place> Places()
    {
        const auto me = game::Outside() ? game::Return<ue::FVector>(game::Pawn(), "K2_GetActorLocation") : std::nullopt;
        if (!me)
            return {};
        if (!Asked())
        {
            // The search going on may have left kinds out.
            next.clear();
            searchAt = 0;
            searchAgain = 0;
        }
        askedUntil = GetTickCount64() + AskedFor;
        std::vector<Place> places;
        for (const auto& point : points)
        {
            const auto actor = point.actor.Get();
            // A deep deposit with an outpost on it has the outpost in the list.
            if (!actor || Spent(point.kind, actor))
                continue;
            const auto at = point.kind == Kind::Anomaly ? game::Return<ue::FVector>(actor, "K2_GetActorLocation").value_or(point.at) : point.at;
            places.push_back({reinterpret_cast<uint64_t>(actor), point.kind, point.label, at, Metres(at, *me)});
        }
        return places;
    }
}
