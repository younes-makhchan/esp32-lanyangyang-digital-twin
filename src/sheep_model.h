#pragma once

/*
 * The 懒羊羊 model in the renderer: builds the scene from the converted model (src/model_data.*),
 * adds the parts the model lacks (brows, snot bubble, tears, sweat, drool), and each frame turns the
 * character's pose (src/character) into bone poses and face pictures. No platform code: used by
 * the device (src/sheep.cpp) and the PC preview (tools/preview).
 */
#include <stdbool.h>
#include "render3d.h"
#include "character/pose.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Allocates the renderer and builds the model. false = out of memory. */
bool sheep_model_build(int screen_w, int screen_h);

/** Pose the bones and pick the face for this frame. */
void sheep_model_apply(const ch_pose_t *p);

/** His size on screen: SHEEP_SIZE x the 200 px he was first made for, centred on the screen. */
#define SHEEP_SIZE 0.85f

/** The camera: facing him, turned by user_yaw (drag) with a slow sway over time t. */
void sheep_model_camera(float user_yaw, float t, r3d_camera_t *cam);

/* Face pictures: FACE_EYE_* / FACE_BROW_* / FACE_MOUTH_* in character/pose.h. The character core picks
   them (character/expr.c) and passes them in the pose (CH_EYE_PIC, CH_BROW_PIC, CH_MOUTH_PIC). */

/** Shows these pictures whatever the pose says (tests); -1 = automatic again. */
/** Where his palms are now (left x y z, right x y z), model space, as of the last frame drawn. */
void sheep_model_hands(float out[6]);
/** Tests: his mouth (x y z) and the cake's bottom centre (x y z) now. */
void sheep_model_debug_points(float out[6]);
/** Tests: where the palms should hold the plate (left xyz, right xyz) and how much (0..1). */
void sheep_model_rim(float out[7]);

void sheep_model_force_face(int eye, int brow, int mouth);

/** For the stats line. */
int sheep_model_tris(void);

#ifdef __cplusplus
}
#endif
