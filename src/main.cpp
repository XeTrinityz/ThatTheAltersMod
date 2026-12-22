#include <windows.h>

#include "pages/pages.h"
#include "start.h"
#include "xt/entry.h"

XT_MOD({
    .game = "The Alters",
    .version = MOD_VERSION,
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
