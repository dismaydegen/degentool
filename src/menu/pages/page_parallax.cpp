#include "pages.hpp"

#include "../../dismay/functions.hpp"
#include "../../framework/parallaxhud.hpp"

namespace menu_pages {
	void RenderParallaxPage() noexcept {
		using iw4::parallaxhud::settings;

		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f, 3.f));
		ImGui::BeginGroup();
		{
			const ImVec2 origin(ImGui::GetCursorPos());
			const float leftX = origin.x - layout::leftPull;
			const float rightX = origin.x + layout::colWidth + layout::colGap;

			// Rows: checkbox ~32px, slider ~40px (framework/checkbox.cpp, slider.cpp).
			ImGui::SetCursorPos(ImVec2(leftX, origin.y));
			if(ksd::BeginChild(ICON_FA_EYE, "Parallax HUD", 370.f, layout::leftWidth))
			{
				if(!iw4::parallaxhud::IsInstalled())
				{
					ksd::Text("Unavailable: game version not recognised");
				}
				if(ksd::Checkbox("Enable Parallax HUD", &settings.enabled))
				{
					SendNotify(settings.enabled ? "Parallax HUD Enabled" : "Parallax HUD Disabled", 2.0f);
				}
				ksd::Checkbox("Move HUD Menus", &settings.menus);
				ksd::Checkbox("Move Script HUD Elements", &settings.hudElems);
				ksd::Checkbox("Move Fullscreen Items", &settings.unanchored);
				ksd::Checkbox("Keep Hitmarkers Still", &settings.ignore);
				ksd::SliderFloat("Strength", &settings.scale, 0.f, 3.f, "%.2f");
				ksd::SliderFloat("Smoothing", &settings.smoothing, 0.5f, 30.f, "%.1f");
				ksd::SliderFloat("Max Vertical (deg)", &settings.maxPitch, 0.f, 20.f, "%.1f");
				ksd::SliderFloat("Max Horizontal (deg)", &settings.maxYaw, 0.f, 20.f, "%.1f");
			}
			ksd::EndChild();

			ImGui::SetCursorPos(ImVec2(rightX, origin.y));
			if(ksd::BeginChild(ICON_FA_GEAR, "Motion", 560.f, layout::rightWidth))
			{
				ksd::SliderFloat("Look Sway", &settings.viewRate, -1.f, 1.f, "%.2f");
				ksd::SliderFloat("Animation Sway", &settings.animRate, -5.f, 5.f, "%.2f");
				ksd::SliderFloat("Step Bob Vertical", &settings.bobPitch, 0.f, 2.f, "%.2f");
				ksd::SliderFloat("Step Bob Horizontal", &settings.bobYaw, 0.f, 2.f, "%.2f");
				ksd::SliderFloat("Speed Kick Forward", &settings.linearForward, 0.f, 10.f, "%.2f");
				ksd::SliderFloat("Speed Kick Sideways", &settings.linearSide, 0.f, 10.f, "%.2f");
				ksd::SliderFloat("Speed Kick Vertical", &settings.linearUp, 0.f, 10.f, "%.2f");
				ksd::SliderFloat("Speed Kick Cap", &settings.linearMax, 1.f, 400.f, "%.0f");
				ksd::SliderFloat("Speed Kick Fade (s)", &settings.linearDecay, 0.05f, 3.f, "%.2f");
				ksd::SliderFloat("Cut Distance", &settings.snapDistance, 16.f, 1024.f, "%.0f");
				ksd::SliderFloat("Cut Angle", &settings.snapAngle, 5.f, 180.f, "%.0f");
				if(ksd::Button("Reset To Defaults", ImVec2(280.f, 30.f)))
				{
					const bool enabled = settings.enabled;
					settings = iw4::parallaxhud::Settings{};
					settings.enabled = enabled;
					SendNotify("Parallax HUD Reset", 2.0f);
				}
			}
			ksd::EndChild();
		}
		ImGui::EndGroup();
		ImGui::PopStyleVar();
	}
}
