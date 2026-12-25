#pragma once

#include <string>
#include <vector>

#include "core/ue.h"
#include "xt/features/catalog.h"

// Who works where. All of it runs on the game thread, apart from the two that add to the menu.
namespace ttam::pages::jobs
{
    // Every alter in the base, without the visitors.
    std::vector<ue::UObject*> Everyone();
    // An alter's own name, like Miner.
    std::string NameOf(ue::UObject* alter);
    // The name of the job they have, or empty.
    std::string JobOf(ue::UObject* alter);

    void AddWork(xt::catalog::Tab& tab);
    void AddList(xt::catalog::Page& page);
}
