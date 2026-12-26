/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */


/**
 * @file rts_base_gui.cpp Windows of the towns and military buildings, and the build menu of the engineers.
 *
 * Everything here is local to one player: the game state is only changed by commands.
 */

#include "../stdafx.h"
#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../gfx_func.h"
#include "../strings_func.h"
#include "../tilehighlight_func.h"
#include "../town.h"
#include "../viewport_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "rts_base_gui.h"
#include "rts_building.h"
#include "rts_cmd.h"
#include "rts_gui.h"
#include "rts_town.h"
#include "rts_unit.h"

#include "../widgets/rts_widget.h"

#include "../table/sprites.h"
#include "table/strings.h"

#include "../safeguards.h"

/** Number of hire buttons in the window; no place offers more units. */
static constexpr uint RTS_HIRE_BUTTONS = 5;
/** Lines of text in the information panel. */
static constexpr uint RTS_INFO_LINES = 4;
/** Lines of text in the information panel of a building with a stock. */
static constexpr uint RTS_INFO_LINES_STOCK = 6;
/** Ticks between two updates of the numbers in the windows. */
static constexpr uint RTS_WINDOW_REFRESH_TICKS = 8;

/** What a military building is good for, in the order of #RtsBuildingType. */
static constexpr StringID _rts_building_infos[] = {
	STR_RTS_BUILDING_BARRACKS_INFO,
	STR_RTS_BUILDING_WORKSHOP_INFO,
	STR_RTS_BUILDING_DEPOT_INFO,
	STR_RTS_BUILDING_PILLBOX_INFO,
};
static_assert(std::size(_rts_building_infos) == to_underlying(RtsBuildingType::End));

/** Window of a town or a military building: its state, hiring, and the queue. */
struct RtsPlaceWindow : Window {
	uint refresh = 0; ///< Ticks since the last update.

	/**
	 * Create the window.
	 * @param desc Description of the window; its class tells whether it is a town or a building.
	 * @param window_number The town or the building.
	 */
	RtsPlaceWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->window_number = window_number;
		this->CreateNestedTree();
		this->UpdatePlanes();
		this->FinishInitNested(window_number);
	}

	/** @return Is this the window of a town? */
	bool IsTown() const { return this->window_class == WindowClass::RtsTown; }
	/** @return The town, or TownID::Invalid() for a building. */
	TownID GetTownID() const { return this->IsTown() ? static_cast<TownID>(this->window_number) : TownID::Invalid(); }
	/** @return The building, or RtsBuildingID::Invalid() for a town. */
	RtsBuildingID GetBuildingID() const { return this->IsTown() ? RtsBuildingID::Invalid() : static_cast<RtsBuildingID>(this->window_number); }
	/** @return The building, or \c nullptr for a town. */
	const RtsBuilding *GetBuilding() const { return RtsBuilding::GetIfValid(this->GetBuildingID()); }

	/** @return Is this a building that uses cargo? */
	bool HasStock() const
	{
		const RtsBuilding *b = this->GetBuilding();
		return b != nullptr && RtsUsesStock(b->type);
	}

	/** @return The owner of the place. */
	Owner GetOwner() const
	{
		if (this->IsTown()) return RtsGetTownOwner(this->GetTownID());
		const RtsBuilding *b = this->GetBuilding();
		return b == nullptr ? OWNER_NONE : b->GetOwner();
	}

	/** @return Does the place belong to the local player? */
	bool IsOwn() const { return Company::IsValidID(_local_company) && this->GetOwner() == _local_company; }

	/** @return The hiring of the place, or \c nullptr. */
	const RtsProduction *GetProduction() const
	{
		if (this->IsTown()) return RtsGetTown(this->GetTownID());
		return this->GetBuilding();
	}

	/** @return The tile to look at. */
	TileIndex GetTile() const
	{
		if (this->IsTown()) return Town::Get(this->GetTownID())->xy;
		const RtsBuilding *b = this->GetBuilding();
		return b == nullptr ? INVALID_TILE : b->tile;
	}

	/** @return The units the local player can hire here. */
	std::span<const RtsHire> GetOptions() const
	{
		if (!this->IsOwn()) return {};
		if (this->IsTown()) return RtsGetTownHireOptions();
		const RtsBuilding *b = this->GetBuilding();
		return b == nullptr || !b->IsFinished() ? std::span<const RtsHire>{} : RtsGetHireOptions(b->type);
	}

	/** @return Does the local player still need a first town, and is this town small enough? */
	bool CanStartHere() const
	{
		return Company::IsValidID(_local_company) && !RtsHasTown(_local_company) && Town::Get(this->GetTownID())->cache.population <= RtsGetFirstTownLimit();
	}

	/**
	 * Show the parts of the window that are of use now.
	 * @return \c true if the size of the window changes.
	 */
	bool UpdatePlanes()
	{
		bool changed = false;
		auto show = [&](WidgetID widget, bool visible) {
			changed |= this->GetWidget<NWidgetStacked>(widget)->SetDisplayedPlane(visible ? 0 : SZSP_NONE);
		};
		const size_t options = this->GetOptions().size();
		for (uint i = 0; i < RTS_HIRE_BUTTONS; i++) show(WID_RP_HIRE_SEL + i, i < options);
		show(WID_RP_QUEUE_SEL, options > 0);
		const RtsTown *t = RtsGetTown(this->GetTownID());
		show(WID_RP_CLAIM_SEL, t != nullptr && t->IsNeutral() && this->CanStartHere());
		const RtsBuilding *b = this->GetBuilding();
		show(WID_RP_LEAVE_SEL, b != nullptr && b->type == RtsBuildingType::Pillbox && this->IsOwn() && RtsGetGarrison(b) != nullptr);
		return changed;
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_RP_CAPTION) {
			if (this->IsTown()) return GetString(STR_RTS_PLACE_TOWN_CAPTION, this->GetTownID());
			const RtsBuilding *b = this->GetBuilding();
			return GetString(STR_RTS_PLACE_BUILDING_CAPTION, b == nullptr ? STR_EMPTY : b->GetInfo().string);
		}
		if (IsInsideBS(widget, WID_RP_HIRE, RTS_HIRE_BUTTONS)) {
			const auto options = this->GetOptions();
			const uint i = widget - WID_RP_HIRE;
			if (i >= options.size()) return {};
			const RtsProduction *p = this->GetProduction();
			const RtsOrder order = p == nullptr ? RtsOrder{ options[i] } : p->MakeOrder(options[i]);
			const RtsHireInfo &hi = RtsGetHireInfo(order.hire);
			return GetString(STR_RTS_HIRE_BUTTON, hi.string, order.GetCost(), RoundDivSU(order.GetTicks(), 37), hi.cost * RTS_UPKEEP_PERCENT / 100);
		}
		return this->Window::GetWidgetString(widget, stringid);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RP_INFO:
				size.height = (this->HasStock() ? RTS_INFO_LINES_STOCK : RTS_INFO_LINES) * GetCharacterHeight(FontSize::Normal) + padding.height + WidgetDimensions::scaled.framerect.Vertical();
				for (StringID str : _rts_building_infos) size.width = std::max(size.width, GetStringBoundingBox(str).width + WidgetDimensions::scaled.framerect.Horizontal() + padding.width);
				break;

			case WID_RP_QUEUE:
				resize.height = 0;
				size.height = RtsProduction::MAX_QUEUE * GetCharacterHeight(FontSize::Normal) + padding.height + WidgetDimensions::scaled.framerect.Vertical();
				break;

			default:
				if (IsInsideBS(widget, WID_RP_HIRE, RTS_HIRE_BUTTONS)) {
					/* The same width everywhere, so the window does not jump. */
					for (uint i = 0; i < to_underlying(RtsHire::End); i++) {
						const RtsHireInfo &hi = RtsGetHireInfo(static_cast<RtsHire>(i));
						Dimension d = GetStringBoundingBox(GetString(STR_RTS_HIRE_BUTTON, hi.string, hi.cost, RoundDivSU(hi.ticks, 37), hi.cost * RTS_UPKEEP_PERCENT / 100));
						d.width += padding.width;
						d.height += padding.height;
						size = maxdim(size, d);
					}
				}
				break;
		}
	}

	/**
	 * Draw the state of a town.
	 * @param tr Where to draw.
	 */
	void DrawTownInfo(Rect tr) const
	{
		const RtsTown *t = RtsGetTown(this->GetTownID());
		const int line = GetCharacterHeight(FontSize::Normal);
		if (t == nullptr || t->IsNeutral()) {
			DrawString(tr, STR_RTS_PLACE_NEUTRAL);
			tr.top += line;
			uint militia = 0;
			for (const Squad *sq : Squad::Iterate()) {
				if (sq->owner == RTS_MILITIA_OWNER && sq->town == this->GetTownID()) militia += static_cast<uint>(sq->soldiers.size());
			}
			DrawString(tr, GetString(STR_RTS_PLACE_MILITIA, militia));
			if (Company::IsValidID(_local_company) && !RtsHasTown(_local_company) && !this->CanStartHere()) {
				tr.top += line;
				DrawString(tr, GetString(STR_RTS_PLACE_TOO_BIG, RtsGetFirstTownLimit()));
			}
		} else {
			DrawString(tr, GetString(STR_RTS_PLACE_OWNER, t->owner));
			tr.top += line;
			DrawString(tr, GetString(STR_RTS_PLACE_INCOME, RtsGetTownIncome(*t)));
			if (this->IsOwn()) {
				tr.top += line;
				DrawString(tr, GetString(STR_RTS_PLACE_UPKEEP, RtsGetIncome(t->owner), RtsGetArmyUpkeep(t->owner)));
			}
		}
		tr.top += line;
		if (t != nullptr && t->progress_capture > 0 && Company::IsValidID(t->captor)) {
			DrawString(tr, GetString(STR_RTS_PLACE_CAPTURE, t->captor, t->progress_capture * 100 / RTS_CAPTURE_WORK));
		}
	}

	/**
	 * Draw the state of a building.
	 * @param tr Where to draw.
	 */
	void DrawBuildingInfo(Rect tr) const
	{
		const RtsBuilding *b = this->GetBuilding();
		if (b == nullptr) return;
		const RtsBuildingInfo &bi = b->GetInfo();
		const int line = GetCharacterHeight(FontSize::Normal);
		const Owner owner = b->GetOwner();
		if (Company::IsValidID(owner)) DrawString(tr, GetString(STR_RTS_PLACE_OWNER, owner));
		tr.top += line;
		if (b->IsFinished()) {
			DrawString(tr, GetString(STR_RTS_PLACE_CONDITION, CeilDiv(b->hp * 100, bi.hp)));
		} else {
			DrawString(tr, GetString(STR_RTS_PLACE_CONSTRUCTION, b->work * 100 / bi.work));
		}
		tr.top += line;
		DrawString(tr, _rts_building_infos[to_underlying(b->type)], TextColour::Black);
		tr.top += line;
		const Squad *garrison = b->type == RtsBuildingType::Pillbox && this->IsOwn() ? RtsGetGarrison(b) : nullptr;
		if (garrison != nullptr) DrawString(tr, GetString(STR_RTS_PLACE_GARRISON, garrison->soldiers.size()));
		if (Town::IsValidID(b->town)) DrawString(tr, GetString(STR_RTS_PLACE_TOWN, b->town));
		if (!RtsUsesStock(b->type)) return;
		const bool barracks = b->type == RtsBuildingType::Barracks;
		const StringID strings[] = { barracks ? STR_RTS_PLACE_STOCK_PASSENGERS : STR_RTS_PLACE_STOCK_STEEL, barracks ? STR_RTS_PLACE_STOCK_GOODS : STR_RTS_PLACE_STOCK_OIL };
		for (size_t i = 0; i < std::size(strings); i++) {
			tr.top += line;
			DrawString(tr, GetString(strings[i], b->stock[i], RTS_STOCK_MAX[i]));
		}
	}

	/**
	 * Draw the units in training, the first one with its progress.
	 * @param r Where to draw.
	 */
	void DrawQueue(const Rect &r) const
	{
		const RtsProduction *p = this->GetProduction();
		Rect tr = r.Shrink(WidgetDimensions::scaled.framerect);
		if (p == nullptr || p->queue.empty()) {
			DrawString(tr, STR_RTS_PLACE_QUEUE_EMPTY);
			return;
		}
		const int line = GetCharacterHeight(FontSize::Normal);
		for (size_t i = 0; i < p->queue.size(); i++) {
			const RtsHireInfo &hi = RtsGetHireInfo(p->queue[i].hire);
			const uint ticks = p->queue[i].GetTicks();
			if (i == 0) {
				const int width = tr.Width() * p->progress / ticks;
				if (width > 0) GfxFillRect(tr.left, tr.top, tr.left + width - 1, tr.top + line - 1, GetColourGradient(Colours::Green, Shade::Lighter));
				DrawString(tr, GetString(STR_RTS_PLACE_QUEUE_FIRST, hi.string, p->progress * 100 / ticks));
			} else {
				DrawString(tr, GetString(STR_RTS_PLACE_QUEUE_LINE, hi.string));
			}
			tr.top += line;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget == WID_RP_INFO) {
			const Rect tr = r.Shrink(WidgetDimensions::scaled.framerect);
			if (this->IsTown()) {
				this->DrawTownInfo(tr);
			} else {
				this->DrawBuildingInfo(tr);
			}
		}
		if (widget == WID_RP_QUEUE) this->DrawQueue(r);
	}

	void OnPaint() override
	{
		const auto options = this->GetOptions();
		const RtsProduction *p = this->GetProduction();
		for (uint i = 0; i < options.size() && i < RTS_HIRE_BUTTONS; i++) {
			const bool full = p == nullptr || p->queue.size() >= RtsProduction::MAX_QUEUE;
			this->SetWidgetDisabledState(WID_RP_HIRE + i, full || GetAvailableMoney(_local_company) < p->MakeOrder(options[i]).GetCost());
		}
		this->DrawWidgets();
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_RP_LOCATION:
				if (this->GetTile() != INVALID_TILE) ScrollMainWindowToTile(this->GetTile());
				break;

			case WID_RP_QUEUE: {
				const int row = this->GetRowFromWidget(pt.y, WID_RP_QUEUE, WidgetDimensions::scaled.framerect.top, GetCharacterHeight(FontSize::Normal));
				const RtsProduction *p = this->GetProduction();
				if (p == nullptr || row < 0 || static_cast<size_t>(row) >= p->queue.size()) break;
				Command<Commands::RtsCancelHire>::Post(STR_ERROR_RTS_CAN_T_CANCEL, this->GetBuildingID(), this->GetTownID(), static_cast<uint8_t>(row));
				break;
			}

			case WID_RP_RALLY:
				if (_ctrl_pressed) {
					Command<Commands::RtsSetRally>::Post(STR_ERROR_RTS_CAN_T_SET_RALLY, this->GetBuildingID(), this->GetTownID(), INVALID_TILE);
					break;
				}
				if (this->IsWidgetLowered(WID_RP_RALLY)) {
					ResetObjectToPlace();
					break;
				}
				SetObjectToPlaceWnd(SPR_CURSOR_SIGN, PAL_NONE, HT_RECT, this);
				this->LowerWidget(WID_RP_RALLY);
				this->SetWidgetDirty(WID_RP_RALLY);
				break;

			case WID_RP_CLAIM:
				Command<Commands::RtsClaimTown>::Post(STR_ERROR_RTS_CAN_T_CLAIM, this->GetTownID());
				break;

			case WID_RP_LEAVE: {
				const RtsBuilding *b = this->GetBuilding();
				const Squad *sq = b == nullptr ? nullptr : RtsGetGarrison(b);
				if (sq != nullptr) Command<Commands::RtsUnload>::Post(STR_ERROR_RTS_CAN_T_UNLOAD, sq->index);
				break;
			}

			default: {
				if (!IsInsideBS(widget, WID_RP_HIRE, RTS_HIRE_BUTTONS)) break;
				const auto options = this->GetOptions();
				const uint i = widget - WID_RP_HIRE;
				if (i < options.size()) Command<Commands::RtsHire>::Post(STR_ERROR_RTS_CAN_T_HIRE, this->GetBuildingID(), this->GetTownID(), options[i]);
				break;
			}
		}
	}

	void OnPlaceObject([[maybe_unused]] Point pt, TileIndex tile) override
	{
		Command<Commands::RtsSetRally>::Post(STR_ERROR_RTS_CAN_T_SET_RALLY, this->GetBuildingID(), this->GetTownID(), tile);
		ResetObjectToPlace();
	}

	void OnPlaceObjectAbort() override
	{
		this->RaiseWidget(WID_RP_RALLY);
		this->SetWidgetDirty(WID_RP_RALLY);
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		const RtsProduction *p = this->IsTown() || this->GetBuilding() != nullptr ? this->GetProduction() : nullptr;
		if (p != nullptr) RtsMarkRallyDirty(p->rally);
		this->Window::Close();
	}

	void OnGameTick() override
	{
		if (++this->refresh < RTS_WINDOW_REFRESH_TICKS) return;
		this->refresh = 0;
		if (this->UpdatePlanes()) this->ReInit();
		this->SetDirty();
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		if (this->UpdatePlanes()) this->ReInit();
		this->SetDirty();
	}
};

/**
 * One hire button, which can be hidden.
 * @param i Number of the button.
 */
#define RTS_HIRE_BUTTON(i) \
	NWidget(NWID_SELECTION, Colours::Invalid, WID_RP_HIRE_SEL + i), \
		NWidget(WWT_PUSHTXTBTN, Colours::Brown, WID_RP_HIRE + i), SetFill(1, 0), SetToolTip(STR_RTS_HIRE_TOOLTIP), \
	EndContainer()

/** Widgets of the window of a town or a military building. */
static constexpr std::initializer_list<NWidgetPart> _nested_rts_place_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Brown),
		NWidget(WWT_CAPTION, Colours::Brown, WID_RP_CAPTION),
		NWidget(WWT_PUSHIMGBTN, Colours::Brown, WID_RP_LOCATION), SetAspect(WidgetDimensions::ASPECT_LOCATION), SetSpriteTip(SPR_GOTO_LOCATION, STR_RTS_PLACE_LOCATION_TOOLTIP),
		NWidget(WWT_STICKYBOX, Colours::Brown),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Brown, WID_RP_INFO), SetMinimalSize(200, 40), SetFill(1, 0), SetToolTip(STR_RTS_PLACE_INFO_TOOLTIP), EndContainer(),
	RTS_HIRE_BUTTON(0),
	RTS_HIRE_BUTTON(1),
	RTS_HIRE_BUTTON(2),
	RTS_HIRE_BUTTON(3),
	NWidget(NWID_SELECTION, Colours::Invalid, WID_RP_QUEUE_SEL),
		NWidget(NWID_VERTICAL),
			NWidget(WWT_PANEL, Colours::Brown, WID_RP_QUEUE), SetFill(1, 0), SetToolTip(STR_RTS_PLACE_QUEUE_TOOLTIP), EndContainer(),
			NWidget(WWT_TEXTBTN, Colours::Brown, WID_RP_RALLY), SetFill(1, 0), SetStringTip(STR_RTS_PLACE_RALLY, STR_RTS_PLACE_RALLY_TOOLTIP),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_SELECTION, Colours::Invalid, WID_RP_CLAIM_SEL),
		NWidget(WWT_PUSHTXTBTN, Colours::Brown, WID_RP_CLAIM), SetFill(1, 0), SetStringTip(STR_RTS_PLACE_CLAIM, STR_RTS_PLACE_CLAIM_TOOLTIP),
	EndContainer(),
	NWidget(NWID_SELECTION, Colours::Invalid, WID_RP_LEAVE_SEL),
		NWidget(WWT_PUSHTXTBTN, Colours::Brown, WID_RP_LEAVE), SetFill(1, 0), SetStringTip(STR_RTS_PLACE_LEAVE, STR_RTS_PLACE_LEAVE_TOOLTIP),
	EndContainer(),
};

#undef RTS_HIRE_BUTTON

/** Window definition for a town. */
static WindowDesc _rts_town_desc(
	WindowPosition::Automatic, "rts_town", 0, 0,
	WindowClass::RtsTown, WindowClass::None,
	{},
	_nested_rts_place_widgets
);

/** Window definition for a military building. */
static WindowDesc _rts_building_desc(
	WindowPosition::Automatic, "rts_building", 0, 0,
	WindowClass::RtsBuilding, WindowClass::None,
	{},
	_nested_rts_place_widgets
);

/**
 * Open the window of a town in the war.
 * @param town The town.
 */
void ShowRtsTownWindow(TownID town)
{
	if (!Town::IsValidID(town)) return;
	AllocateWindowDescFront<RtsPlaceWindow>(_rts_town_desc, town);
	const RtsTown *t = RtsGetTown(town);
	if (t != nullptr) RtsMarkRallyDirty(t->rally);
}

/**
 * Open the window of a military building.
 * @param building The building.
 */
void ShowRtsBuildingWindow(RtsBuildingID building)
{
	const RtsBuilding *b = RtsBuilding::GetIfValid(building);
	if (b == nullptr) return;
	AllocateWindowDescFront<RtsPlaceWindow>(_rts_building_desc, building);
	RtsMarkRallyDirty(b->rally);
}

/**
 * The rally points of the own places whose windows are open.
 * @return The tiles.
 */
std::vector<TileIndex> RtsGetShownRallyPoints()
{
	std::vector<TileIndex> tiles;
	for (const Window *w : Window::Iterate()) {
		if (w->window_class != WindowClass::RtsTown && w->window_class != WindowClass::RtsBuilding) continue;
		const RtsPlaceWindow *pw = static_cast<const RtsPlaceWindow *>(w);
		if (!pw->IsOwn()) continue;
		const RtsProduction *p = pw->GetProduction();
		if (p != nullptr && p->rally != INVALID_TILE) tiles.push_back(p->rally);
	}
	return tiles;
}

/* ---------------------------------------------------------------------------------------------- */
/* Build menu                                                                                       */
/* ---------------------------------------------------------------------------------------------- */

/** The selected engineers of the local player. */
static std::vector<SquadID> _rts_engineers;

/** Other selected engineers who help at a building that was just ordered, as soon as it exists. */
static struct {
	TileIndex tile = INVALID_TILE; ///< Northern tile of the building.
	std::vector<SquadID> squads{}; ///< The engineers.
} _rts_helpers;

/** Window with the buildings that the selected engineers can build. */
struct RtsBuildMenuWindow : Window {
	RtsBuildingType type = RtsBuildingType::End; ///< The building the player places now.

	/**
	 * Create the window.
	 * @param desc Description of the window.
	 * @param window_number Always 0.
	 */
	RtsBuildMenuWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->InitNested(window_number);
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (IsInsideBS(widget, WID_RB_BUILDING, to_underlying(RtsBuildingType::End))) {
			const RtsBuildingInfo &bi = RtsGetBuildingInfo(static_cast<RtsBuildingType>(widget - WID_RB_BUILDING));
			return GetString(STR_RTS_BUILD_BUTTON, bi.string, bi.cost);
		}
		return this->Window::GetWidgetString(widget, stringid);
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (widget == WID_RB_DEMOLISH || widget == WID_RB_REPAIR) {
			HandlePlacePushButton(this, widget, widget == WID_RB_DEMOLISH ? ANIMCURSOR_DEMOLISH : SPR_CURSOR_CONVERT_ROAD, HT_RECT);
			return;
		}
		if (!IsInsideBS(widget, WID_RB_BUILDING, to_underlying(RtsBuildingType::End))) return;
		if (this->IsWidgetLowered(widget)) {
			ResetObjectToPlace();
			return;
		}
		const RtsBuildingType chosen = static_cast<RtsBuildingType>(widget - WID_RB_BUILDING);
		SetObjectToPlaceWnd(SPR_CURSOR_HQ, PAL_NONE, HT_RECT, this);
		const uint8_t size = RtsGetBuildingInfo(chosen).size;
		SetTileSelectSize(size, size);
		this->type = chosen;
		this->LowerWidget(widget);
		this->SetDirty();
	}

	void OnPlaceObject([[maybe_unused]] Point pt, TileIndex tile) override
	{
		if (_rts_engineers.empty()) return;
		if (this->IsWidgetLowered(WID_RB_DEMOLISH) || this->IsWidgetLowered(WID_RB_REPAIR)) {
			/* Bridges are above the ground: look for one below the mouse first. */
			const Window *w = FindWindowFromPt(_cursor.pos.x, _cursor.pos.y);
			if (w != nullptr && w->viewport != nullptr) {
				const TileIndex way = RtsFindWayAt(*w->viewport, _cursor.pos.x, _cursor.pos.y);
				if (way != INVALID_TILE) tile = way;
			}
			const bool demolish = this->IsWidgetLowered(WID_RB_DEMOLISH);
			bool ok = false;
			for (SquadID id : _rts_engineers) {
				ok = demolish ? Command<Commands::RtsDemolish>::Post(STR_ERROR_RTS_CAN_T_BLOW_UP, id, tile) : Command<Commands::RtsRepairWay>::Post(STR_ERROR_RTS_CAN_T_REPAIR, id, tile);
				if (!ok) break;
			}
			if (ok) ResetObjectToPlace();
			return;
		}
		if (this->type >= RtsBuildingType::End) return;
		if (!Command<Commands::RtsBuild>::Post(STR_ERROR_RTS_CAN_T_BUILD, tile, this->type, _rts_engineers.front())) return;
		if (_rts_engineers.size() > 1) {
			_rts_helpers.tile = tile;
			_rts_helpers.squads.assign(_rts_engineers.begin() + 1, _rts_engineers.end());
		}
		ResetObjectToPlace();
	}

	void OnPlaceObjectAbort() override
	{
		this->type = RtsBuildingType::End;
		this->RaiseButtons();
		this->SetDirty();
	}
};

/** Widgets of the build menu. */
static constexpr std::initializer_list<NWidgetPart> _nested_rts_build_menu_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen), SetStringTip(STR_RTS_BUILD_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::DarkGreen),
	EndContainer(),
	NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RB_BUILDING + to_underlying(RtsBuildingType::Barracks)), SetFill(1, 0), SetToolTip(STR_RTS_BUILD_BARRACKS_TOOLTIP),
	NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RB_BUILDING + to_underlying(RtsBuildingType::Workshop)), SetFill(1, 0), SetToolTip(STR_RTS_BUILD_WORKSHOP_TOOLTIP),
	NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RB_BUILDING + to_underlying(RtsBuildingType::Depot)), SetFill(1, 0), SetToolTip(STR_RTS_BUILD_DEPOT_TOOLTIP),
	NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RB_BUILDING + to_underlying(RtsBuildingType::Pillbox)), SetFill(1, 0), SetToolTip(STR_RTS_BUILD_PILLBOX_TOOLTIP),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RB_DEMOLISH), SetFill(1, 0), SetStringTip(STR_RTS_BUILD_DEMOLISH, STR_RTS_BUILD_DEMOLISH_TOOLTIP),
		NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RB_REPAIR), SetFill(1, 0), SetStringTip(STR_RTS_BUILD_REPAIR, STR_RTS_BUILD_REPAIR_TOOLTIP),
	EndContainer(),
};

/** Window definition for the build menu. */
static WindowDesc _rts_build_menu_desc(
	WindowPosition::Automatic, "rts_build_menu", 0, 0,
	WindowClass::RtsBuildMenu, WindowClass::None,
	{},
	_nested_rts_build_menu_widgets
);

/** Forget everything about the build menu when another game starts. */
void RtsClearBuildMenu()
{
	_rts_engineers.clear();
	_rts_helpers = {};
}

/**
 * Open the build menu when the player selects engineers, and close it when he selects something else.
 * Called all the time.
 * @param selection The selected squads.
 */
void RtsUpdateBuildMenu(std::span<const SquadID> selection)
{
	std::vector<SquadID> engineers;
	for (SquadID id : selection) {
		const Squad *sq = Squad::GetIfValid(id);
		if (sq != nullptr && sq->owner == _local_company && sq->IsEngineers() && !sq->IsInside()) engineers.push_back(id);
	}
	if (engineers.empty() != _rts_engineers.empty()) {
		if (engineers.empty()) {
			CloseWindowById(WindowClass::RtsBuildMenu, 0);
		} else {
			AllocateWindowDescFront<RtsBuildMenuWindow>(_rts_build_menu_desc, 0);
		}
	}
	_rts_engineers = std::move(engineers);

	/* The building that was ordered exists now: the other engineers help. */
	if (_rts_helpers.tile != INVALID_TILE) {
		const RtsBuilding *b = RtsGetBuildingAt(_rts_helpers.tile);
		if (b != nullptr && b->tile == _rts_helpers.tile && b->GetOwner() == _local_company) {
			for (SquadID id : _rts_helpers.squads) {
				if (Squad::IsValidID(id)) Command<Commands::RtsWork>::Post(id, b->index);
			}
			_rts_helpers = {};
		}
	}
}
