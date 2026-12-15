#include "pages.hpp"

#include "../../dismay/functions.hpp"
#include "../../game/iw4hooks.h"

#include <cstdint>
#include <string>
#include <winuser.h>

namespace vars {

	char playerName[18][64] = {
		"client0", "client1", "client2", "client3", "client4", "client5", "client6", "client7",
		"client8", "client9", "client10", "client11", "client12", "client13", "client14", "client15",
		"client16", "client17",
	};
	char serverCommand[256] = "";
	const char* mapList[26] = {"mp_afghan", "mp_derail", "mp_estate", "mp_favela", "mp_highrise",
		"mp_invasion", "mp_checkpoint", "mp_quarry", "mp_rundown", "mp_rust", "mp_boneyard", "mp_nightshift", "mp_subbase",
		"mp_terminal", "mp_underpass", "mp_brecourt", "mp_complex", "mp_crash", "mp_compact", "mp_overgrown", "mp_storm",
		"mp_abandon", "mp_fuel2", "mp_strike", "mp_trailerpark", "mp_vacant"};
	const char* mapListDisplay[26] = {
			"Afghan", "Derail", "Estate", "Favela", "Highrise", "Invasion", "Karachi",
			"Quarry", "Rundown", "Rust", "Scrapyard", "Skidrow", "Sub Base", "Terminal",
			"Underpass", "Wasteland", "Bailout", "Crash", "Salvage",
			"Overgrown", "Storm", "Carnival", "Fuel", "Strike", "Trailer Park", "Vacant"};
	int selectedMap = 0;
	const char* gamemodeListDisplay[12] = {
		"Domination", "Team Deathmatch", "Search and Destroy", "Free-For-All", "Headquarters", "Demolition", "Sabotage", "Capture the Flag", "Global Thermonuclear War", "One Flag CTF", "VIP", "Arena"};
	const char* gamemodeList[12] = {
		"dom", "war", "sd", "ffa", "koth", "dem", "sab", "ctf", "gtnw", "oneflag", "vip", "arena"};
	int selectedGamemode = 0;
	int maxPlayers = 18;
	bool FFATeamFix = false;
	bool enableHostHotkeys = true;
	float sprintScale = 1.0f;
	float knockbackScale = 1000.0f;
	float backSpeedScale = 0.69f;
	bool enableDepatchBounces = false;
	bool enableDepatchBouncesEasy = false;
	bool enableDepatchElevators = false;
	bool proneCap360 = false;
	bool ladderCap360 = false;

	bool zeroVelocityOnLoad = false;
}

namespace menu_pages {
	void RenderHostPage() noexcept {
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f, 3.f));
		ImGui::BeginGroup();
		{
			const ImVec2 origin(ImGui::GetCursorPos());
			const float leftX = origin.x - layout::leftPull;
			const float rightX = origin.x + layout::colWidth + layout::colGap;

			ImGui::SetCursorPos(ImVec2(leftX, origin.y));
			if(ksd::BeginChild(ICON_FA_CROSSHAIRS, "Server", 420.f, 636))
			{
				ksd::Text("s = setClientDvar (Infects everyone in the lobby)");
				ImGui::Dummy(ImVec2(0.f, 1.f));
				ksd::Text("c = iPrintInBold (Puts Text In Center Of Screen, not permanent)");
				ImGui::Dummy(ImVec2(0.f, 1.f));
				ksd::Text("f = iPrintIn (Text Above Kill feed, not permanent)");
				ImGui::Dummy(ImVec2(0.f, 1.f));
				ksd::Text("J = setPlayerData (Allows You To Unlock Challenges, Sets Stats, etc.)");
				ImGui::Dummy(ImVec2(0.f, 1.f));
				ksd::Text("M = setVisionNaked (Sets on of the _mp visions)");
				ImGui::Dummy(ImVec2(0.f, 1.f));
				ksd::Text("n = player Volume?? (default is 1. 999+ is possible WARNING!!!)");
				ImGui::Dummy(ImVec2(0.f, 1.f));
				ksd::Text("Server Commands:");
				ImGui::Dummy(ImVec2(0.f, 1.f));
				ksd::InputTextOnly("##serverCommand", vars::serverCommand, sizeof(vars::serverCommand), 609.f);

				for (int i = 0; i < 18; i += 4)
				{
					for (int j = i; j < i + 4 && j < 18; ++j)
					{
						if (j > i)
							ImGui::SameLine();
						ksd::Text("%s", vars::playerName[j]);
					}
				}
				if(ksd::Button("Load Player Names", ImVec2(236.5f, 30.f)))
				{
					functions::loadPlayerNames();
					SendNotify("Players Loaded", 2.0f);
				}
			}
			if(ksd::Button("Send to ALL clients", ImVec2(236.5f, 30.f)))
			{
				if (!vars::serverCommand[0])
					SendNotify("Enter a server command first", 2.0f);
				else
				{
					const bool queued = SV_GameSendServerCommand(-1, 0, vars::serverCommand);
					SendNotify(queued ? "Server command queued"
						: iw4hooks::serverCommandUnavailableReason(), 3.0f);
				}
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Sends to connected clients in a match you are hosting.");
			ksd::EndChild();

			ImGui::SetCursorPos(ImVec2(leftX, origin.y + 480.f));
			if(ksd::BeginChild(ICON_FA_CROSSHAIRS, "Hosting", 355.f, layout::leftWidth))
			{
				ksd::SelectableListCombo("Select Map", &vars::selectedMap, vars::mapListDisplay, 26);
				ksd::SelectableListCombo("Gamemode", &vars::selectedGamemode, vars::gamemodeListDisplay, 12);
				ksd::SliderInt("Max Players", &vars::maxPlayers, 1, 18);
				ImGui::Dummy(ImVec2(0.f, 10.f));
				// Both confirmed not working on x64 as of 2026-09-04 - see
				// notes/change-map-fast-restart-x64.md for what was tried. Flagged here rather
				// than left looking functional; buttons kept (harmless no-ops) in case a future
				// pass re-derives SV_SpawnServer/MapRestart's real addresses.
				ImGui::TextColored(ImVec4(0.95f, 0.25f, 0.25f, 1.f), "Change Map / Fast Restart: known broken (x64)");
				if(ksd::Button("Change Map", ImVec2(132.f, 30.f)))
				{
					functions::ChangeGamemode();
					functions::ChangeMap();
					SendNotify("Map Changed", 2.0f);

				}ImGui::SameLine();
				if(ksd::Button("Fast Restart", ImVec2(132.f, 30.f)))
				{
					functions::FastRestart();
					SendNotify("Restarting Map...", 2.0f);
				}
				if(ksd::Button("Lock Lobby", ImVec2(132.f, 30.f)))
				{
					Cbuf_AddText(0, "g_password 666");
					SendNotify("Lobby locked", 2.0f);
				}ImGui::SameLine();
				if(ksd::Button("Match Settings", ImVec2(132.f, 30.f)))
				{
					OpenMenu(0, "popup_gamesetup");
					SendNotify("Enabled Match Settings", 2.0f);
				}
				if(ksd::Button("Start Match", ImVec2(282.f, 30.f)))
				{
					functions::ChangeGamemode();
					functions::doMaxPlayers(vars::maxPlayers);
					functions::doStartMatch();
					functions::doBalanceTeams();
					SendNotify("Map Started", 2.0f);
				}
				ImGui::Dummy(ImVec2(0.f, 4.f));

				if(ksd::Checkbox("FFA Team Fix", &vars::FFATeamFix)){
                    if(vars::FFATeamFix) SendNotify("Enabled FFA Fix", 2.0f);
                    if(!vars::FFATeamFix) SendNotify("Disabled FFA Fix", 2.0f);
				}


				if(ksd::Checkbox("Enable Host Hotkeys", &vars::enableHostHotkeys))
				{
				    if(vars::enableHostHotkeys) SendNotify("Enabled Host Hotkeys", 2.0f);
					if(!vars::enableHostHotkeys) SendNotify("Disabled Host Hotkeys", 2.0f);
				}
			}
			ksd::EndChild();

			// Comprehensive keybind list. Height is generously budgeted (14 text rows + 2
			// headers) - recount actual rows before shrinking this.
			ImGui::SetCursorPos(ImVec2(leftX, origin.y + 895.f));
			if(ksd::BeginChild(ICON_FA_KEYBOARD, "Keybinds", 420.f, layout::leftWidth))
			{
				ksd::Text("Always active:");
				ksd::Text("INSERT = Toggle Menu");
				ksd::Text("F8 = Cycle Filmtweak Preset");
				ksd::Text("F10 = Toggle Max Beauty Preset");
				ImGui::Dummy(ImVec2(0.f, 6.f));
				ksd::Text("Requires 'Enable Host Hotkeys' (above):");
				ksd::Text("F3 = Force Host");
				ksd::Text("F4 = Open Private Match Setup");
				ksd::Text("F5 = Quick Start Match");
				ksd::Text("X = Toggle Noclip");
			}
			ksd::EndChild();

			ImGui::SetCursorPos(ImVec2(rightX, origin.y + 480.f));
			if(ksd::BeginChild(ICON_FA_KEYBOARD, "Lobby Tweaks", 400.f, layout::rightWidth))
			{
				if(ksd::Button("Give Ammo", ImVec2(280.f, 30.f)))
				{
					functions::giveAmmo();
					SendNotify("Unlimited Ammo", 2.0f);
				}
				if(ksd::Button("Unlimited Time/Score", ImVec2(280.f, 30.f)))
				{
					// Also fires automatically from Start Match/F5 (doStartMatch) so it lands
					// before the gametype script initialises, not just when clicked in time -
					// see functions::sendUnlimitedTimeScore's comment. This button stays for
					// mid-session convenience (a new round within an ongoing match, etc.).
					functions::sendUnlimitedTimeScore();
					SendNotify("Unlimited Time and Score", 2.0f);
				}
				if(ksd::SliderFloat("Sprint Scale", &vars::sprintScale, 1.0f, 30.0f))
				{
					functions::sendSprintScale();
					SendNotify("Updated Sprint Scale", 2.0f);
				}
				ImGui::Dummy(ImVec2(0.f, 4.f));
				if(ksd::Button("360 Prone Cap Off", ImVec2(132.f, 30.f), vars::proneCap360))
				{
					vars::proneCap360 = true;
					Cbuf_AddText(0, "bg_prone_yawcap 360");
					SendNotify("360 Prone Cap Disabled", 2.0f);
				}ImGui::SameLine();
				if(ksd::Button("360 Prone Cap On", ImVec2(132.f, 30.f), !vars::proneCap360))
				{
					vars::proneCap360 = false;
					Cbuf_AddText(0, "bg_prone_yawcap 85");
					SendNotify("360 Prone Cap Enabled", 2.0f);
				}
				if(ksd::Button("360 Ladder Cap Off", ImVec2(132.f, 30.f), vars::ladderCap360))
				{
					vars::ladderCap360 = true;
					Cbuf_AddText(0, "bg_ladder_yawcap 360");
					SendNotify("360 Ladder Cap Disabled", 2.0f);
				}ImGui::SameLine();
				if(ksd::Button("360 Ladder Cap On", ImVec2(132.f, 30.f), !vars::ladderCap360))
				{
					vars::ladderCap360 = false;
					Cbuf_AddText(0, "bg_ladder_yawcap 100");
					SendNotify("360 Ladder Cap Enabled", 2.0f);
				}
				if(ksd::SliderFloat("Knockback Scale", &vars::knockbackScale, 1000, 999999))
				{
					functions::sendKnockbackScale();
				}
				if(ksd::SliderFloat("Back Speed Scale", &vars::backSpeedScale, 0.69f, 300.0f))
				{
					functions::sendBackSpeedScale();
				}
				if(ksd::Checkbox("Depatch Bounces", &vars::enableDepatchBounces))
				{
					if (vars::enableDepatchBounces)
					{
					    functions::sendBouncesToggle();
						vars::enableDepatchBouncesEasy = false;
					}
					if(vars::enableDepatchBounces){
					    SendNotify("Depatch Bounces Enabled", 2.0f);
					}
					else{
					    SendNotify("Depatch Bounces Disabled", 2.0f);
					}

				}
				if(ksd::Checkbox("Depatch Bounces Easy Mode", &vars::enableDepatchBouncesEasy))
				{
					if (vars::enableDepatchBounces)
					{
						vars::enableDepatchBounces = false;
						functions::sendBouncesToggleEasy();
					}
					if (vars::enableDepatchBouncesEasy)
					{
						SendNotify("Depatch Bounces Easy Mode Enabled", 2.0f);
					}
					else
					{
						SendNotify("Depatch Bounces Easy Mode Disabled", 2.0f);
					}
				}
				if(ksd::Checkbox("Depatch Elevators", &vars::enableDepatchElevators))
				{
					functions::sendElevatorsToggle();
					if (vars::enableDepatchElevators)
					{
						SendNotify("Depatch Elevators Enabled", 2.0f);
					}
					else
					{
						SendNotify("Depatch Elevators Disabled", 2.0f);
					}
				}
				// Moved here from the old "Practice Debug" panel 2026-09-04 - it's a save/load
				// (F6/F7) option, grouped with the other movement-practice toggles rather than
				// off in a standalone debug panel. Save (F6) is a pure read; load (F7) queues a
				// teleport that actually runs next frame from the Com_Frame hook, never from the
				// hotkey thread - see notes/save-load-position.md.
				if(ksd::Checkbox("Zero Velocity on Load", &vars::zeroVelocityOnLoad))
				{
					if(vars::zeroVelocityOnLoad) SendNotify("Velocity Zeroed on Load", 2.0f);
					else SendNotify("Velocity Preserved on Load", 2.0f);
				}
			}
			ksd::EndChild();
		}
		ImGui::EndGroup();
		ImGui::PopStyleVar();
	}
}
