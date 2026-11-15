#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define CI_HEADER_SIZE 16
#define CI_MAX_PAYLOAD 2048
#define CI_PCM_RATE 16000
#define CI_WAV_MAX (512*1024)
typedef void (*ci_frame_cb)(uint16_t command,const uint8_t *data,size_t length,void *context);
typedef struct { uint8_t data[CI_HEADER_SIZE+CI_MAX_PAYLOAD]; size_t used; uint32_t bad_frames; } ci_parser_t;
size_t ci_pack(uint8_t *out,size_t capacity,uint16_t command,const uint8_t *data,size_t length);
void ci_feed(ci_parser_t *parser,const uint8_t *data,size_t length,ci_frame_cb cb,void *context);
bool ci_wav_pcm(const uint8_t *wav,size_t length,const uint8_t **pcm,size_t *pcm_length);
