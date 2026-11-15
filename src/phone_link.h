#pragma once
#include <IPAddress.h>

/**
 * The phone as the sheep's ears, brain and voice (app in sheep-app/).
 *
 * The RootMaker joins the phone's hotspot (WIFI_SSID / WIFI_PASSWORD in include/secrets.h)
 * and opens TCP to the phone, port 8080: the phone is the hotspot's gateway, or PHONE_HOST in
 * secrets.h. It reconnects by itself. One JSON object per line:
 *
 *   phone -> sheep: {"s":"idle|listen|think|talk|sleep|happy"}  state
 *                   {"mood":"neutral|happy|sleepy|surprised"}    face on top of the state
 *                   {"nod":1}                                     the child's words are coming in
 *                   {"word":1[,"loud":0..1]}                      the voice starts a word
 *                   {"emo":"calm|happy|excited|angry|scared|sad|shy|smug|sleepy","i":0..1}   how he feels
 *                   {"act":"yawn|wave|stomp|hide|laugh|..."}      play a scene (see sheep.h)
 *                   {"react":"drool|scared|giggle|worried|question|surprise|love|disgust"}  while listening
 *                   {"v":"a|o|e|i|u|-","sz":0..1}                 mouth shape of the sound being spoken
 *                   {"loud":0..1}                                 the voice's loudness now
 *                   {"ask":"jump|cheer|eat|..."}                  asked to do it (lazy: may sigh first; eat = fed)
 *                   {"clock":13.5}                                local time in hours (daily rhythm), on connect
 *                   {"mic":1|0}                                   start / stop the sheep's own microphone
 *                   {"hush":epoch}                                stop the sheep's speaker (src/voice.h)
 *                   {"vol":1..100}                                speaker volume
 *   sheep -> phone: {"hello":1} on connect
 *                   {"tap":1[,"woke":1]}                          tapped (woke = he was asleep, now grumpy)
 *                   {"ping":1,"st":"idle","d":[sleepy,hungry,bored,fear,joy]}   every 5 s and when the state changes
 *                   {"ev":"asleep|woke|woke_grumpy|woke_hungry|bored|hungry|hello|food"}   things he did by himself
 *
 * The sheep screen is updated under the LVGL lock (rootmaker_display_lock).
 */

/** @brief Join the hotspot and start the link task (core 0). Call once from setup(). */
void phone_link_start(void);

/** @brief The phone's address (the hotspot's gateway, or PHONE_HOST). */
IPAddress phone_link_ip(void);

/** @brief true while the phone app is connected. */
bool phone_link_connected(void);

/** @brief Tell the phone the sheep was tapped (@p woke: the tap woke him). false when no phone is connected. */
bool phone_link_send_tap(bool woke);
