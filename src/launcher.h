#pragma once

#include "lvgl.h"

/**
 * Home page at power-on: the sheep's face, a big 开始 button, brightness and the battery. Nothing
 * else runs until 开始 (or the physical button): then the sheep screen opens and main.cpp starts
 * the phone link and the voice chip. Call with the LVGL lock held (except launcher_take_start).
 */
void launcher_init(void);

/** The sheep is on screen (after 开始). */
bool launcher_on_sheep(void);

/** @brief 开始: open the sheep and ask main.cpp to start everything. Call with the LVGL lock held. */
void launcher_start(void);

/** @brief true once after 开始 was pressed (main.cpp then starts WiFi and voice). Any task. */
bool launcher_take_start(void);

/** @brief true while the home page is on screen. */
bool launcher_on_home(void);
