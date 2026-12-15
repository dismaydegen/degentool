#pragma once

#include <cstdint>

namespace iw4 {

    struct weapon_complete_def_t;

    std::uint32_t getViewmodelWeaponIndex();
    // Borrowed asset pointers: callers must guard any access because a map
    // transition can invalidate them after these functions return.
    weapon_complete_def_t* getWeaponCompleteDef(std::uint32_t weaponIndex);
    const char* getWeaponNameRaw(std::uint32_t weaponIndex);
    // Per-thread snapshot, valid until this thread's next call. Returns null
    // for an unavailable asset or an empty/unterminated name.
    const char* getCurrentWeaponName();
}
