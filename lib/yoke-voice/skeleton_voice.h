#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct {
 bool initialized,ready,busy,auto_enabled,volume_confirmed;
 uint8_t volume;
 uint32_t pcm_bytes,sent_bytes,requests,completed,failed,rx_frames,bad_frames,plays;
 char phase[16],error[64],firmware[48],source[16];
} sk_voice_state_t;
esp_err_t sk_voice_init(void);
void sk_voice_get(sk_voice_state_t *out);
esp_err_t sk_voice_play(void);
void sk_voice_stop(void);
void sk_voice_trigger(bool active,bool off);
esp_err_t sk_voice_config(bool automatic,uint8_t volume);
/* Takes ownership only on success; validated WAV lives in RAM until reboot. */
esp_err_t sk_voice_upload(uint8_t *wav,size_t size);

esp_err_t sk_voice_demo(void);

/* Persist volume in NVS, then apply it without changing automatic playback. */
esp_err_t sk_voice_volume(uint8_t volume);
