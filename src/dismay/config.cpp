#include "config.h"
#include "../framework/parallaxhud.hpp"
#include "functions.hpp"
#include "../menu/pages/page_main.hpp"
#include "../framework/settings.h"
#include "../game/iw4hooks.h"

#include <Windows.h>
#include <string>
#include <cstdlib>

std::string config::GetConfigPath()
{
	char path[MAX_PATH];
	HMODULE hm = NULL;

	if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
							GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
						   (LPCSTR)&GetConfigPath, &hm) == 0)
	{
		return "dismay_config.ini";
	}

	if (GetModuleFileNameA(hm, path, sizeof(path)) == 0)
	{
		return "dismay_config.ini";
	}

	std::string strPath = path;
	size_t lastSlash = strPath.find_last_of("\\/");
	if (lastSlash != std::string::npos)
		strPath = strPath.substr(0, lastSlash);

	return strPath + "\\dismay_config.ini";
}

void config::Save()
{
	std::string file = GetConfigPath();

	auto WriteInt = [&](const char* section, const char* key, int val) {
		WritePrivateProfileStringA(section, key, std::to_string(val).c_str(), file.c_str());
	};
	auto WriteFloat = [&](const char* section, const char* key, float val) {
		WritePrivateProfileStringA(section, key, std::to_string(val).c_str(), file.c_str());
	};
	auto WriteBool = [&](const char* section, const char* key, bool val) {
		WritePrivateProfileStringA(section, key, val ? "1" : "0", file.c_str());
	};

	WriteInt("Visuals", "FPS", vars::framesPerSecond);
	WriteInt("Visuals", "FpsToggleJump", vars::fpsToggleJump);
	WriteInt("Visuals", "FpsToggleBounce", vars::fpsToggleBounce);
	WriteFloat("Visuals", "FOV", vars::fieldOfView);
	WriteBool("Visuals", "DrawSun", vars::noSun);
	WriteBool("Visuals", "NoCamoEnabled", vars::drawCamo);
	WriteBool("Visuals", "NoFogEnabled", vars::drawFog);
	WriteBool("Visuals", "NoBulletsEnabled", vars::drawBullets);
	WriteBool("Visuals", "ClearGlass", vars::clearGlass);
	WriteInt("Visuals", "Fullbright", vars::fullbright);
	WriteInt("Visuals", "LightMap", vars::lightmap);

	WriteBool("Misc", "Chat", vars::enableTextChat);
	WriteBool("Misc", "Mouse11", vars::enableMouseOneToOne);
	WriteBool("Misc", "HighPollingMouseFix", vars::highPollingMouseFix);
	WriteFloat("Misc", "MapSize", vars::mapSize);
	WriteFloat("Misc", "RadarIconScale", vars::radarIconScale);
	WriteBool("Parallax", "Enabled", iw4::parallaxhud::settings.enabled);
	WriteBool("Parallax", "Menus", iw4::parallaxhud::settings.menus);
	WriteBool("Parallax", "HudElems", iw4::parallaxhud::settings.hudElems);
	WriteBool("Parallax", "Unanchored", iw4::parallaxhud::settings.unanchored);
	WriteBool("Parallax", "Ignore", iw4::parallaxhud::settings.ignore);
	WriteFloat("Parallax", "Scale", iw4::parallaxhud::settings.scale);
	WriteFloat("Parallax", "Smoothing", iw4::parallaxhud::settings.smoothing);
	WriteFloat("Parallax", "MaxPitch", iw4::parallaxhud::settings.maxPitch);
	WriteFloat("Parallax", "MaxYaw", iw4::parallaxhud::settings.maxYaw);
	WriteFloat("Parallax", "ViewRate", iw4::parallaxhud::settings.viewRate);
	WriteFloat("Parallax", "AnimRate", iw4::parallaxhud::settings.animRate);
	WriteFloat("Parallax", "BobPitch", iw4::parallaxhud::settings.bobPitch);
	WriteFloat("Parallax", "BobYaw", iw4::parallaxhud::settings.bobYaw);
	WriteFloat("Parallax", "LinearForward", iw4::parallaxhud::settings.linearForward);
	WriteFloat("Parallax", "LinearSide", iw4::parallaxhud::settings.linearSide);
	WriteFloat("Parallax", "LinearUp", iw4::parallaxhud::settings.linearUp);
	WriteFloat("Parallax", "LinearMax", iw4::parallaxhud::settings.linearMax);
	WriteFloat("Parallax", "LinearDecay", iw4::parallaxhud::settings.linearDecay);
	WriteFloat("Parallax", "SnapDistance", iw4::parallaxhud::settings.snapDistance);
	WriteFloat("Parallax", "SnapAngle", iw4::parallaxhud::settings.snapAngle);
	WriteBool("Misc", "PingText", vars::pingText);
	WriteBool("Misc", "NetOptimise", vars::netOptimise);
	WriteInt("Misc", "NetMaxPackets", vars::netMaxPackets);
	WriteInt("Misc", "FilmtweakPreset", vars::activeFilmtweakPreset);
	WriteInt("Misc", "KillstreakSlot1", vars::killstreakSlot1);
	WriteInt("Misc", "KillstreakSlot2", vars::killstreakSlot2);
	WriteInt("Misc", "KillstreakSlot3", vars::killstreakSlot3);

	WriteInt("UI", "AccentR", static_cast<int>(colors::accent_color.x * 255.f));
	WriteInt("UI", "AccentG", static_cast<int>(colors::accent_color.y * 255.f));
	WriteInt("UI", "AccentB", static_cast<int>(colors::accent_color.z * 255.f));
	WriteInt("UI", "AccentA", static_cast<int>(colors::accent_color.w * 255.f));

	// Custom crosshair: vars::enableCrosshair is the only toggle; fuckTheCrosshairAway reads the same flag for cg_drawCrosshair.
	WriteBool("UI", "EnableCrosshair", vars::enableCrosshair);
	WriteBool("UI", "CrosshairOutline", vars::crosshairOutline);
	WriteInt("UI", "CrosshairR", static_cast<int>(vars::crosshair_color.x * 255.f));
	WriteInt("UI", "CrosshairG", static_cast<int>(vars::crosshair_color.y * 255.f));
	WriteInt("UI", "CrosshairB", static_cast<int>(vars::crosshair_color.z * 255.f));
	WriteInt("UI", "CrosshairA", static_cast<int>(vars::crosshair_color.w * 255.f));
	WriteFloat("UI", "CrosshairGap", vars::crosshairGap);
	WriteFloat("UI", "CrosshairLength", vars::crosshairLength);
	WriteFloat("UI", "CrosshairThickness", vars::crosshairThickness);
	WriteFloat("UI", "CrosshairOutlineThickness", vars::crosshairOutlineThickness);
	WriteFloat("UI", "CrosshairScale", vars::crosshairScale);
	WriteFloat("UI", "CrosshairLengthScale", vars::crosshairLengthScale);
	WriteFloat("UI", "CrosshairGapScale", vars::crosshairGapScale);
	WriteBool("UI", "CrosshairCenterDot", vars::crosshairCenterDot);
	WriteBool("UI", "CrosshairTStyle", vars::crosshairTStyle);
	WriteFloat("UI", "GunX", vars::fcg_gun_x);
	WriteFloat("UI", "GunY", vars::fcg_gun_y);
	WriteFloat("UI", "GunZ", vars::fcg_gun_z);

	WritePrivateProfileStringA(NULL, NULL, NULL, file.c_str());
}

void config::Load()
{
	// Not persisted like everything below - read live from the game instead, every time. Safe
	// here regardless of whether an ini exists yet: config::Load() only ever runs from
	// gui::SetupMenu(), which is well after hooks::Setup()/iw4::InitBase() has already resolved
	// the module base (see the comment on vars::mouseSensitivity's declaration for why the old
	// static-init-time read was always broken).
	vars::mouseSensitivity = functions::readSensitivity();

	std::string file = GetConfigPath();

	if (GetFileAttributesA(file.c_str()) == INVALID_FILE_ATTRIBUTES)
		return;

	auto ReadInt = [&](const char* section, const char* key, int def) -> int {
		return GetPrivateProfileIntA(section, key, def, file.c_str());
	};
	auto ReadFloat = [&](const char* section, const char* key, float def) -> float {
		char result[32];
		GetPrivateProfileStringA(section, key, std::to_string(def).c_str(), result, 32, file.c_str());
		return static_cast<float>(atof(result));
	};
	auto ReadBool = [&](const char* section, const char* key, bool def) -> bool {
		return GetPrivateProfileIntA(section, key, def ? 1 : 0, file.c_str()) == 1;
	};

	vars::framesPerSecond   = ReadInt("Visuals", "FPS", 500);
	vars::fpsToggleJump     = ReadInt("Visuals", "FpsToggleJump", 250);
	vars::fpsToggleBounce   = ReadInt("Visuals", "FpsToggleBounce", 333);
	vars::fieldOfView       = ReadFloat("Visuals", "FOV", 90.0f);
	vars::noSun             = ReadBool("Visuals", "DrawSun", true);
	vars::drawCamo            = ReadBool("Visuals", "NoCamoEnabled", false);
	vars::drawFog             = ReadBool("Visuals", "NoFogEnabled", false);
	vars::drawBullets         = ReadBool("Visuals", "NoBulletsEnabled", false);
	vars::clearGlass        = ReadBool("Visuals", "ClearGlass", false);
	vars::fullbright        = ReadInt("Visuals", "Fullbright", 0);
	vars::lightmap          = ReadInt("Visuals", "LightMap", 0);

	vars::enableTextChat    = ReadBool("Misc", "Chat", true);
	vars::enableMouseOneToOne = ReadBool("Misc", "Mouse11", false);
	vars::highPollingMouseFix = ReadBool("Misc", "HighPollingMouseFix", false);
	vars::mapSize           = ReadFloat("Misc", "MapSize", 1.0f);
	vars::radarIconScale    = ReadFloat("Misc", "RadarIconScale", 1.0f);
	const iw4::parallaxhud::Settings defaults{};
	iw4::parallaxhud::settings.enabled = ReadBool("Parallax", "Enabled", defaults.enabled);
	iw4::parallaxhud::settings.menus = ReadBool("Parallax", "Menus", defaults.menus);
	iw4::parallaxhud::settings.hudElems = ReadBool("Parallax", "HudElems", defaults.hudElems);
	iw4::parallaxhud::settings.unanchored = ReadBool("Parallax", "Unanchored", defaults.unanchored);
	iw4::parallaxhud::settings.ignore = ReadBool("Parallax", "Ignore", defaults.ignore);
	iw4::parallaxhud::settings.scale = ReadFloat("Parallax", "Scale", defaults.scale);
	iw4::parallaxhud::settings.smoothing = ReadFloat("Parallax", "Smoothing", defaults.smoothing);
	iw4::parallaxhud::settings.maxPitch = ReadFloat("Parallax", "MaxPitch", defaults.maxPitch);
	iw4::parallaxhud::settings.maxYaw = ReadFloat("Parallax", "MaxYaw", defaults.maxYaw);
	iw4::parallaxhud::settings.viewRate = ReadFloat("Parallax", "ViewRate", defaults.viewRate);
	iw4::parallaxhud::settings.animRate = ReadFloat("Parallax", "AnimRate", defaults.animRate);
	iw4::parallaxhud::settings.bobPitch = ReadFloat("Parallax", "BobPitch", defaults.bobPitch);
	iw4::parallaxhud::settings.bobYaw = ReadFloat("Parallax", "BobYaw", defaults.bobYaw);
	iw4::parallaxhud::settings.linearForward = ReadFloat("Parallax", "LinearForward", defaults.linearForward);
	iw4::parallaxhud::settings.linearSide = ReadFloat("Parallax", "LinearSide", defaults.linearSide);
	iw4::parallaxhud::settings.linearUp = ReadFloat("Parallax", "LinearUp", defaults.linearUp);
	iw4::parallaxhud::settings.linearMax = ReadFloat("Parallax", "LinearMax", defaults.linearMax);
	iw4::parallaxhud::settings.linearDecay = ReadFloat("Parallax", "LinearDecay", defaults.linearDecay);
	iw4::parallaxhud::settings.snapDistance = ReadFloat("Parallax", "SnapDistance", defaults.snapDistance);
	iw4::parallaxhud::settings.snapAngle = ReadFloat("Parallax", "SnapAngle", defaults.snapAngle);
	vars::pingText          = ReadBool("Misc", "PingText", true);
	vars::netOptimise       = ReadBool("Misc", "NetOptimise", true);
	vars::netMaxPackets     = ReadInt("Misc", "NetMaxPackets", 100);
	vars::activeFilmtweakPreset = ReadInt("Misc", "FilmtweakPreset", 0);
	vars::killstreakSlot1   = ReadInt("Misc", "KillstreakSlot1", 0);
	vars::killstreakSlot2   = ReadInt("Misc", "KillstreakSlot2", 2);
	vars::killstreakSlot3   = ReadInt("Misc", "KillstreakSlot3", 4);

	int r = ReadInt("UI", "AccentR", 255);
	int g = ReadInt("UI", "AccentG", 255);
	int b = ReadInt("UI", "AccentB", 255);
	int a = ReadInt("UI", "AccentA", 255);
	colors::accent_color = ImVec4(r / 255.f, g / 255.f, b / 255.f, a / 255.f);

	// Custom crosshair + geometry; EnableCrosshair 1:1 with fuckTheCrosshairAway / DrawCrosshairOverlay.
	vars::enableCrosshair = ReadBool("UI", "EnableCrosshair", false);
	vars::crosshairOutline = ReadBool("UI", "CrosshairOutline", true);
	int cr = ReadInt("UI", "CrosshairR", 225);
	int cg = ReadInt("UI", "CrosshairG", 255);
	int cb = ReadInt("UI", "CrosshairB", 255);
	int ca = ReadInt("UI", "CrosshairA", 255);
	vars::crosshair_color = ImVec4(cr / 255.f, cg / 255.f, cb / 255.f, ca / 255.f);
	vars::crosshairGap = ReadFloat("UI", "CrosshairGap", 1.8f);
	vars::crosshairLength = ReadFloat("UI", "CrosshairLength", 3.5f);
	vars::crosshairThickness = ReadFloat("UI", "CrosshairThickness", 1.3f);
	vars::crosshairOutlineThickness = ReadFloat("UI", "CrosshairOutlineThickness", 1.0f);
	vars::crosshairScale = ReadFloat("UI", "CrosshairScale", 1.0f);
	vars::crosshairLengthScale = ReadFloat("UI", "CrosshairLengthScale", 1.0f);
	vars::crosshairGapScale = ReadFloat("UI", "CrosshairGapScale", 1.0f);
	vars::crosshairCenterDot = ReadBool("UI", "CrosshairCenterDot", false);
	vars::crosshairTStyle = ReadBool("UI", "CrosshairTStyle", false);
	vars::fcg_gun_x = ReadFloat("UI", "GunX", 0.0f);
	vars::fcg_gun_y = ReadFloat("UI", "GunY", 0.0f);
	vars::fcg_gun_z = ReadFloat("UI", "GunZ", 0.0f);

	// ApplyToGame -> fuckTheCrosshairAway (same vars::enableCrosshair gate as DrawCrosshairOverlay).
	ApplyToGame();
}

void config::ApplyToGame()
{
	functions::sendFPSandFOV();
	functions::sendMapSize();
	functions::toggleChat();
	functions::sendFOVMin();
	functions::mouseFix();
	functions::setHighPollingMouseFix(vars::highPollingMouseFix);
	functions::fuckTheSunAway();
	functions::sendNoCamo();
	functions::sendNoFog();
	functions::sendNoBullets();
	functions::sendFilmtweakPreset(vars::activeFilmtweakPreset);
	functions::clearGlass();
	functions::sendPingText();
	functions::sendNetSettings();
	functions::sendPartyMinPlayers();
	functions::sendViewKickReduction();
	functions::fuckTheCrosshairAway(); // Reads vars::enableCrosshair (persisted as EnableCrosshair).
	functions::sendViewModel();

	// Simple real-dvar reapply, matching the Dullish button (see its comment in page_main.cpp
	// for why the "safe Dullish" workaround was reverted 2026-09-04 - it white-screened the
	// game, worse than the cosmetic filmtweak-invisibility tradeoff it was trying to avoid).
	// One behavior for every Fullbright mode now, load-time and click-time alike.
	const std::string lightMapCmd = "r_lightMap " + std::to_string(vars::lightmap) + ";";
	const std::string fullbrightCmd = "r_fullbright " + std::to_string(vars::fullbright) + ";";
	Cbuf_AddText(0, fullbrightCmd.c_str());
	Cbuf_AddText(0, lightMapCmd.c_str());
}
