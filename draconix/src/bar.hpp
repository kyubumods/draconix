// bar.hpp - the dragon's health bar at the top of the screen, through the BossBar mod's `bossbar:bars` interface
// (BossBar's api/bossbar.h). BossBar is optional: without it the dragon has no bar and nothing else changes.
#pragma once

#include <cstdint>

#include "bossbar.h"
#include "kyubu.hpp"

namespace dragon::bar {

class DragonBar {
public:
    explicit DragonBar(kyubu::Mod& mod) : m(mod) {}

    // Keeps this dragon's bar: up and current while `show`, down otherwise. `id` is the bar the dragon holds (0 for none); `name` is
    // "Dragon" or "Black Dragon".
    void frame(uint32_t& id, bool show, float hp, float full_hp, const char* name = "Dragon") {
        ask();
        if (!api) return;
        if (!show || !(full_hp > 0.0f)) {
            remove(id);
            return;
        }
        BbBarDef d = {};
        d.size = sizeof d;
        d.name = name;
        d.fraction = hp / full_hp;
        d.timeout_ms = 1000;   // the bar leaves by itself if this mod stops updating it
        if (id && api->update(id, &d)) return;
        id = api->add(&d);
    }

    void remove(uint32_t& id) {
        if (id && api) api->remove(id);
        id = 0;
    }

private:
    // BossBar loads in no fixed order against this mod, so the interface is asked for at the first frame, once.
    void ask() {
        if (asked) return;
        asked = true;
        uint32_t version = 0;
        if (m.api()->get_interface(BB_BARS_INTERFACE, BB_BARS_VERSION, reinterpret_cast<void**>(&api), &version) != KY_OK) api = nullptr;
        m.info("draconix: health bar: BossBar %s", api ? "yes" : "no (the dragon has no bar)");
    }

    kyubu::Mod& m;
    BbBarsApi* api = nullptr;
    bool asked = false;
};

}  // namespace dragon::bar
