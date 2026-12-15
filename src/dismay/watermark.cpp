#include "watermark.hpp"

#include <cfloat>
#include <cstdio>

#include "../../ext/imgui/imgui.h"
#include "../framework/settings.h"
#include "../menu/pages/page_main.hpp"

namespace watermark
{
	void render() noexcept
	{
		if (!features::watermark)
		{
			return;
		}

		ImDrawList* drawList = ImGui::GetBackgroundDrawList();
		if (drawList == nullptr)
		{
			return;
		}

		// Shows the pacer's *target* (vars::framesPerSecond), not a measured render rate -
		// a toggle hotkey press reads back here instantly, before the pacer has converged.
		char text[32]{};
		sprintf_s(text, sizeof(text), "FPS: %d", vars::framesPerSecond);

		ImU32 color = IM_COL32(255, 255, 255, 255);
		if (vars::framesPerSecond == vars::fpsToggleBounce)
		{
			color = IM_COL32(255, 191, 0, 255);
		}
		else if (vars::framesPerSecond == vars::fpsToggleJump)
		{
			color = IM_COL32(80, 220, 255, 255);
		}

		const float fontSize = 40.0f;
		ImFont* font = ImGui::GetFont();
		const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);

		const float x = (ImGui::GetIO().DisplaySize.x - textSize.x) * 0.5f;
		const float y = 40.0f;
		const float padding = 10.0f;

		drawList->AddRectFilled(
			ImVec2(x - padding, y - padding),
			ImVec2(x + textSize.x + padding, y + textSize.y + padding),
			IM_COL32(0, 0, 0, 160),
			4.0f);

		drawList->AddText(font, fontSize, ImVec2(x + 2.0f, y + 2.0f), IM_COL32(0, 0, 0, 255), text);
		drawList->AddText(font, fontSize, ImVec2(x, y), color, text);
	}
}
