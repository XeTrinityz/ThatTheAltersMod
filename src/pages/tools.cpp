#include "pages/common.h"
#include "pages/pages.h"
#include "pages/teleport.h"

#include <string_view>

#include "xt/core/hooks.h"
#include "xt/core/log.h"

namespace ttam::pages
{
    namespace
    {
        // Jan's own camera outside. The base has fixed ones.
        ue::UObject* Boom()
        {
            return game::Outside() ? game::Read<ue::UObject*>(game::Pawn(), "P9PlayableCharacterExploration", "CameraBoom").value_or(nullptr)
                                   : nullptr;
        }

        ue::UObject* Lens()
        {
            return game::Outside() ? game::Read<ue::UObject*>(game::Pawn(), "P9PlayableCharacterExploration", "FollowCamera").value_or(nullptr)
                                   : nullptr;
        }

        Slider* Distance()
        {
            auto* row = catalog::Make<Slider>("tools.camera.distance", "Distance", "How far it sits behind you outside", 50.0f, 300.0f,
                10.0f, 100.0f, "%");
            Lock(*row);
            row->tick = [row] {
                const auto boom = Boom();
                if (const auto at = reflect::Offset("SpringArmComponent", "TargetArmLength"); boom && at)
                    track::Write<float>(row, boom, *at, track::Original<float>(row, boom, *at) * row->Value() / 100.0f);
            };
            return row;
        }

        Slider* Side()
        {
            auto* row = catalog::Make<Slider>("tools.camera.side", "Side", "Right, middle or left shoulder", -100.0f, 100.0f, 10.0f,
                100.0f, "%");
            Lock(*row);
            row->tick = [row] {
                const auto boom = Boom();
                const auto at = reflect::Offset("SpringArmComponent", "SocketOffset");
                if (!boom || !at)
                    return;
                const auto y = *at + static_cast<int32_t>(sizeof(double));
                track::Write<double>(row, boom, y, track::Original<double>(row, boom, y) * row->Value() / 100.0);
            };
            return row;
        }

        Slider* View()
        {
            auto* row = catalog::Make<Slider>("tools.camera.view", "Field of View", "How wide it sees outside", 60.0f, 120.0f, 5.0f,
                90.0f, "\xC2\xB0");
            Lock(*row);
            row->tick = [row] {
                const auto lens = Lens();
                if (const auto at = reflect::Offset("CameraComponent", "FieldOfView"); lens && at)
                    track::Write<float>(row, lens, *at, row->Value());
            };
            return row;
        }

        void SaveNow(const Missing&)
        {
            const auto systems = game::Assets("P9SaveSystem");
            if (systems.empty() || !game::Call(systems.front(), "QuickSave"))
                return Alert(L"Couldn't find the save system");
            if (game::Read<bool>(systems.front(), "P9SaveSystem", "bIsSavingGame").value_or(false))
                Tell(L"Saving");
            else
                Alert(L"The game won't save right now");
        }

        Toggle* HideHud()
        {
            auto* row = catalog::Make<Toggle>("tools.game.hud", "Hide HUD", "Nothing on screen but the game");
            Lock(*row);
            const auto show = [](bool on) {
                const auto hud = game::Read<ue::UObject*>(game::Controller(), "PlayerController", "MyHUD").value_or(nullptr);
                const auto type = engine::FindClass("P9HUD");
                if (hud && type && engine::IsA(hud, type))
                    game::Call(hud, "SetHUDVisibility", [on](game::Params& params) { return params.Set("bVisible", on); });
            };
            // The game shows it again after a menu or a fade.
            row->tick = [show, pace = Pace(250)]() mutable {
                if (game::HasSave() && pace.Due())
                    show(false);
            };
            row->restore = [show] {
                if (game::HasSave())
                    show(true);
            };
            return row;
        }

        Toggle* skipIntro = nullptr;
        decltype(&CreateFileW) openFile = nullptr;

        // The engine waits on its first frame until this movie ends, and goes on at once when it can't be opened.
        HANDLE WINAPI OpenFile(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD how, DWORD flags, HANDLE like)
        {
            hooks::Guard guard;
            if (skipIntro->On() && name && std::wstring_view(name).find(L"BK_SplashScreen") != std::wstring_view::npos)
            {
                SetLastError(ERROR_FILE_NOT_FOUND);
                return INVALID_HANDLE_VALUE;
            }
            return openFile(name, access, share, security, how, flags, like);
        }

        engine::NativeFn askWarmup = nullptr;

        // The game asks this once at startup. It says yes by itself when run with -SkipBundledPsoPrecompilation.
        void SkipTheWarmup(ue::UObject* context, void* stack, void* result)
        {
            askWarmup(context, stack, result);
            *static_cast<bool*>(result) = true;
        }

        Toggle* SkipWarmup()
        {
            auto* row = catalog::Make<Toggle>("tools.start.shaders", "Skip Shader Warmup", "Faster start, some stutter at first");
            const auto missing = NewMissing();
            row->wait = [missing]() -> std::string {
                return *missing ? "Not in this game version. Check for an update" : gamethread::Running() ? "" : NoHook;
            };
            const auto asked = [] { return engine::FindFunction(game::Defaults("P9PsoLibrary"), "ShouldSkipBundledPsoPrecompilation"); };
            row->tick = [asked, missing] {
                if (askWarmup)
                    return;
                if (const auto function = asked())
                {
                    engine::SwapNative(function, &SkipTheWarmup, askWarmup);
                    log::Info("shader warmup will be skipped");
                }
                else if (game::HasSave())
                    *missing = true;
            };
            row->restore = [asked] {
                if (askWarmup)
                    engine::RestoreNative(asked());
                askWarmup = nullptr;
            };
            return row;
        }

        void WinBeerPong(const Missing&)
        {
            const auto games = game::System("P9PlayerCloneActivitySubsystem");
            const auto activity = games ? game::Return<ue::UObject*>(games, "GetCurrentActivity").value_or(nullptr) : nullptr;
            const auto type = engine::FindClass("P9BeerPongActivity");
            if (!activity || !type || !engine::IsA(activity, type))
                return Alert(L"Start a beer pong game first");
            game::Call(activity, "ForceEndGame", [](game::Params& params) {
                return params.Set<int32_t>("PlayerCupsLeftCount", 1) && params.Set<int32_t>("CloneCupsLeftCount", 0);
            });
            Tell(L"You win");
        }
    }

    void AddTools()
    {
        auto& page = catalog::AddPage("Tools", "wrench");
        auto& tab = catalog::AddTab(page, "General");
        // The game can't save you outside, since it wouldn't know where to put you.
        auto* save = PostButton("tools.game.save", "Save Now", "A quick save, any time of day", &game::HasSave, &SaveNow);
        save->wait = Also(NeedsGame(), []() -> std::string { return game::Outside() ? "Only in the base" : ""; });
        catalog::Add(tab, "Game",
            {HideHud(), save,
                PostButton("tools.game.beerpong", "Win Beer Pong", "Ends the game you're playing", &game::HasSave, &WinBeerPong)})
            .Look("save", "blue");
        skipIntro = catalog::Make<Toggle>("tools.start.intro", "Skip Intro", "No logos the next time you start");
        catalog::Add(tab, "Startup", {skipIntro, SkipWarmup()}).Look("bolt", "amber");
        catalog::Add(tab, "Camera", {Distance(), Side(), View()}).Look("camera", "cyan");
        AddTeleport(page);
    }

    void Loaded()
    {
        // Only there while it's needed, since every file the game opens goes through it.
        if (!skipIntro->On())
            return;
        const auto base = GetModuleHandleW(L"kernelbase.dll");
        const auto target = base ? reinterpret_cast<void*>(GetProcAddress(base, "CreateFileW")) : nullptr;
        if (target && hooks::Create("CreateFileW", target, &OpenFile, &openFile))
            hooks::EnableMade();
    }
}
