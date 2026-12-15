#include "pages.hpp"

#include "../../../ext/imgui/imgui.h"
#include "../../../ext/imgui/imgui_internal.h"
#include "../../../ext/fonts/iconsfontawesome/IconsFontAwesome6.h"

#include "../../framework/framework.hpp"
#include "../../dismay/functions.hpp"
#include "../../game/iw4hooks.h"

#include <string>

namespace vars {

	bool enableTextChat = true;
	bool enableMouseOneToOne = false;
	bool highPollingMouseFix = false;

	int killstreakSlot1 = 0; // UAV
	int killstreakSlot2 = 2; // Care Package
	int killstreakSlot3 = 4; // Predator Missile
	bool ironSightIntervention = false;

	bool noSun = true;
	bool drawCamo = true;
	bool drawFog = true;
	bool drawBullets = true;
	bool clearGlass = false;
	bool pingText = true;

	// Was functions::readSensitivity() here, at static-init time - that runs as part of the
	// DLL's C runtime startup, well before hooks::Setup()/iw4::InitBase() ever executes (that
	// only happens on the thread DllMain spins up, after static init has already completed).
	// iw4::baseAddress was always still 0 at this point, so the read silently went through the
	// unresolved-offset path and returned 0.0f, permanently - nothing else ever re-reads it
	// (sensitivity isn't persisted to config.ini, unlike most other vars:: fields). Fixed
	// 2026-09-04: plain default here, real read moved to config::Load() where iw4::InitBase()
	// is guaranteed to have already run.
	float mouseSensitivity = 1.0f;
	float defaultFovMin = 1.0f;

	int framesPerSecond = 500; // on the slider's 1000/divisor grid
	float fieldOfView = 90.0f;
	float mapSize = 1.000f;
	float radarIconScale = 1.0f;

	bool enableFpsToggleHotkey = true;
	int fpsToggleJump = 250;
	int fpsToggleBounce = 333;



	int selectedFullbrightMode = 1;

	const char* fullbrightModes[5]{
		"Invert",
		"Normal",
		"Super",
		"Slight",
		"Dullish",
	};

	char console[256] = "";

	bool enableCustomPort = false;
	int customPort = 28961;

	bool netOptimise = true;
	int netMaxPackets = 125;

	int activeFilmtweakPreset = 0; // 0 = Off

	int fullbright = 0;
	int lightmap = 1;

	bool enableCrosshair = false;
	ImVec4 crosshair_color = ImColor(225, 255, 255);
	bool crosshairOutline = true;
	float crosshairGap = 1.8f;
	float crosshairLength = 3.5f;
	float crosshairThickness = 1.3f;
	float crosshairOutlineThickness = 1.0f;
	float crosshairScale = 1.0f;
	float crosshairLengthScale = 1.0f;
	float crosshairGapScale = 1.0f;
	bool crosshairCenterDot = false;
	bool crosshairTStyle = false;

	float fcg_gun_x = 0.0f;
	float fcg_gun_y = 0.0f;
	float fcg_gun_z = 0.0f;

}

namespace {
	bool FullbrightPresetActive(const int fb, const int lm) noexcept
	{
		return vars::fullbright == fb && vars::lightmap == lm;
	}

	// Must match ksd::BeginChild padding in child.cpp
	constexpr float childContentPadTop = 50.f;
	constexpr float panelGap = 10.f;

	// Frame rate is driven by functions::paceFrame (a QPC limiter on the Com_Frame hook),
	// so any target is reachable now and the number on the slider is the number you get.
	// The stops are still the classic 1000/divisor caps - 250, 333, 500, 1000 - because
	// those are the values people actually ask for. The divisor is just a tidy way to
	// enumerate them, not a constraint any more.
	constexpr int fpsMinDivisor = 1;  // 1000 fps
	constexpr int fpsMaxDivisor = 33; // ~30 fps

	// Slider steps ascend with FPS, so they run inverse to the divisor. Self-inverse -
	// the same mapping converts a step back into a divisor.
	constexpr int FpsStepFromDivisor(const int divisor) noexcept
	{
		return fpsMaxDivisor + 1 - divisor;
	}

	int FpsDivisorFromValue(const int fps) noexcept
	{
		const int divisor = fps > 0 ? 1000 / fps : 10;
		if (divisor < fpsMinDivisor)
			return fpsMinDivisor;
		if (divisor > fpsMaxDivisor)
			return fpsMaxDivisor;
		return divisor;
	}

	// Killstreak menu options. Display names + their playerdata refs.
	// Confirmed in-binary: uav, airdrop, predator_missile. The rest are the standard MW2
	// refs - if one doesn't apply in-game, correct it against mp/killstreakTable.csv.
	const char* const killstreakNames[] = {
		"UAV", "Counter UAV", "Care Package", "Sentry Gun", "Predator Missile", "Precision Airstrike",
		"Harrier Strike", "Attack Helicopter", "Emergency Airdrop", "Stealth Bomber",
		"Pave Low", "Chopper Gunner", "AC-130", "EMP", "Tactical Nuke"
	};
	const char* const killstreakRefs[] = {
		"uav", "counter_uav", "airdrop", "sentry", "predator_missile", "precision_airstrike",
		"harrier_airstrike", "helicopter", "airdrop_mega", "stealth_airstrike",
		"helicopter_flares", "helicopter_minigun", "ac130", "emp", "nuke"
	};
	constexpr int killstreakCount = 15;

	// Kill threshold for each killstreak (parallel to the lists above).
	const int killstreakKills[15] = { 3, 4, 4, 5, 5, 6, 7, 7, 8, 9, 9, 11, 11, 15, 25 };

	// MW2 rule: the 3 equipped killstreaks must all be at different kill counts, so two
	// streaks that share a count (e.g. Harrier & Attack Helicopter at 7) can't both be
	// picked, and the same streak can't be doubled up. After slot `changed` is set, bump
	// the other two slots forward until every slot's kill count is unique.
	void resolveKillstreakConflicts(int changed)
	{
		int* const slots[3] = { &vars::killstreakSlot1, &vars::killstreakSlot2, &vars::killstreakSlot3 };
		for (int j = 0; j < 3; ++j)
		{
			if (j == changed)
				continue;
			for (int guard = 0; guard < killstreakCount; ++guard)
			{
				bool collide = false;
				for (int k = 0; k < 3; ++k)
					if (k != j && killstreakKills[*slots[j]] == killstreakKills[*slots[k]]) { collide = true; break; }
				if (!collide)
					break;
				*slots[j] = (*slots[j] + 1) % killstreakCount;
			}
		}
	}
}

namespace menu_pages {
	void RenderMainPage() noexcept {
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f, 3.f));
		ImGui::BeginGroup();
		{
			const ImVec2 origin(ImGui::GetCursorPos());
			const float leftX = origin.x - layout::leftPull;
			const float rightX = origin.x + layout::colWidth + layout::colGap;
			// Checkbox and Slider both add an internal Dummy() on top of their own row height
			// (see framework/checkbox.cpp, slider.cpp), so budget generously rather than pixel-
			// count exactly - a little extra blank space at the bottom beats clipped content.
			// +30 2026-09-04: the cl_maxpackets/measured-pps Text() line and the FPS Indicator
			// checkbox below it were added after these base numbers were tuned and never
			// budgeted for, so the cl_maxpackets line was clipped until the panel was scrolled.
			// +40 2026-10-06: the Radar Icon Size slider (label + 6px gap + 6px track +
			// spacing, ~37px; see framework/slider.cpp).
			const float mainContentHeight = (vars::enableCustomPort ? 510.f : 475.f)
				+ (vars::netOptimise ? 180.f : 100.f); // Includes the snaps readout.
			const float crosshairContentHeight = 280.f;
			const float mainOuterHeight = mainContentHeight + childContentPadTop;
			const float crosshairY = origin.y + mainOuterHeight + panelGap;

			ImGui::SetCursorPos(ImVec2(leftX, origin.y));
			if(ksd::BeginChild(ICON_FA_CROSSHAIRS, "Main", mainContentHeight, layout::leftWidth))
			{
				if(ksd::Checkbox("Enable Text Chat", &vars::enableTextChat))
				{
					functions::toggleChat();
					if(vars::enableTextChat)
					{
						SendNotify("Chat Enabled", 2.0f);
					}
					else
					{
						SendNotify("Chat Disabled", 2.0f);
					}
					functions::toggleChat();
				}
				if(ksd::Checkbox("Enable Mouse 1:1", &vars::enableMouseOneToOne))
				{
					if(vars::enableMouseOneToOne)
					{
						SendNotify("Mouse 1:1 Enabled", 2.0f);
					}
					else
					{
						SendNotify("Mouse 1:1 Disabled", 2.0f);
					}

				}
				if(ksd::Checkbox("1000Hz Mouse Fix", &vars::highPollingMouseFix))
				{
					functions::setHighPollingMouseFix(vars::highPollingMouseFix);
					if(vars::highPollingMouseFix)
					{
						SendNotify("1000Hz Mouse Fix Enabled", 2.0f);
					}
					else
					{
						SendNotify("1000Hz Mouse Fix Disabled", 2.0f);
					}
				}
				if(ksd::Checkbox("Iron Sight Intervention", &vars::ironSightIntervention))
				{
					if(vars::ironSightIntervention)
					{
						SendNotify("Iron Sight Intervention Enabled", 2.0f);
					}
					else
					{
						SendNotify("Iron Sight Intervention Disabled", 2.0f);
					}

				}
				ksd::InputFloat("Sensitivity", &vars::mouseSensitivity);
				if(ksd::Button("Send Sensitivity", ImVec2(280.f, 30.f)))
				{
					functions::writeSensitivity(vars::mouseSensitivity);
					if(vars::mouseSensitivity)
					{
						SendNotify("Sensitivity Sent", 2.0f);
					}
				}
				{
					const int fpsDivisor = FpsDivisorFromValue(vars::framesPerSecond);
					// Snap to the grid so the pacer targets exactly what the label reads.
					// Idempotent - a snapped value maps back to the same divisor.
					vars::framesPerSecond = 1000 / fpsDivisor;
					int fpsStep = FpsStepFromDivisor(fpsDivisor);
					char fpsLabel[16];
					ImFormatString(fpsLabel, IM_ARRAYSIZE(fpsLabel), "%d", vars::framesPerSecond);
					// fpsLabel is the resolved value text, so Ctrl+Click entry has no
					// format to parse back - NoInput keeps it drag-only.
					if(ksd::SliderInt("Frames Per Second", &fpsStep,
						FpsStepFromDivisor(fpsMaxDivisor), FpsStepFromDivisor(fpsMinDivisor),
						fpsLabel, ImGuiSliderFlags_NoInput))
					{
						vars::framesPerSecond = 1000 / FpsStepFromDivisor(fpsStep);
					}
					// Ground truth, not just the configured target: the slider/hotkey value
					// above is only a request. This shows whether it is actually being
					// enforced by the QPC pacer (frame-time precise) or has fallen back to
					// the guarded millisecond-granularity patch - both are real engine-level
					// caps, this just tells you which one is live.
					//
					/*
					if (functions::isFramePacerActive())
					{
						ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.f), "Pacer: QPC-precise");
					}
					else
					{
						ImGui::TextColored(ImVec4(0.9f, 0.7f, 0.3f, 1.f), "Pacer: fallback (ms-granularity)");
					}
					*/
				}



				//ksd::InputInt("FPS 1", &vars::fpsToggleJump);
				//ksd::InputInt("FPS 2", &vars::fpsToggleBounce);
				/*
				if(ksd::Checkbox("Enable FPS Toggle Hotkey (V)", &vars::enableFpsToggleHotkey))
				{
					if(vars::enableFpsToggleHotkey)
					{
						SendNotify("FPS Toggle Hotkey Enabled", 2.0f);
					}
					else
					{
						SendNotify("FPS Toggle Hotkey Disabled", 2.0f);
					}
				}
				 */

				ksd::SliderFloat("Field Of View", &vars::fieldOfView, 65.0f, 120.0f, "%.0f");
				ksd::SliderFloat("Map Size", &vars::mapSize, 1.f, 2.0f);
				ksd::SliderFloat("Radar Icon Size", &vars::radarIconScale, 0.3f, 1.0f, "%.2f");
				ImGui::Dummy(ImVec2(0.f, 10.f));
				if(ksd::Button("Disconnect", ImVec2(280.f, 30.f)))
				{
					Cbuf_AddText(0, "disconnect");
					SendNotify("Disconnected", 2.0f);
				}
				ksd::Text("Console");
				ImGui::Dummy(ImVec2(0.f, 1.f));
				ksd::InputTextOnly("##console", vars::console, sizeof(vars::console), 290.f);
				if(ksd::Button("Send Console", ImVec2(280.f, 30.f)))
				{
					Cbuf_AddText(0, vars::console);
					SendNotify("Sent To Console", 2.0f);

				}
				/*
				if(ksd::Checkbox("Enable Custom Port?", &vars::enableCustomPort))
				{
					functions::sendCustomPort();
					if(vars::enableCustomPort)
					{
						SendNotify("Custom Port Enabled", 2.0f);
					}
					else
					{
						SendNotify("Custom Port Disabled", 2.0f);
					}
				}
				if (vars::enableCustomPort)
				{
					ksd::InputInt("Custom Port", &vars::customPort);
				}
				 */

				// cl_maxpackets registers with flags=0, so it isn't cheat-protected but also isn't
				// archived - it resets to 30 on every launch and can be overwritten mid-match by a
				// server-pushed setClientDvar. The toggle also sets snaps to 40; Com_Frame
				// (functions::tickNetSettings) maintains both and updates snaps userinfo.
				// See notes/net-settings-implementation.md.
				if(ksd::Checkbox("Network Optimisation", &vars::netOptimise))
				{
					if(vars::netOptimise)
					{
						functions::sendNetSettings();
						SendNotify("Network Optimisation Enabled", 2.0f);
					}
					else
					{
						SendNotify("Network Optimisation Disabled", 2.0f);
					}
				}
				if (vars::netOptimise)
				{
					if(ksd::SliderInt("Max Packets", &vars::netMaxPackets, 15, 125))
					{
						functions::sendNetSettings();
					}
					const int snaps = functions::getSnapsDvarLive();
					if (snaps >= 0)
						ksd::Text("Snaps: %d", snaps);
					else
						ksd::Text("Snaps: unavailable");
				}
				ksd::Text("cl_maxpackets: %d (measured %d/s)",
					functions::getMaxPacketsDvarLive(), functions::getMeasuredPacketsPerSecond());

				if(ksd::Checkbox("FPS Indicator", &features::watermark))
				{
					if(features::watermark)
					{
						SendNotify("FPS Indicator Enabled", 2.0f);
					}
					else
					{
						SendNotify("FPS Indicator Disabled", 2.0f);
					}
				}
			}
			ksd::EndChild();

			ImGui::SetCursorPos(ImVec2(leftX, crosshairY));
			if(ksd::BeginChild(ICON_FA_CROSSHAIRS, "Crosshair", crosshairContentHeight, layout::leftWidth))
			{
				if(ksd::Checkbox("Enable Crosshair", &vars::enableCrosshair))
				{
					functions::fuckTheCrosshairAway();
					if(vars::enableCrosshair)
					{
						SendNotify("Crosshair Enabled", 2.0f);
					}
					else
					{
						SendNotify("Crosshair Disabled", 2.0f);
					}
				}
				ImGui::ColorEdit4("Crosshair Color", (float*)&vars::crosshair_color, ImGuiColorEditFlags_AlphaPreview | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoInputs);
				ksd::Checkbox("Crosshair Outline", &vars::crosshairOutline);
				ksd::Checkbox("Center Dot", &vars::crosshairCenterDot);
				ksd::Checkbox("T-Style", &vars::crosshairTStyle);
				ksd::SliderFloat("Crosshair Scale", &vars::crosshairScale, 0.5f, 2.0f, "%.2f");
				ksd::SliderFloat("Crosshair Length", &vars::crosshairLengthScale, 0.5f, 3.0f, "%.2f");
				ksd::SliderFloat("Crosshair Gap", &vars::crosshairGapScale, 0.5f, 3.0f, "%.2f");
			}
			ksd::EndChild();

			// Right column order: Toggles -> Fullbright -> Filmtweak (grouped, since Fullbright
			// and Filmtweak interact - see notes/filmtweak-visuals.md §7) -> View
			// Model -> Killstreaks. Visual order is purely the SetCursorPos offsets below, not
			// source order, but they're kept in matching order for readability. Each offset is
			// the previous panel's offset + its content height + childContentPadTop(50) +
			// panelGap(10) - recompute the whole chain if you resize any panel above it, or
			// later panels clip exactly like the cl_maxpackets/filmtweak-readout bug did.
			ImGui::SetCursorPos(ImVec2(rightX, origin.y));
			if(ksd::BeginChild(ICON_FA_KEYBOARD, "Toggles", 205.f, layout::rightWidth))
			{
				if(ksd::Checkbox("Draw Sun", &vars::noSun))
				{
					functions::fuckTheSunAway();
					if(vars::noSun)
						SendNotify("Draw Sun Enabled", 2.0f);
					else
						SendNotify("Draw Sun Disabled", 2.0f);
				}
				if(ksd::Checkbox("Draw Camos", &vars::drawCamo))
				{
					functions::sendNoCamo();
					if(vars::drawCamo)
						SendNotify("Draw Camos Enabled", 2.0f);
					else
						SendNotify("Draw Camos Disabled", 2.0f);
				}
				if(ksd::Checkbox("Draw Fog", &vars::drawFog))
				{
					functions::sendNoFog();
					if(vars::drawFog)
						SendNotify("Draw Fog Enabled", 2.0f);
					else
						SendNotify("Draw Fog Disabled", 2.0f);
				}
				if(ksd::Checkbox("Draw Bullets", &vars::drawBullets))
				{
					functions::sendNoBullets();
					if(vars::drawBullets)
						SendNotify("Draw Bullets Enabled", 2.0f);
					else
						SendNotify("Draw Bullets Disabled", 2.0f);
				}
				if(ksd::Checkbox("Clear Glass", &vars::clearGlass))
				{
					functions::clearGlass();
					if(vars::clearGlass)
						SendNotify("Clear Glass Enabled", 2.0f);
					else
						SendNotify("Clear Glass Disabled", 2.0f);
				}
				if(ksd::Checkbox("Ping Text", &vars::pingText))
				{
					functions::sendPingText();
					if(vars::pingText)
						SendNotify("Ping Text Enabled", 2.0f);
					else
						SendNotify("Ping Text Disabled", 2.0f);
				}

			}
			ksd::EndChild();


			ImGui::SetCursorPos(ImVec2(rightX, origin.y + 265.f));
			if(ksd::BeginChild(ICON_FA_GEAR, "Fullbright", 190.f, layout::rightWidth))
			{
				if(ksd::Button("Invert", ImVec2(280.f, 30.f), FullbrightPresetActive(0, 0)))
				{
					vars::selectedFullbrightMode = 0;
					vars::fullbright = 0;
					vars::lightmap = 0;
					Cbuf_AddText(0, "r_fullbright 0;r_lightMap 0;");
					SendNotify("Inverted Fullbright", 2.0f);
				}
				if(ksd::Button("Normal", ImVec2(280.f, 30.f), FullbrightPresetActive(0, 1)))
				{
					vars::selectedFullbrightMode = 1;
					vars::fullbright = 0;
					vars::lightmap = 1;
					Cbuf_AddText(0, "r_fullbright 0;r_lightMap 1;");
					SendNotify("Fullbright Off", 2.0f);
				}
				if(ksd::Button("Super", ImVec2(280.f, 30.f), FullbrightPresetActive(0, 2)))
				{
					vars::selectedFullbrightMode = 2;
					vars::fullbright = 0;
					vars::lightmap = 2;
					Cbuf_AddText(0, "r_fullbright 0;r_lightMap 2;");
					SendNotify("Super Fullbright", 2.0f);
				}
				if(ksd::Button("Slight", ImVec2(280.f, 30.f), FullbrightPresetActive(0, 3)))
				{
					vars::selectedFullbrightMode = 3;
					vars::fullbright = 0;
					vars::lightmap = 3;
					Cbuf_AddText(0, "r_fullbright 0;r_lightMap 3;");
					SendNotify("Slight Fullbright", 2.0f);
				}
				if(ksd::Button("Dullish", ImVec2(280.f, 30.f), FullbrightPresetActive(1, 1)))
				{
					// Real r_fullbright bypasses postFX, so filmtweak presets have no visible
					// effect while Dullish is active - a known, accepted tradeoff, not a bug.
					// See notes/filmtweak-visuals.md.
					vars::selectedFullbrightMode = 4;
					vars::fullbright = 1;
					vars::lightmap = 1;
					Cbuf_AddText(0, "r_fullbright 1;r_lightMap 1;");
					SendNotify("Dullish Fullbright", 2.0f);
				}
			}
			ksd::EndChild();

			// Filmtweak visual presets - see notes/filmtweak-visuals.md. Segmented preset
			// selector, mirrors the 360-cap button-pair pattern in page_host.cpp. F8 also cycles
			// these with the menu closed - DrawFilmtweakIndicator (functions.cpp) shows the
			// active preset on-screen for that case, so this readout is just for confirming a
			// write actually landed while the menu's open. Grouped right under FullbriostFX for
			// every preset (see the Dullish button's comment, and notes/filmtweak-visuals.md §7 -
			// a purely cosmetic, accepted tradeoff, not a bug). Height bumped 150->185 2026-09-04:
			// the contrast/desat readout line below the button rows was clipped at 150.
			ImGui::SetCursorPos(ImVec2(rightX, origin.y + 515.f));
			if(ksd::BeginChild(ICON_FA_EYE, "Filmtweak", 85.f, layout::rightWidth))
			{
				if(ksd::Button("Off", ImVec2(132.f, 30.f), vars::activeFilmtweakPreset == 0))
				{
					functions::sendFilmtweakPreset(0);
					SendNotify("Filmtweak: Off", 2.0f);
				}
				ImGui::SameLine();
				if(ksd::Button("Cinematic", ImVec2(132.f, 30.f), vars::activeFilmtweakPreset == 1))
				{
					functions::sendFilmtweakPreset(1);
					SendNotify("Filmtweak: Cinematic", 2.0f);
				}
				if(ksd::Button("Vibrant", ImVec2(132.f, 30.f), vars::activeFilmtweakPreset == 2))
				{
					functions::sendFilmtweakPreset(2);
					SendNotify("Filmtweak: Vibrant", 2.0f);
				}
				ImGui::SameLine();
				if(ksd::Button("Cool", ImVec2(132.f, 30.f), vars::activeFilmtweakPreset == 3))
				{
					functions::sendFilmtweakPreset(3);
					SendNotify("Filmtweak: Cool/Contrast", 2.0f);
				}
			}
			ksd::EndChild();

			ImGui::SetCursorPos(ImVec2(rightX, origin.y + 660.f));
			if(ksd::BeginChild(ICON_FA_GUN, "View Model", 155.f, layout::rightWidth))
			{
				if(ksd::SliderFloat("Gun X", &vars::fcg_gun_x, -10.f, 10.f, "%.2f"))
					functions::sendViewModel();
				if(ksd::SliderFloat("Gun Y", &vars::fcg_gun_y, -10.f, 10.f, "%.2f"))
					functions::sendViewModel();
				if(ksd::SliderFloat("Gun Z", &vars::fcg_gun_z, -10.f, 10.f, "%.2f"))
					functions::sendViewModel();
				if(ksd::Button("Reset View Model", ImVec2(280.f, 30.f)))
				{
				// Default values
					vars::fcg_gun_x = 0.0f;
					vars::fcg_gun_y = 0.0f;
					vars::fcg_gun_z = 0.0f;
					functions::sendViewModel();
					SendNotify("View Model Reset", 2.0f);
				}
			}
			ksd::EndChild();

			ImGui::SetCursorPos(ImVec2(rightX, origin.y + 875.f));
			if(ksd::BeginChild(ICON_FA_GEAR, "Killstreaks", 145.5f, layout::rightWidth))
			{
				if (ksd::SelectableListCombo("Killstreak 1", &vars::killstreakSlot1, killstreakNames, killstreakCount, 6))
					resolveKillstreakConflicts(0);
				if (ksd::SelectableListCombo("Killstreak 2", &vars::killstreakSlot2, killstreakNames, killstreakCount, 6))
					resolveKillstreakConflicts(1);
				if (ksd::SelectableListCombo("Killstreak 3", &vars::killstreakSlot3, killstreakNames, killstreakCount, 6))
					resolveKillstreakConflicts(2);
				if(ksd::Button("Apply Killstreaks", ImVec2(280.f, 30.f)))
				{
					functions::applyKillstreaks(
						killstreakRefs[vars::killstreakSlot1],
						killstreakRefs[vars::killstreakSlot2],
						killstreakRefs[vars::killstreakSlot3]);
				}
			}
			ksd::EndChild();
		}
		ImGui::EndGroup();
		ImGui::PopStyleVar();
	}
}
