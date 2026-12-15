#pragma once

#include <cstdint>
#include <string>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include "../game/iw4structs.hpp"

namespace functions
{
	void startFeatureWorker() noexcept;
	void stopFeatureWorker() noexcept;
	void syncImGuiMouseDrawCursor() noexcept;
	void handleMouseCursor();
	bool isFramePacerActive() noexcept;

	void SetDvarInt(std::uintptr_t dvarAddress, int value);
	void SetDvarFloat(std::uintptr_t dvarAddress, float value);
	void SetDvarVec3(std::uintptr_t dvarAddress, const float value[3]);
	int getHostId() noexcept;

	// Filmtweak visual presets - see notes/filmtweak-visuals.md. F8 cycles Off/Cinematic/Vibrant/
	// Cool through the engine's postFX color-grade dvars. Pure dvar writes (no engine calls, no
	// entity/collision state), so unlike the practice-mode teleport path these are safe to call
	// directly from the hotkey thread - no Com_Frame restriction needed.
	const char* getFilmtweakPresetName(int index) noexcept;
	void sendFilmtweakPreset(int index) noexcept;
	void cycleFilmtweakPreset() noexcept;
	// Re-assert throttled internally (~1x/sec), same rationale as tickNetSettings - non-archived
	// postFX dvars can reset on a map load or be pushed by a server. Call every frame from Com_Frame.
	void tickFilmtweakReassert() noexcept;
	// Lightweight always-on-screen corner label showing the active preset, so it's readable with
	// the menu closed (F8 is meant to be usable mid-match). Call from the EndScene hook, same as
	// DrawCrosshairOverlay.
	void DrawFilmtweakIndicator() noexcept;

	// F10 "Max Beauty" - see notes/f9-max-graphics-preset.md. Cinematic filmtweak + DOF/glow-
	// bloom/env-map/specular/texture-res pushed toward max quality. Toggle, not one-shot: caches
	// every dvar's value the first time it's enabled and restores exactly that (not a guessed
	// "default") when toggled off. Pure dvar writes, no engine calls - safe from the hotkey thread,
	// same risk class as the filmtweak/net-settings writes.
	void toggleMaxBeautyPreset() noexcept;
	bool isMaxBeautyEnabled() noexcept;

	// Practice-mode: single-slot save/load via the engine's own TeleportPlayer.
	// savePracticePosition() is a pure read, safe from any thread (hotkey handler included).
	// requestPracticeLoad() only sets a pending flag - same, safe from any thread. The actual
	// engine call happens in applyPendingPracticeTeleport(), which must only ever be called from
	// the Com_Frame hook (main thread) - see the threading rule in CLAUDE.md.
	void savePracticePosition() noexcept;
	void requestPracticeLoad() noexcept;
	void applyPendingPracticeTeleport() noexcept;
	// Kills the visual "warp" on load by clearing the client's leftover prediction error for a
	// few frames after a teleport. Must be called every frame from the Com_Frame hook, same as
	// applyPendingPracticeTeleport - see notes/save-load-position.md section 7.
	void clearPendingPracticePredictionError() noexcept;

	// O/P tap-move: a single-frame +moveleft/+moveright pulse, for elevator (ledge clip-up)
	// setup where the engine's own `wait` is blocked in binds (sv_cheats-gated, confirmed not
	// available even offline on this install). Same pending-flag pattern as practice load:
	// the hotkey handler (any thread) only requests a tap; applyPendingElevatorTaps(), main
	// thread only via the Com_Frame hook, does the actual +/-move Cbuf_AddText pair one frame
	// apart. Holding the key down does not retrigger - the request is edge-detected once per
	// physical press, same as every other hotkey in handleHotkeys().
	void requestElevatorTapLeft() noexcept;
	void requestElevatorTapRight() noexcept;
	void applyPendingElevatorTaps() noexcept;

	// Network optimisation (cl_maxpackets + fixed snaps 40) - see notes/net-settings-implementation.md.
	// cl_maxpackets registers with flags=0: not cheat-protected (applies fine online), but also
	// not archived, so it resets to its default of 30 on every launch and can be overwritten
	// mid-match by a server-pushed setClientDvar. sendNetSettings() writes maxpackets and queues
	// snaps for Com_Frame, where its userinfo dirty flag belongs. tickNetSettings() handles the
	// pending request, then checks both values once/sec and samples measured packets/sec.
	void sendNetSettings() noexcept;
	void tickNetSettings() noexcept;
	int getMaxPacketsDvarLive() noexcept;
	int getSnapsDvarLive() noexcept; // Last game-thread sample, or -1 when unavailable.
	int getMeasuredPacketsPerSecond() noexcept;

	void fuckTheSunAway() noexcept;
	void clearGlass() noexcept;
	void sendNoCamo() noexcept;
	void sendNoFog() noexcept;
	void sendNoBullets() noexcept;
	void sendFPSandFOV() noexcept;
	// QPC frame limiter, called once per frame from the Com_Frame hook. setFramePacerActive
	// tells sendFPSandFOV whether the hook installed; if it didn't, com_maxfps goes back to
	// driving the engine's own limiter.
	void paceFrame() noexcept;
	void setFramePacerActive(bool active) noexcept;
	void sendMapSize() noexcept;
	void sendFOVMin() noexcept;
	void toggleChat() noexcept;
	void mouseFix();
	void setHighPollingMouseFix(bool enable);
	// Queues persistent selection edits; Com_Frame resolves and applies the schema paths.
	void setKillstreak(int slot, const char* name);
	void applyKillstreaks(const char* ks1, const char* ks2, const char* ks3);
	void applyPendingKillstreaks();
	const char* consumeKillstreakResult() noexcept;
	void doSaveBarracks();
	void loadProfileStats() noexcept;
	void sendProfileStats();
	// Profile requests execute on Com_Frame; results update UI values on EndScene.
	void applyPendingProfileStats();
	bool profileStatsBusy() noexcept;
	const char* consumeProfileStatsResult() noexcept;
	bool sendGoldDeagleClasses() noexcept;
	void writeMemory(std::uintptr_t dwAddress, void* bytes, DWORD dwSize);
	bool unlockAll(); // Queues the local profile unlock; false if another profile request is busy.
	void sendPrestige(int prestige);
	void sendRank();
	void WriteBytes(LPVOID address, const char* bytes, int length);
	void doMaxPlayers(int amount);
	// GSC-side scr_*_timelimit/scorelimit dvars (no cached global - Cbuf_AddText "set" is the
	// only mechanism). Read once by the gametype script at match start, so this is called both
	// standalone (Host page button) and automatically from doStartMatch() below.
	void sendUnlimitedTimeScore() noexcept;
	void doStartMatch();
	void doBalanceTeams();
	void FastRestart();
	void ChangeMap();
	void ChangeGamemode();
	void doForceHost();
	void doFFATeamFix();
	void handleHotkeys();
	void sendElevatorsToggle();
	void sendBouncesToggle();
	void sendBouncesToggleEasy();
	void giveAmmo();
	char* getPlayerName(int client);
	void sendCustomPort();
	void doIronSight();
	void writeSensitivity(float sens);
	float readSensitivity() noexcept;
	void menuUITweaks() noexcept;
	void sendSprintScale();
	void sendKnockbackScale();
	void sendBackSpeedScale();
	void sendPingText();
	// party_minplayers 1 (self-hosted private match, so 1 player - the host - is always enough:
	// no waiting on a player-count countdown to start, no ending early for "too few" players)
	// plus the two lobby countdown timers zeroed - see notes/prematch-countdown.md. Unconditional,
	// no toggle - applied once at startup from config::ApplyToGame, same as sendViewKickReduction
	// below. New 2026-09-04 (never wired up on x86 either).
	void sendPartyMinPlayers() noexcept;
	// Zeroes weapon-fire view kick and view bob (bg_viewKick*/bg_viewBob* - camera shake/sway from
	// firing and moving). Unconditional, no toggle - applied once at startup from
	// config::ApplyToGame so it's set every time the game is launched and the tool injected.
	void sendViewKickReduction() noexcept;
	bool sendUnlockAllClients();
	void loadPlayerNames();
	void DrawCrosshairOverlay() noexcept;
	void NetworkFix() noexcept;
	void fuckTheCrosshairAway() noexcept;
	void sendViewModel() noexcept;
	bool isInGameNotSpectating();
	bool isInKillcam() noexcept;
	void applyMenuFogColor() noexcept;
}
