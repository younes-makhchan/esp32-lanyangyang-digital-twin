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

/** Face pictures painted on the model (scripts/glb_to_model.py, same order). */
enum { FACE_EYE_OPEN, FACE_EYE_HALF, FACE_EYE_CLOSED, FACE_EYE_HAPPY, FACE_EYE_DOT, FACE_EYE_SQUEEZE, FACE_EYE_RING };
enum { FACE_BROW_NORMAL, FACE_BROW_ANGRY, FACE_BROW_WORRIED, FACE_BROW_UP, FACE_BROW_ONE };
enum { FACE_MOUTH_CLOSED, FACE_MOUTH_HALF, FACE_MOUTH_OPEN, FACE_MOUTH_O, FACE_MOUTH_SMILE, FACE_MOUTH_GRIN,
       FACE_MOUTH_TEETH, FACE_MOUTH_SCREAM, FACE_MOUTH_WAVY, FACE_MOUTH_FROWN, FACE_MOUTH_POUT, FACE_MOUTH_FLAT };

/** Shows these pictures whatever the pose says (tests); -1 = automatic again. */
void sheep_model_force_face(int eye, int brow, int mouth);

/** For the stats line. */
int sheep_model_tris(void);

#ifdef __cplusplus
}
#endif
