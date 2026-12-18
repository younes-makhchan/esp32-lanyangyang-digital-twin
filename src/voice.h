#pragma once
#include <stdint.h>

/**
 * The sheep's own ears and mouth: the Yoke Voice module (CI1302 chip: microphone + speaker) on
 * UART1, TX GPIO37 / RX GPIO36, 921600 baud. Driver: Ryzobee's precompiled protocol library
 * (lib/ci1302, copied from github.com/Ryzobee/ryzobee-idf-components components/yoke_voice).
 *
 * Audio goes to and from the phone app over a second TCP connection, port 17381 (the JSON link on
 * 17380 stays free for control, so "be quiet" never waits behind audio). Frames on 17381:
 *   [type 1 byte][length 2 bytes, little-endian][payload]
 *
 *   sheep -> phone  'H' [ready]       hello; ready = 1 when the voice chip answered
 *                   'O' opus          one microphone packet: raw Opus, 16 kHz mono, 40 ms
 *                   'E'               the recording ended
 *                   'W'               the chip heard its wake word
 *                   'T' [epoch u16]   the reply's first sound is playing
 *                   'M' [id u16]      the speaker reached this mark (a feeling, a scene)
 *                   'D' [epoch u16]   the reply has been said to the end
 *   phone -> sheep  'B' [epoch u16]   a new reply begins
 *                   'P' pcm           16 kHz, 16-bit, mono, little-endian
 *                   'M' [id u16]      mark this place in the audio
 *                   'F'               no more audio for this reply
 *
 * Control comes on the JSON link (src/phone_link.cpp): {"mic":1|0}, {"hush":epoch}, {"vol":1..100}.
 * While he talks he moves his mouth with the loudness of what the speaker is playing.
 */

/** @brief Start the voice chip and the audio link (call after phone_link_start). */
void voice_start(void);

/** @brief The voice chip answered at boot. */
bool voice_ready(void);

/** @brief Start (true) or stop (false) recording for the phone. Any task. */
void voice_mic(bool on);

/** @brief Drop every reply up to @p epoch: stop the speaker now. Any task. */
void voice_hush(uint16_t epoch);

/** @brief Speaker volume, 1..100 %. Any task. */
void voice_volume(int percent);

/** @brief The volume setting of the app: 1 (quiet) .. VOICE_LEVEL_MAX (loudest = the chip's maximum).
 *  Applied now (or when the chip is ready) and saved in flash for the next start. Any task. */
#define VOICE_LEVEL_MAX 6
void voice_level(int level);
/** @brief The saved setting, 1..VOICE_LEVEL_MAX (VOICE_LEVEL_MAX when nothing was saved). */
int voice_level_load(void);
