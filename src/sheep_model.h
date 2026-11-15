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

/** The camera: facing him, turned by user_yaw (drag) with a slow sway over time t. */
void sheep_model_camera(float user_yaw, float t, r3d_camera_t *cam);

/** For the stats line. */
int sheep_model_tris(void);

#ifdef __cplusplus
}
#endif
