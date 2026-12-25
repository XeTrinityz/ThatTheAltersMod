#include "start.h"

#include <cstring>
#include <stop_token>
#include <windows.h>

#include "core/engine.h"
#include "core/gamethread.h"
#include "features/track.h"
#include "game/game.h"
#include "game/markers.h"
#include "xt/core/log.h"

namespace ttam::start
{
    namespace
    {
        // The game frees some of its statics after its allocator is gone. That faults inside exit(), its crash handler
        // calls exit() again and the process hangs. The engine has shut down and closed its files by then, so the
        // process ends before any of that runs. The code sits outside the module, since the list it goes on can't be
        // taken back when the mod is reloaded.
        void EndCleanly()
        {
            using AtExit = int (*)(int (*)());
            const auto runtime = GetModuleHandleW(L"ucrtbase.dll");
            const auto atExit = runtime ? reinterpret_cast<AtExit>(GetProcAddress(runtime, "_crt_atexit")) : nullptr;
            if (!atExit)
                return log::Warn("no shared runtime, so the game may hang when it closes");
            // sub rsp,28h / mov rcx,-1 / xor edx,edx / mov rax,TerminateProcess / call rax
            uint8_t code[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0xC7, 0xC1, 0xFF, 0xFF, 0xFF, 0xFF, 0x31, 0xD2, 0x48, 0xB8,
                0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xD0};
            const auto end = &TerminateProcess;
            std::memcpy(code + 15, &end, sizeof(end));
            const auto page = VirtualAlloc(nullptr, sizeof(code), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!page)
                return;
            std::memcpy(page, code, sizeof(code));
            DWORD old = 0;
            if (VirtualProtect(page, sizeof(code), PAGE_EXECUTE_READ, &old))
                atExit(reinterpret_cast<int (*)()>(page));
        }
    }

    void Start()
    {
        EndCleanly();
        // The kit can't ask a start to give up, so the engine's own wait of 60 seconds is the limit.
        if (engine::Init(std::stop_token{}))
            gamethread::Init();
    }

    void Stop()
    {
        engine::RestoreNatives();
        gamethread::Shutdown();
    }

    void Refresh(bool wanted)
    {
        game::Refresh(wanted);
        markers::Update();
    }

    void Stopped(const xt::Feature* feature)
    {
        track::Restore(feature);
    }

    void Second()
    {
        track::Prune();
    }
}
