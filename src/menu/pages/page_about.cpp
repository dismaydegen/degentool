#include "pages.hpp"

#include "../../dismay/config.h"
#include "../../dismay/functions.hpp"
#include "../../game/iw4hooks.h"
#include "../../game/functions.hpp"
#include "../../game/campaign_model.hpp"

#include <string>

namespace menu_pages {
	namespace {
		// Visible height of the scrolling sight list; about five rows.
		constexpr float sightListHeight = 130.f;

		struct SightToggle {
			const char* label;
			bool* value;
		};

		const SightToggle acogSights[] = {
			{ "ACR Red Dot", &features::redDotIntervention },
			{ "TAR-21 Red Dot", &features::tar21SightIntervention },
			{ "ACR Holographic", &features::holographicIntervention },
			{ "F2000 Red Dot", &features::f2000RedDotIntervention },
		};

		const SightToggle scopes[] = {
			{ "Barrett Scope", &features::barrettScopeIntervention },
			{ "WA2000 Scope", &features::wa2000ScopeIntervention },
			{ "M21 EBR Scope", &features::m21ScopeIntervention },
			{ "AUG HBAR Swarovski Scope", &features::augScopeIntervention },
		};

		// Checkboxes where enabling one clears the rest of its group.
		template <std::size_t N>
		void SightToggles(const char* group, const SightToggle (&toggles)[N]) {
			ksd::Text(group);
			for(const auto& toggle : toggles)
			{
				if(ksd::Checkbox(toggle.label, toggle.value))
				{
					if(*toggle.value)
					{
						for(const auto& other : toggles)
						{
							if(other.value != toggle.value)
							{
								*other.value = false;
							}
						}
					}
					const std::string message = std::string(toggle.label) + (*toggle.value ? " Intervention Enabled" : " Intervention Disabled");
					SendNotify(message.c_str(), 2.0f);
				}
			}
		}
	}

	void RenderAboutPage() noexcept {
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f, 3.f));
		ImGui::BeginGroup();
		{
			const ImVec2 origin(ImGui::GetCursorPos());
			const float leftX = origin.x - layout::leftPull;
			const float rightX = origin.x + layout::colWidth + layout::colGap;

			ImGui::SetCursorPos(ImVec2(leftX, origin.y));
			if(ksd::BeginChild(ICON_FA_CROSSHAIRS, "Config", 155.f + sightListHeight, layout::leftWidth))
			{
				ksd::Text(".ini file is located in the same directory");
				ksd::Text("as the DLL.");
				if(ksd::Button("Load Config", ImVec2(280.f, 30.f)))
				{
					config::Load();
				}
				if(ksd::Button("Save Config", ImVec2(280.f, 30.f)))
				{
					config::Save();
				}
				ImGui::ColorEdit4("Custom Menu Color", (float*)&colors::accent_color, ImGuiColorEditFlags_AlphaPreview | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoInputs);
				// Only one sight per group: the ACOG sights, then the scopes.
				// They scroll inside a fixed area so the panel keeps its size.
				ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, ImVec4(0.f, 0.f, 0.f, 0.f));
				ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, colors::accent_color);
				ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, colors::accent_color);
				ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, colors::accent_color);
				// ksd text and checkbox captions draw 9px left of the cursor, so the
				// list needs that much left padding or its first letters are clipped.
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9.f, 0.f));
				if(ImGui::BeginChild("##InterventionSights", ImVec2(0.f, sightListHeight), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground))
				{
					SightToggles("Intervention ACOG Sight", acogSights);
					SightToggles("Intervention Scope", scopes);
					ksd::Text("Campaign Weapon Models");
					// The R700 and the MSR both replace the Intervention: one at a time.
					if(ksd::Checkbox("R700 (Oil Rig) on Intervention", &features::r700Intervention))
					{
						if(features::r700Intervention)
						{
							features::msrIntervention = false;
						}
						SendNotify(features::r700Intervention ? "R700 Intervention Enabled" : "R700 Intervention Disabled", 2.0f);
					}
					if(features::r700Intervention)
					{
						ksd::Text("%s", iw4::campaign_model::statusText(0));
					}
					if(ksd::Checkbox("Dragunov (Cliffhanger) on M21 EBR", &features::dragunovM21))
					{
						SendNotify(features::dragunovM21 ? "Dragunov M21 EBR Enabled" : "Dragunov M21 EBR Disabled", 2.0f);
					}
					if(features::dragunovM21)
					{
						ksd::Text("%s", iw4::campaign_model::statusText(1));
					}
					if(ksd::Checkbox("M240 (No Russian) on RPD", &features::m240Rpd))
					{
						SendNotify(features::m240Rpd ? "M240 RPD Enabled" : "M240 RPD Disabled", 2.0f);
					}
					if(features::m240Rpd)
					{
						ksd::Text("%s", iw4::campaign_model::statusText(2));
					}
					if(ksd::Checkbox("No Russian arms (all weapons)", &features::airportArmsAll))
					{
						SendNotify(features::airportArmsAll ? "No Russian Arms Enabled" : "No Russian Arms Disabled", 2.0f);
					}
					if(features::airportArmsAll)
					{
						ksd::Text("%s", iw4::campaign_model::statusText(3));
					}
					ksd::Text("Other Games");
					if(ksd::Checkbox("MSR (MW3) on Intervention", &features::msrIntervention))
					{
						if(features::msrIntervention)
						{
							features::r700Intervention = false;
						}
						SendNotify(features::msrIntervention ? "MSR Intervention Enabled" : "MSR Intervention Disabled", 2.0f);
					}
					if(features::msrIntervention)
					{
						ksd::Text("%s", iw4::campaign_model::statusText(4));
					}
					if(ksd::Checkbox("Barrett .50cal (MW3) on Barrett", &features::barrettMw3))
					{
						SendNotify(features::barrettMw3 ? "MW3 Barrett Enabled" : "MW3 Barrett Disabled", 2.0f);
					}
					if(features::barrettMw3)
					{
						if(ksd::Checkbox("Gold camo", &features::barrettMw3Gold))
						{
							SendNotify(features::barrettMw3Gold ? "MW3 Barrett Gold Enabled" : "MW3 Barrett Gold Disabled", 2.0f);
						}
						ksd::Text("%s", iw4::campaign_model::statusText(features::barrettMw3Gold ? 6 : 5));
					}
				}
				ImGui::EndChild();
				ImGui::PopStyleVar();
				ImGui::PopStyleColor(4);
/*
  	if(ksd::Checkbox("Brainrot", &features::brainrot))
				{
					if(features::brainrot)
					{
						SendNotify("Brainrot Enabled", 2.0f);
					}
					else
					{
						SendNotify("Brainrot Disabled", 2.0f);
					}
				}
				if(ksd::Checkbox("Menu Fog Color", &features::menuFogColor))
				{
					if(features::menuFogColor)
					{
						SendNotify("Menu Fog Color Enabled", 2.0f);
					}
					else
					{
						SendNotify("Menu Fog Color Disabled", 2.0f);
					}
				}
				ImGui::ColorEdit4("Fog Color", (float*)&features::menu_fog_color, ImGuiColorEditFlags_AlphaPreview | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoInputs);
				if(ksd::Checkbox("Menu Background", &features::menuBgTint))
				{
					if(features::menuBgTint)
					{
						SendNotify("Menu Background Tint Enabled", 2.0f);
					}
					else
					{
						SendNotify("Menu Background Tint Disabled", 2.0f);
					}
				}
				ImGui::ColorEdit4("BG Color", (float*)&features::menu_bg_color, ImGuiColorEditFlags_AlphaPreview | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoInputs);


 */
			}

			ksd::EndChild();

			ImGui::SetCursorPos(ImVec2(rightX, origin.y));
			if(ksd::BeginChild(ICON_FA_KEYBOARD, "Links & Credits", 175.f, layout::rightWidth))
			{
				ksd::Text("MAJOR Thanks to:");
				ksd::TextLinkOpenURL("KingsleydotDev", "https://github.com/KingsleydotDev");
				ksd::TextLinkOpenURL("GRIIM", "https://x.com/GRIIMtB");
				ksd::Text("Founder (for suggestions and testing)");
				ImGui::Separator();
				ksd::Text("Big thanks to haggis for converting to x64");
			}
			ksd::EndChild();
		}
		ImGui::EndGroup();
		ImGui::PopStyleVar();
	}
}
