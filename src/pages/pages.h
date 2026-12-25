#pragma once

namespace ttam::pages
{
    // Every page, in the order the menu shows them. The kit adds Settings after them.
    void Add();

    void AddPlayer();
    void AddAlters();
    void AddBase();
    void AddItems();
    void AddResearch();
    void AddWorld();
    void AddTools();
    // Once the settings are read, long before the game has a window.
    void Loaded();
}
