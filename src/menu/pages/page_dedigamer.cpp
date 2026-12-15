#include "pages.hpp"

#include "../../../ext/imgui/imgui_internal.h"

#include "../../game/iw4hooks.h"

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <numeric>
#include <string>
#include <vector>

#include <Windows.h>
#include <shellapi.h>

namespace menu_pages {

namespace {

// Table columns in display order. The values double as the sort ids.
enum Column : int {
	Col_Server = 0,
	Col_Players,
	Col_Map,
	Col_Gametype,
	Col_Uptime,
	Col_Join,
	Col_Count
};

constexpr float kPanelHeight = 420.f;
constexpr float kPanelWidth = 636.f;

constexpr ImVec2 kActionButtonSize(160.f, 28.f);
constexpr float kActionButtonGap = 10.f;
constexpr DWORD kReconnectDelayMs = 1000;

constexpr float kTableHeight = 300.f;
constexpr float kRowMinHeight = 38.f;
constexpr float kNameOffsetX = 6.f;
constexpr float kJoinColumnWidth = 96.f;
constexpr ImVec2 kJoinButtonSize(72.f, 30.f);
constexpr float kJoinOffsetX = 16.f;
constexpr float kRowHoverAlpha = 0.1f;
constexpr ImVec4 kCellTextColor(1.f, 1.f, 1.f, 1.f);
constexpr ImVec4 kTransparent(0.f, 0.f, 0.f, 0.f);
constexpr char kNoJoinText[] = "\xe2\x80\x94"; // em dash

// Vertical centring inside a row. It is the same for every row, so it is
// worked out once per frame.
struct RowMetrics {
	float innerHeight; // row height without the cell padding
	float textPadY;    // gap above a line of text
	float joinPadY;    // gap above the Join button
};

// Display order of DedigamerState::servers, as indices into it.
struct DisplayOrder {
	std::vector<int> indices;
	unsigned long builtForTick = 0; // DedigamerState::lastFetchTick when built
	bool uniformRows = false;       // every row is the same height (see DrawServerTable)
};

DisplayOrder g_displayOrder; // render thread only

// ---------------------------------------------------------------------------
// Sorting
// ---------------------------------------------------------------------------

template <typename T>
int Compare(const T lhs, const T rhs) noexcept
{
	return (lhs > rhs) - (lhs < rhs);
}

int FillTier(const DedigamerServer& server) noexcept
{
	return static_cast<int>(ksd::GetPlayerFillTier(server.currentPlayers, server.totalPlayers));
}

float FillRatio(const DedigamerServer& server) noexcept
{
	return server.totalPlayers > 0
		? static_cast<float>(server.currentPlayers) / static_cast<float>(server.totalPlayers)
		: 0.f;
}

// The feed sends uptime as text ("12 hours 20 mins"). This turns it into
// seconds so the column sorts by duration, not alphabetically. Numbers
// without a unit are read as clock fields ("1:02:03").
std::uint64_t UptimeSeconds(const std::string& text) noexcept
{
	std::uint64_t total = 0;
	const char* p = text.c_str();
	while (*p != '\0')
	{
		if (*p < '0' || *p > '9')
		{
			++p;
			continue;
		}

		std::uint64_t value = 0;
		for (; *p >= '0' && *p <= '9'; ++p)
		{
			// Far beyond any real uptime; keeps junk input from overflowing.
			if (value < 100000000)
			{
				value = value * 10 + static_cast<std::uint64_t>(*p - '0');
			}
		}
		while (*p == ' ')
		{
			++p;
		}

		switch (*p | 0x20) // lower-cases a letter
		{
		case 'w': total += value * 604800; break;
		case 'd': total += value * 86400; break;
		case 'h': total += value * 3600; break;
		case 'm': total += value * 60; break;
		case 's': total += value; break;
		default: total = total * 60 + value; break;
		}
	}
	return total;
}

// Order when no column is selected: fullest first, then most players, then
// name. Negative when a goes first.
int CompareDefault(const DedigamerServer& a, const DedigamerServer& b) noexcept
{
	if (const int cmp = Compare(FillTier(b), FillTier(a)))
	{
		return cmp;
	}
	if (const int cmp = Compare(FillRatio(b), FillRatio(a)))
	{
		return cmp;
	}
	if (const int cmp = Compare(b.currentPlayers, a.currentPlayers))
	{
		return cmp;
	}
	return a.name.compare(b.name);
}

// Ascending order for one column. Negative when a goes first.
int CompareColumn(const DedigamerServer& a, const DedigamerServer& b, const int column) noexcept
{
	switch (column)
	{
	case Col_Server:
		return a.name.compare(b.name);
	case Col_Players:
		if (const int cmp = Compare(FillTier(a), FillTier(b)))
		{
			return cmp;
		}
		if (const int cmp = Compare(a.currentPlayers, b.currentPlayers))
		{
			return cmp;
		}
		if (const int cmp = Compare(a.totalPlayers, b.totalPlayers))
		{
			return cmp;
		}
		return a.name.compare(b.name);
	case Col_Map:
		return a.map.compare(b.map);
	case Col_Gametype:
		return a.gametype.compare(b.gametype);
	case Col_Uptime:
		return Compare(UptimeSeconds(a.uptime), UptimeSeconds(b.uptime));
	default:
		return 0;
	}
}

// Rebuilds the display order only when a fetch replaced the list or the sort
// column changed. Every other frame reuses the order it already has.
void UpdateDisplayOrder(const DedigamerState& state) noexcept
{
	const std::vector<DedigamerServer>& servers = state.servers;
	std::vector<int>& order = g_displayOrder.indices;
	ImGuiTableSortSpecs* const specs = ImGui::TableGetSortSpecs();

	// The fetch stamps lastFetchTick in the same locked block that swaps in a
	// new list, so a changed stamp means the list may have changed.
	const bool listChanged = order.size() != servers.size() ||
		g_displayOrder.builtForTick != state.lastFetchTick;
	if (!listChanged && !(specs && specs->SpecsDirty))
	{
		return;
	}

	order.resize(servers.size());
	std::iota(order.begin(), order.end(), 0);
	g_displayOrder.builtForTick = state.lastFetchTick;
	// A row without a Join button is shorter than the rest.
	g_displayOrder.uniformRows = std::all_of(servers.begin(), servers.end(),
		[](const DedigamerServer& server) { return !server.joinUrl.empty(); });
	if (!specs)
	{
		return;
	}

	// Ties fall back to the fetch order so the result is always the same.
	if (specs->SpecsCount == 0)
	{
		std::sort(order.begin(), order.end(), [&servers](const int lhs, const int rhs) {
			const int cmp = CompareDefault(servers[lhs], servers[rhs]);
			return cmp != 0 ? cmp < 0 : lhs < rhs;
		});
	}
	else
	{
		const int column = static_cast<int>(specs->Specs[0].ColumnUserID);
		const bool ascending = specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
		std::sort(order.begin(), order.end(), [&servers, column, ascending](const int lhs, const int rhs) {
			const int cmp = CompareColumn(servers[lhs], servers[rhs], column);
			if (cmp == 0)
			{
				return lhs < rhs;
			}
			return ascending ? cmp < 0 : cmp > 0;
		});
	}
	specs->SpecsDirty = false;
}

// ---------------------------------------------------------------------------
// Reconnect
// ---------------------------------------------------------------------------

// Reconnect disconnects at once and rejoins kReconnectDelayMs later. Returns
// true once, when that wait is over.
bool TakeDueReconnect(DedigamerState& state) noexcept
{
	if (!state.reconnectPending)
	{
		return false;
	}
	// A signed difference stays correct when GetTickCount() wraps.
	if (static_cast<LONG>(GetTickCount() - state.reconnectTriggerTick) < 0)
	{
		return false;
	}
	state.reconnectPending = false;
	return true;
}

// ---------------------------------------------------------------------------
// Drawing. The caller holds state.mtx for all of it.
// ---------------------------------------------------------------------------

void DrawStatus(const DedigamerState& state) noexcept
{
	if (state.fetching)
	{
		ksd::Text("Fetching...");
	}
	else if (!state.error.empty())
	{
		ksd::Text("Error: %s", state.error.c_str());
	}

	if (!state.fetched)
	{
		return;
	}
	if (state.totalCapacity > 0)
	{
		const float percent =
			static_cast<float>(state.totalPlayers) / static_cast<float>(state.totalCapacity) * 100.f;
		ksd::Text("Total Players: %d / %d (%.1f%%)", state.totalPlayers, state.totalCapacity, static_cast<double>(percent));
	}
	else
	{
		ksd::Text("Total Players: %d / %d", state.totalPlayers, state.totalCapacity);
	}
}

void DrawActions(DedigamerState& state) noexcept
{
	if (ksd::Button("Refresh", kActionButtonSize))
	{
		// Same effect as dedigamer::Refresh(), which would re-take the held lock.
		state.lastFetchTick = 0;
		SendNotify("Refreshing...", 2.0f);
	}

	ImGui::SameLine(0.f, kActionButtonGap);
	if (ksd::Button("Disconnect", kActionButtonSize))
	{
		Cbuf_AddText(0, "disconnect");
		SendNotify("Disconnected", 2.0f);
	}

	ImGui::SameLine(0.f, kActionButtonGap);
	const bool hasLastJoin = !state.lastJoinUrl.empty();
	const bool pending = state.reconnectPending;
	ImGui::BeginDisabled(!hasLastJoin || pending);
	const bool pressed = ksd::Button(pending ? "Reconnecting..." : "Reconnect", kActionButtonSize);
	ImGui::EndDisabled();
	if (pressed)
	{
		Cbuf_AddText(0, "disconnect");
		state.reconnectPending = true;
		state.reconnectTriggerTick = GetTickCount() + kReconnectDelayMs;
		SendNotify("Reconnecting...", 2.0f);
	}
	else if (!hasLastJoin && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
	{
		ImGui::SetTooltip("No recent join URL");
	}
}

// Width for a fixed column that has to fit `sample`, plus some slack.
float ColumnWidth(const char* const sample, const float slack) noexcept
{
	return ImGui::CalcTextSize(sample).x + ImGui::GetStyle().CellPadding.x * 2.f + slack;
}

// Moves to a column and pushes its content down by padY to centre it.
void BeginCell(const int column, const float padY) noexcept
{
	ImGui::TableSetColumnIndex(column);
	if (padY > 0.f)
	{
		ImGui::Dummy(ImVec2(0.f, padY));
	}
}

void CellText(const std::string& text) noexcept
{
	ImGui::TextUnformatted(text.data(), text.data() + text.size());
}

// Draws one row. Returns true when its Join button was pressed.
bool DrawServerRow(
	const int index,
	const DedigamerServer& server,
	const std::string& lastJoinUrl,
	const RowMetrics& metrics) noexcept
{
	ImGui::TableNextRow(ImGuiTableRowFlags_None, kRowMinHeight);
	ImGui::PushID(index);

	// An invisible selectable across the whole row takes its hover and clicks;
	// the server name is then drawn on the same line.
	ImGui::TableSetColumnIndex(Col_Server);
	const float cellTopY = ImGui::GetCursorPosY();
	ImGui::Selectable(
		"##row",
		false,
		ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
		ImVec2(0.f, metrics.innerHeight));
	bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) ||
		ImGui::TableGetHoveredRow() == ImGui::TableGetRowIndex();
	ImGui::SameLine(0.f, kNameOffsetX);
	ImGui::SetCursorPosY(cellTopY + metrics.textPadY);
	CellText(server.name);

	BeginCell(Col_Players, metrics.textPadY);
	ksd::TableCellPlayers(server.currentPlayers, server.totalPlayers);

	BeginCell(Col_Map, metrics.textPadY);
	CellText(server.map);

	BeginCell(Col_Gametype, metrics.textPadY);
	CellText(server.gametype);

	BeginCell(Col_Uptime, metrics.textPadY);
	CellText(server.uptime);

	const bool canJoin = !server.joinUrl.empty();
	BeginCell(Col_Join, canJoin ? metrics.joinPadY : metrics.textPadY);
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + kJoinOffsetX);
	bool joinPressed = false;
	if (canJoin)
	{
		// Highlighted while this is the server Reconnect would rejoin.
		joinPressed = ksd::Button("Join", kJoinButtonSize, server.joinUrl == lastJoinUrl);
		hovered = hovered || ImGui::IsItemHovered();
	}
	else
	{
		ImGui::TextUnformatted(kNoJoinText);
	}

	ksd::TableRowHoverAccent(hovered, kRowHoverAlpha);
	ImGui::PopID();
	return joinPressed;
}

// Draws the server table. Fills urlToOpen when a Join button is pressed.
void DrawServerTable(DedigamerState& state, std::string& urlToOpen) noexcept
{
	constexpr ImGuiTableFlags tableFlags =
		ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
		ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate;
	if (!ImGui::BeginTable("DedigamerServers", Col_Count, tableFlags, ImVec2(0.f, kTableHeight)))
	{
		return;
	}

	ImGui::TableSetupColumn("Server", ImGuiTableColumnFlags_WidthStretch, 0.f, Col_Server);
	ImGui::TableSetupColumn(
		"Players",
		ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_PreferSortDescending,
		ColumnWidth("99/99", 6.f),
		Col_Players);
	ImGui::TableSetupColumn("Map", ImGuiTableColumnFlags_WidthFixed, ColumnWidth("mp_checkpoint", 8.f), Col_Map);
	ImGui::TableSetupColumn("Gametype", ImGuiTableColumnFlags_WidthFixed, ColumnWidth("Ground War", 4.f), Col_Gametype);
	ImGui::TableSetupColumn("Uptime", ImGuiTableColumnFlags_WidthFixed, ColumnWidth("99:99:99", 4.f), Col_Uptime);
	ImGui::TableSetupColumn(
		"##Join",
		ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoSort,
		kJoinColumnWidth,
		Col_Join);
	ImGui::TableHeadersRow();

	UpdateDisplayOrder(state);

	const float innerHeight = kRowMinHeight - ImGui::GetStyle().CellPadding.y * 2.f;
	const RowMetrics metrics{
		innerHeight,
		ImMax(0.f, (innerHeight - ImGui::GetTextLineHeight()) * 0.5f),
		ImMax(0.f, (innerHeight - kJoinButtonSize.y) * 0.5f),
	};

	// Styling shared by every row, pushed once: the row selectable draws
	// nothing, and cell text is white.
	ImGui::PushStyleColor(ImGuiCol_Header, kTransparent);
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, kTransparent);
	ImGui::PushStyleColor(ImGuiCol_HeaderActive, kTransparent);
	ImGui::PushStyleColor(ImGuiCol_Text, kCellTextColor);

	const std::vector<int>& order = g_displayOrder.indices;
	const int rowCount = static_cast<int>(order.size());
	const auto drawRows = [&](const int first, const int last) {
		for (int row = first; row < last; ++row)
		{
			const int index = order[row];
			const DedigamerServer& server = state.servers[index];
			if (DrawServerRow(index, server, state.lastJoinUrl, metrics))
			{
				SendNotify("Joining...", 2.0f);
				state.lastJoinUrl = server.joinUrl;
				urlToOpen = server.joinUrl;
			}
		}
	};

	// Only the rows scrolled into view are built. The clipper works out the
	// scroll range from one row's height, so it is used only while every row
	// is the same height; otherwise all rows are built.
	if (g_displayOrder.uniformRows)
	{
		ImGuiListClipper clipper;
		clipper.Begin(rowCount);
		while (clipper.Step())
		{
			drawRows(clipper.DisplayStart, clipper.DisplayEnd);
		}
	}
	else
	{
		drawRows(0, rowCount);
	}

	ImGui::PopStyleColor(4);
	ImGui::EndTable();
}

void DrawPanel(DedigamerState& state, std::string& urlToOpen) noexcept
{
	ksd::Text("Dedigamer Servers:");
	ImGui::Separator();

	DrawStatus(state);
	DrawActions(state);

	if (state.fetched && !state.servers.empty())
	{
		ImGui::Separator();
		DrawServerTable(state, urlToOpen);
	}
}

} // namespace

void RenderDedigamerPage() noexcept
{
	dedigamer::g_tabOpen.store(true);

	DedigamerState& state = dedigamer::g_state;
	std::string urlToOpen; // a join link to launch once the lock is released

	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f, 3.f));
	ImGui::BeginGroup();
	{
		const ImVec2 origin(ImGui::GetCursorPos());
		ImGui::SetCursorPos(ImVec2(origin.x - layout::leftPull, origin.y));

		const bool visible = ksd::BeginChild(ICON_FA_GLOBE, "Server Browser", kPanelHeight, kPanelWidth);
		{
			// One lock for the frame. The fetch thread only ever holds it for
			// a moment, so neither side waits long.
			std::lock_guard<std::mutex> lock(state.mtx);
			if (TakeDueReconnect(state))
			{
				urlToOpen = state.lastJoinUrl;
			}
			if (visible)
			{
				DrawPanel(state, urlToOpen);
			}
		}
		ksd::EndChild();
	}
	ImGui::EndGroup();
	ImGui::PopStyleVar();

	// ShellExecute can block for a while, so it runs after the widgets are
	// submitted and without the lock.
	if (!urlToOpen.empty())
	{
		ShellExecuteA(nullptr, "open", urlToOpen.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	}
}

} // namespace menu_pages
