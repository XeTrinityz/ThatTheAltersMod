#include <windows.h>

#include "pages/pages.h"
#include "start.h"
#include "xt/entry.h"

XT_MOD({
    .game = "The Alters",
    .version = MOD_VERSION,
    .download = "https://www.nexusmods.com/thealters/mods/57",
    .pages = &ttam::pages::Add,
    .loaded = &ttam::pages::Loaded,
    .start = &ttam::start::Start,
    .stop = &ttam::start::Stop,
    .ticks = {
        .refresh = &ttam::start::Refresh,
        .stopped = &ttam::start::Stopped,
        .second = &ttam::start::Second,
    },
});
