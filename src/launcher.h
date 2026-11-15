#pragma once

#include "lvgl.h"

/**
 * Home screen with app icons (brightness, 懒羊羊) and the battery, plus the screen-off logic:
 * the home screen left untouched for a while turns the backlight off; a touch or the button wakes it.
 *
 * Adding an app = one line in `s_apps[]` in launcher.cpp.
 * Call with the LVGL lock held.
 */
void launcher_init(void);

/** @brief Wake from screen-off (physical button): back to the home screen. Call with the LVGL lock held. */
void launcher_wake(void);

/** @brief true while the screen is off. */
bool launcher_sleeping(void);
