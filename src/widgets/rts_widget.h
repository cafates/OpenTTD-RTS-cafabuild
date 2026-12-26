/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_widget.h Types related to the windows of OpenTTD RTS. */

#ifndef WIDGETS_RTS_WIDGET_H
#define WIDGETS_RTS_WIDGET_H

/** Number of hire buttons in the window of a town or military building; no place offers more units. */
static constexpr uint RTS_HIRE_BUTTONS = 5;

/** Widgets of the #RtsPlaceWindow class: a town or a military building. */
enum RtsPlaceWidgets : WidgetID {
	WID_RP_CAPTION, ///< Caption of the window.
	WID_RP_LOCATION, ///< Centre the main view on the place.
	WID_RP_INFO, ///< Owner, condition, capture...
	WID_RP_HIRE_SEL, ///< First of the containers of the hire buttons, one per button.
	WID_RP_HIRE = WID_RP_HIRE_SEL + RTS_HIRE_BUTTONS, ///< First of the hire buttons.
	WID_RP_QUEUE_SEL = WID_RP_HIRE + RTS_HIRE_BUTTONS, ///< Container of the queue and the rally point button.
	WID_RP_QUEUE, ///< Units in training.
	WID_RP_RALLY, ///< Choose the rally point.
	WID_RP_CLAIM_SEL, ///< Container of the button to choose the first town.
	WID_RP_CLAIM, ///< Choose the first town.
	WID_RP_LEAVE_SEL, ///< Container of the button to leave the pillbox.
	WID_RP_LEAVE, ///< The squad gets out of the pillbox.
};

/** Widgets of the #RtsBuildMenuWindow class. */
enum RtsBuildMenuWidgets : WidgetID {
	WID_RB_DEMOLISH, ///< Blow up a road, track or bridge.
	WID_RB_REPAIR, ///< Repair a road, track or bridge.
	WID_RB_BUILDING, ///< First of the building buttons.
};

/** Widgets of the #RtsTrainWindow class. */
enum RtsTrainWidgets : WidgetID {
	WID_RT_PREVIEW, ///< The train; a click takes a car out.
	WID_RT_ADD, ///< First of the buttons that add a car: gun, machine guns, troops.
	WID_RT_ADD_END = WID_RT_ADD + 3, ///< One after the last of them.
	WID_RT_INFO, ///< Number of cars, strength, upkeep, length.
	WID_RT_BUY, ///< Buy the train.
};

#endif /* WIDGETS_RTS_WIDGET_H */
