#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

// Campaign weapon models shown on this client's first-person weapon.
// The model is read from the campaign zone on disk, re-serialized into a tiny
// unsigned zone (everything it shares with other assets becomes a by-name
// reference) and loaded by the engine itself. See notes/campaign-viewmodels.md.
namespace iw4::campaign_model
{
    struct ImageSubstitute
    {
        std::uint8_t semantic;  // texture semantic of the aliased image
        const char* name;       // image loaded by name instead
    };

    // Technique sets that are not in the zone's leading techset run, by
    // asset-list index (the alias is still checked to land on that entry).
    struct TechsetName
    {
        std::uint32_t asset;
        const char* name;
    };

    // While the model is active, every alias of the sound alias list `alias`
    // plays the loaded sound `loadedSound` (shipped in the model's zone) and,
    // when volMax is set, uses the source game's volume and pitch ranges.
    struct SoundSwap
    {
        const char* alias;
        const char* loadedSound;
        float volMin = 0.f, volMax = 0.f, pitchMin = 0.f, pitchMax = 0.f;
    };

    enum class Role : std::uint8_t
    {
        gun,    // replaces the viewmodel's gun model (DObj model 1)
        hands,  // replaces the viewmodel's arms (DObj model 0)
    };

    struct ModelSpec
    {
        const char* label;          // "R700"
        const char* weaponPrefix;   // multiplayer weapons it replaces ("" = every weapon)
        // zone\<language>\<sourceZone>.ff. Null with an outputZone: the zone
        // is generated offline (another game's model, tools/); null without
        // one: the model is already in multiplayer.
        const char* sourceZone;
        const char* model;          // XModel name inside it
        const char* outputZone;     // generated zone name, versioned
        // Materials the source only references by alias, by source surface
        // index. Evidence for each is in the notes.
        std::array<const char*, 32> aliasedMaterials;
        // Images the source only references by alias, by texture semantic.
        std::array<ImageSubstitute, 4> aliasedImages;
        // Source surfaces to keep (bit per surface); 0 keeps all of them.
        std::uint32_t keepSurfaces;
        Role role = Role::gun;
        // Camo mapping for models already in multiplayer: a held gun model
        // named <camoFrom><suffix> is replaced by <model><suffix> when loaded.
        const char* camoFrom = nullptr;
        std::array<TechsetName, 4> aliasedTechsets = {};
        std::array<SoundSwap, 10> sounds = {};
    };

    // R700 from Oil Rig on the Intervention. Surfaces 1-2 alias the model's
    // own handle slot 0; the aliased normal map is never sampled by its
    // techsets (mc_l_sm_r0c0s0 / mc_l_sm_b0c0s0).
    inline constexpr ModelSpec r700 = {
        "R700", "cheytac_", "oilrig", "viewmodel_remington700", "dismay_r700_v1",
        { nullptr, "mc/mtl_weapon_remington700", "mc/mtl_weapon_remington700" },
        { { { 5, "$identitynormalmap" } } },
        0,
    };

    // Arctic Dragunov from Cliffhanger on the M21 EBR. Only the rifle itself
    // is kept (surfaces 0-5 and the rail, 10); the attachment surfaces share
    // materials and index data with earlier weapons and are dropped. Aliases:
    // 1-2 and 4 are the model's own slots 0 and 3, 5 is the M14 EBR handle
    // slot 4 and 10 the AK-47 tactical slot 6 (self-referencing slots give
    // each array's base). The detail map matches multiplayer's
    // mc/mtl_weapon_dragunov.
    inline constexpr ModelSpec dragunov = {
        "Dragunov", "m21_", "cliffhanger", "viewmodel_dragunov_arctic", "dismay_dragunov_v1",
        { nullptr, "mc/mtl_weapon_dragunov_arctic", "mc/mtl_weapon_dragunov_arctic", nullptr,
          "mc/mtl_weapon_dragunov_scope_metal", "mc/mtl_weapon_m14ebr_scope_lens",
          nullptr, nullptr, nullptr, nullptr, "mc/mtl_weapon_ris_mount_a" },
        { { { 3, "detail_black_paint" } } },
        0x43F,  // surfaces 0-5, 10
    };

    // M240 from No Russian on the RPD. airport.ff's viewmodel_m240 is
    // byte-identical to multiplayer's (skeleton, surfaces, vertices), so the
    // multiplayer model and its camos are used directly.
    inline constexpr ModelSpec m240 = {
        "M240", "rpd_", nullptr, "viewmodel_m240", nullptr, {}, {}, 0,
        Role::gun, "viewmodel_rpd",
    };

    // No Russian's player arms on every weapon. viewhands_player_airport aliases
    // its geometry and materials to viewhands_airport, so that model is used.
    // Its surfaces 2 and 5 alias its own handle slots 1 and 4; materials 3-4
    // alias mc/mtl_airport_arm's three texture slots (replayed block-3
    // allocations from the handle array). airport.ff starts with rawfiles and
    // animations, so its techsets are named by asset index (headers aligned to
    // the asset list; rawfile #341 anchors the run at #342).
    inline constexpr ModelSpec airportArms = {
        "No Russian arms", "", "airport", "viewhands_airport", "dismay_airport_arms_v1",
        { nullptr, nullptr, "mc/mtl_airport_arm", nullptr, nullptr, "mc/mtl_airport_arm_metal" },
        { { { 8, "~airport_arms_spc-rgb&airport~5b08fe39" }, { 5, "airport_arms_nml" }, { 2, "airport_arm_col" } } },
        0, Role::hands, nullptr,
        { { { 134, "mc_l_sm_r0c0n0s0" }, { 142, "mc_l_sm_r0c0n0s0p0" }, { 342, "mc_l_sm_b0c0n0s0p0" } } },
    };

    // MW3's MSR (with its default scope) on the Intervention. The zone, with
    // the textures stored inside it (an extra iwd is impure online), is made
    // offline by tools/port_mw3_model.py from MW3's common_mp.ff,
    // localized_common_mp.ff (sounds) and iwds; see
    // notes/porting-weapon-models.md. The Intervention's fire and reload
    // aliases play the MSR's samples (bolt lock/unlock have no MSR
    // counterpart). The fire aliases also take MW3's volume and pitch; the
    // player shot is the stereo file with MW3's sniper mechanism layer (its
    // secondary alias) mixed in by the tool.
    inline constexpr ModelSpec msr = {
        "MSR", "cheytac_", nullptr, "viewmodel_remington_msr_iw5", "dismay_msr_v1", {}, {}, 0,
        Role::gun, nullptr, {},
        { { { "weap_cheytac_fire_plr", "dismay/weap_msr_fire_plr_layered.wav", 0.85f, 0.88f, 0.85f, 0.95f },
            { "weap_cheytac_fire_aki", "weapons/msr/weap_msr_slst_1.wav", 0.85f, 0.88f, 0.80f, 0.90f },
            { "weap_cheytac_fire_npc", "weapons/msr/weap_msr_slmn_1.wav", 0.87f, 0.92f, 1.20f, 1.30f },
            { "weap_cheytac_lift_plr", "foley/wpfoly_msr_reload_lift_v1.wav" },
            { "weap_cheytac_clipout_plr", "foley/wpfoly_msr_reload_clipout_v1.wav" },
            { "weap_cheytac_clipin_plr", "foley/wpfoly_msr_reload_clipin_v1.wav" },
            { "weap_cheytac_bolt_open_plr", "foley/wpfoly_msr_reload_boltopen_v1.wav" },
            { "weap_cheytac_bolt_close_plr", "foley/wpfoly_msr_reload_boltclose_v1.wav" },
            { "weap_cheytac_chamber_close_plr", "foley/wpfoly_msr_reload_boltclose_v1.wav" } } },
    };

    // MW3's Barrett .50cal (viewmodel_m82_iw5 with its scope) on MW2's Barrett,
    // from the same tool. Its reload foley is byte-identical to MW2's, so only
    // the fire aliases are swapped (MW3 volume and pitch; the player shot
    // carries the sniper mechanism layer).
    inline constexpr ModelSpec mw3Barrett = {
        "MW3 Barrett", "barrett_", nullptr, "viewmodel_m82_iw5", "dismay_barrett_v1", {}, {}, 0,
        Role::gun, nullptr, {},
        { { { "weap_barrett_fire_plr", "dismay/weap_barrett_fire_plr_layered.wav", 0.93f, 0.95f, 0.95f, 1.05f },
            { "weap_barrett_fire_aki", "weapons/barrett/weap_barrett_slst_2b.wav", 0.93f, 0.95f, 0.90f, 1.00f },
            { "weap_barrett_fire_npc", "weapons/barrett/weap_barrett_slmn_1.wav", 0.87f, 0.92f, 1.20f, 1.30f } } },
    };

    // The same Barrett in MW3's gold camo (viewmodel_m82_iw5_gold, its own
    // zone). Exclusive with mw3Barrett (functions.cpp) and listed after it, so
    // when switching, the plain one restores the shared aliases before this
    // one takes them.
    inline constexpr ModelSpec mw3BarrettGold = {
        "MW3 Gold Barrett", "barrett_", nullptr, "viewmodel_m82_iw5_gold", "dismay_barrett_gold_v1", {}, {}, 0,
        Role::gun, nullptr, {}, mw3Barrett.sounds,
    };

    inline constexpr const ModelSpec* models[] = { &r700, &dragunov, &m240, &airportArms, &msr, &mw3Barrett, &mw3BarrettGold };
    inline constexpr std::size_t modelCount = std::size(models);

    struct BuildError : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    // Pure: decompressed source zone plus its 21-byte file header in, complete
    // unsigned .ff file out. Throws BuildError on anything it cannot represent.
    std::vector<unsigned char> buildZone(const unsigned char* zone, std::size_t size,
        const unsigned char (&fileHeader)[21], const ModelSpec& spec);

    // Reads and inflates a fastfile from disk; throws BuildError.
    std::vector<unsigned char> readZone(const char* path, unsigned char (&fileHeader)[21]);

    enum class Status
    {
        off,
        building,   // extracting from the campaign zone (background thread)
        ready,      // zone file on disk, waiting to be in a match
        loading,    // engine is loading the zone
        active,     // model loaded and in use
        failed,
    };

    // Engine thread, once per frame, including while disabled. One flag per
    // entry of models[].
    void update(const std::array<bool, modelCount>& enabled) noexcept;

    Status status(std::size_t model) noexcept;
    // Short human-readable status for the menu (last frame's copy).
    const char* statusText(std::size_t model) noexcept;

    struct Replacement
    {
        const void* gun = nullptr;    // replaces DObj model 1
        const void* hands = nullptr;  // replaces DObj model 0
    };

    // Engine thread: replacements for this weapon and its current gun model
    // (for camo mapping); both null when nothing applies.
    Replacement replacementFor(const char* weaponName, const char* gunModelName) noexcept;

    // Multiplayer only inflates signed zones: DB_InflateInit raises "Disc read
    // error." for IWffu100. This detour starts a plain inflate for the
    // generated zones only; every other zone goes through the original.
    // Verified against iw4mp 2.0.14 (MCP :13337, 2026-10-04).
    inline constexpr std::uintptr_t inflateInitRva = 0x118180;
    inline constexpr unsigned char inflateInitSignature[] = {
        0x48, 0x83, 0xEC, 0x28, 0x33, 0xD2, 0x48, 0x8D, 0x05, 0xB3, 0x39, 0x25,
        0x00, 0x85, 0xC9, 0x48, 0x0F, 0x45, 0xC2, 0x48, 0x85, 0xC0, 0x75, 0x1D,
        0x4C, 0x8B, 0x05, 0xF1, 0xB0, 0xD6, 0x00
    };
    using InflateInitFn = std::int64_t (*)(unsigned int secure);
    inline InflateInitFn inflateInitOriginal = nullptr;  // set by MinHook in hooks::Setup
    bool inflateBindingsMatch() noexcept;
    std::int64_t inflateInitHook(unsigned int secure);
}
