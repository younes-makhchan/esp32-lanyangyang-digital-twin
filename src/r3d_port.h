#pragma once

/*
 * What the renderer and the character core need from the platform. On the board (Arduino) big
 * buffers go to PSRAM and logs to Serial; on the PC (tools/preview) plain malloc and printf.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#ifdef ARDUINO
#include <Arduino.h>
#include <esp_heap_caps.h>
#define R3D_ALLOC(bytes) heap_caps_malloc((bytes), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define R3D_LOG(...)     Serial.printf(__VA_ARGS__)
#else
#include <stdio.h>
#define R3D_ALLOC(bytes) malloc(bytes)
#define R3D_LOG(...)     printf(__VA_ARGS__)
#endif

#ifndef PI
#define PI 3.14159265358979f
#endif
#ifndef TWO_PI
#define TWO_PI 6.28318530717959f
#endif
#ifndef HALF_PI
#define HALF_PI 1.5707963267949f
#endif
#ifndef DEG_TO_RAD
#define DEG_TO_RAD 0.0174532925199f
#endif
