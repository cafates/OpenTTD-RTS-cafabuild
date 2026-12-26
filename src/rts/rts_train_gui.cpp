/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_train_gui.cpp OpenTTD RTS: the window in which the player assembles an armoured train.
 *
 * It belongs to a rail depot and opens with a button in the window of the depot. The cars are only a list here;
 * nothing happens in the game until the player buys the train with #CmdRtsBuyTrain.
 */

#include "../stdafx.h"
#include "../command_func.h"
#include "../company_func.h"
#include "../gfx_func.h"
#include "../sound_func.h"
#include "../strings_func.h"
#include "../tile_map.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"
#include "../widgets/rts_widget.h"
#include "rts_building.h"
#include "rts_cmd.h"
#include "rts_gui.h"
#include "rts_sprites.h"
#include "rts_train.h"
#include "rts_vehicle.h"

#include "table/strings.h"

#include "../safeguards.h"

/** Size of the picture of a car, in pixels at normal size. */
static constexpr int RTS_CAR_PICTURE_WIDTH = 30;
static constexpr int RTS_CAR_PICTURE_HEIGHT = 34; ///< The same, with room for a raised gun.
static constexpr int RTS_CAR_PICTURE_GROUND = 26; ///< Where the ground is in the picture, from its top.
/** Number of cars that fit on one tile. */
static constexpr uint RTS_CARS_PER_TILE = 2;

/** The cars the player chose last, without the locomotive. The next train starts with the same. */
static std::vector<RtsUnitType> _rts_chosen_cars = { RtsUnitType::TrainGun, RtsUnitType::TrainMg, RtsUnitType::TrainTroops };

/** Window to assemble an armoured train. */
struct RtsTrainWindow : Window {
	/**
	 * Create the window.
	 * @param desc Description of the window.
	 * @param depot The depot that builds the train.
	 */
	RtsTrainWindow(WindowDesc &desc, TileIndex depot) : Window(desc)
	{
		this->InitNested(depot);
		this->owner = GetTileOwner(depot);
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (IsInsideMM(widget, WID_RT_ADD, WID_RT_ADD_END)) {
			const RtsCarInfo &ci = RtsGetCarInfo(CarOfButton(widget));
			return GetString(STR_RTS_TRAIN_ADD, ci.name, ci.price);
		}
		if (widget == WID_RT_BUY) return GetString(STR_RTS_TRAIN_BUY, RtsGetCarsPrice(RtsPackCars(_rts_chosen_cars)));
		return this->Window::GetWidgetString(widget, stringid);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		if (widget == WID_RT_PREVIEW) {
			size.width = std::max<uint>(size.width, ScaleSpriteTrad(RTS_CAR_PICTURE_WIDTH * (RTS_MAX_TRAIN_CARS + 1)) + WidgetDimensions::scaled.framerect.Horizontal());
			size.height = std::max<uint>(size.height, ScaleSpriteTrad(RTS_CAR_PICTURE_HEIGHT) + WidgetDimensions::scaled.framerect.Vertical());
		} else if (widget == WID_RT_INFO) {
			size.height = std::max<uint>(size.height, 4 * GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.framerect.Vertical());
		} else if (widget == WID_RT_BUY) {
			/* The price changes, the size of the window does not. */
			const std::vector<RtsUnitType> dearest(RTS_MAX_TRAIN_CARS, RtsUnitType::TrainGun);
			size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_RTS_TRAIN_BUY, RtsGetCarsPrice(RtsPackCars(dearest)))).width + padding.width);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget == WID_RT_PREVIEW) {
			const PaletteID pal = RtsGetOwnerPalette(this->owner);
			const std::vector<RtsUnitType> train = RtsArrangeTrain(_rts_chosen_cars);
			const Rect cars = r.Shrink(WidgetDimensions::scaled.framerect);
			const int y = cars.top + ScaleSpriteTrad(RTS_CAR_PICTURE_GROUND);
			for (size_t i = 0; i < train.size(); i++) {
				const int x = cars.left + ScaleSpriteTrad(RTS_CAR_PICTURE_WIDTH * static_cast<int>(i) + RTS_CAR_PICTURE_WIDTH / 2);
				DrawSprite(SPR_RTS_HULL + RtsVehicleSprite(train[i], Direction::W), pal, x, y);
			}
			/* The turrets on top of all: the guns reach over the next car. */
			for (size_t i = 0; i < train.size(); i++) {
				if (RtsGetVehicleInfo(train[i]).weapon == RtsWeapon::End) continue;
				const int x = cars.left + ScaleSpriteTrad(RTS_CAR_PICTURE_WIDTH * static_cast<int>(i) + RTS_CAR_PICTURE_WIDTH / 2);
				DrawSprite(SPR_RTS_TURRET + RtsVehicleSprite(train[i], Direction::W), pal, x, y);
			}
			return;
		}
		if (widget != WID_RT_INFO) return;

		const uint32_t cars = RtsPackCars(_rts_chosen_cars);
		Rect text = r.Shrink(WidgetDimensions::scaled.framerect);
		auto line = [&text](std::string_view str) {
			DrawString(text, str);
			text.top += GetCharacterHeight(FontSize::Normal);
		};
		line(GetString(STR_RTS_TRAIN_CARS, _rts_chosen_cars.size(), RTS_MAX_TRAIN_CARS));
		line(GetString(STR_RTS_TRAIN_HP, RtsGetCarsHp(cars)));
		line(GetString(STR_RTS_TRAIN_UPKEEP, RtsGetCarsPrice(cars) * RTS_UPKEEP_PERCENT / 100));
		line(GetString(STR_RTS_TRAIN_LENGTH, CeilDiv(static_cast<uint>(_rts_chosen_cars.size()) + 1, RTS_CARS_PER_TILE)));
	}

	void OnPaint() override
	{
		const bool own = this->owner == _local_company;
		for (WidgetID widget = WID_RT_ADD; widget < WID_RT_ADD_END; widget++) {
			this->SetWidgetDisabledState(widget, !own || _rts_chosen_cars.size() >= RTS_MAX_TRAIN_CARS);
		}
		this->SetWidgetDisabledState(WID_RT_BUY, !own || _rts_chosen_cars.empty());
		this->DrawWidgets();
	}

	void OnClick(Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (widget == WID_RT_BUY) {
			if (Command<Commands::RtsBuyTrain>::Post(STR_ERROR_RTS_CAN_T_BUY_TRAIN, TileIndex(this->window_number), RtsPackCars(_rts_chosen_cars)) && !_ctrl_pressed) this->Close();
			return;
		}
		if (widget == WID_RT_PREVIEW) {
			const Rect cars = this->GetWidget<NWidgetBase>(widget)->GetCurrentRect().Shrink(WidgetDimensions::scaled.framerect);
			if (pt.x < cars.left) return;
			size_t place = static_cast<size_t>((pt.x - cars.left) / ScaleSpriteTrad(RTS_CAR_PICTURE_WIDTH));
			const std::vector<RtsUnitType> train = RtsArrangeTrain(_rts_chosen_cars);
			if (place >= train.size() || train[place] == RtsUnitType::Train) return;
			if (place > static_cast<size_t>(std::ranges::find(train, RtsUnitType::Train) - train.begin())) place--;
			_rts_chosen_cars.erase(_rts_chosen_cars.begin() + place);
		} else if (IsInsideMM(widget, WID_RT_ADD, WID_RT_ADD_END)) {
			if (_rts_chosen_cars.size() >= RTS_MAX_TRAIN_CARS) return;
			_rts_chosen_cars.push_back(CarOfButton(widget));
		} else {
			return;
		}
		SndClickBeep();
		InvalidateWindowClassesData(WindowClass::RtsTrain); // All windows show the same train.
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		this->SetDirty();
	}

private:
	/**
	 * Which car does a button add?
	 * @param widget The button.
	 * @return The kind of car.
	 */
	static RtsUnitType CarOfButton(WidgetID widget)
	{
		return static_cast<RtsUnitType>(to_underlying(RtsUnitType::TrainGun) + widget - WID_RT_ADD);
	}
};

/** Widgets of the window. */
static constexpr std::initializer_list<NWidgetPart> _nested_rts_train_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey), SetStringTip(STR_RTS_TRAIN_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey, WID_RT_PREVIEW), SetFill(1, 0), SetToolTip(STR_RTS_TRAIN_PREVIEW_TOOLTIP), EndContainer(),
	NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RT_ADD), SetFill(1, 0), SetToolTip(STR_RTS_TRAIN_GUN_TOOLTIP),
	NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RT_ADD + 1), SetFill(1, 0), SetToolTip(STR_RTS_TRAIN_MG_TOOLTIP),
	NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RT_ADD + 2), SetFill(1, 0), SetToolTip(STR_RTS_TRAIN_TROOPS_TOOLTIP),
	NWidget(WWT_PANEL, Colours::Grey, WID_RT_INFO), SetFill(1, 0), EndContainer(),
	NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RT_BUY), SetFill(1, 0), SetToolTip(STR_RTS_TRAIN_BUY_TOOLTIP),
};

/** Window definition. */
static WindowDesc _rts_train_desc(
	WindowPosition::Automatic, "rts_train", 0, 0,
	WindowClass::RtsTrain, WindowClass::None,
	{},
	_nested_rts_train_widgets
);

/**
 * Open the window to assemble an armoured train.
 * @param depot The rail depot that builds it.
 */
void ShowRtsTrainWindow(TileIndex depot)
{
	AllocateWindowDescFront<RtsTrainWindow>(_rts_train_desc, depot);
}
