#include "../../src/combat_hooks.cpp"

#include <vector>

#include "fixture.h"

extern "C" int fixture_lists_combat(const char* game) {
    for (const auto& known : kBuilds)
        if (known.build == game) return known.store != kSearched;
    return -1;
}

extern "C" void fixture_combat(Fx* fx, const char* layout) {
    fx_context(fx, "Combat Statistics");
    for (const auto& known : kBuilds) {
        if (known.build != layout || known.store == kSearched) continue;
        // A wildcard is planted too, so a window is one run and a copy of it is a whole second window.
        const auto plant = [&](uint64_t at, Window window) {
            std::vector<uint8_t> bytes;
            for (const int16_t value : window) bytes.push_back(value < 0 ? 0 : uint8_t(value));
            fx_put(fx, at, bytes.data(), bytes.size());
        };
        plant(known.store, kStore);
        for (const Relation& relation : kRelations) plant(uint64_t(int64_t(known.store) + relation.from_store), relation.window);
    }
}
