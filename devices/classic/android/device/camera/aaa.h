// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors

/*
 * BlackBerry Classic (Q20): the small 3A of camera.q20 (auto exposure, auto white balance, auto focus), with
 * the state machines camera clients expect (android.control.aeState, afState, awbState).
 *
 *   AE   from the luma statistics of each frame (isp.h). A damped step in log space towards a target mean;
 *        one step only after the frame shows the previous step (sensor latency). The total exposure is split
 *        into exposure time (first up to 1/30 s, then up to the frame time the frame-rate range allows),
 *        analogue gain (the sensor's range) and a digital gain (applied in the tone tables, at most 2x).
 *        Anti-banding keeps exposure times at whole flicker periods. Precapture runs until converged, with the
 *        flash (the torch LED) lit when the AE mode asks for it.
 *   AWB  grey world over the cells that are not clipped or too dark, smoothed over frames; presets for the
 *        other modes (rough sensor gains: no calibration data exists for these modules).
 *   AF   the lens rests at a fixed hyperfocal position for preview; a trigger runs a contrast sweep over the
 *        lens range (coarse, then fine around the best), two frames per position for the lens to settle and
 *        the frame to show it.
 *
 * Plain C, no Android header; the values below equal the Android enums (the glue checks that at compile time).
 */
#pragma once

#include <stdint.h>

#include "isp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* android.control.mode */
enum { Q20_MODE_OFF = 0, Q20_MODE_AUTO = 1, Q20_MODE_USE_SCENE_MODE = 2 };
/* android.control.aeMode */
enum { Q20_AE_OFF = 0, Q20_AE_ON = 1, Q20_AE_ON_AUTO_FLASH = 2, Q20_AE_ON_ALWAYS_FLASH = 3,
       Q20_AE_ON_AUTO_FLASH_REDEYE = 4 };
/* android.control.aeState */
enum { Q20_AE_STATE_INACTIVE = 0, Q20_AE_STATE_SEARCHING = 1, Q20_AE_STATE_CONVERGED = 2, Q20_AE_STATE_LOCKED = 3,
       Q20_AE_STATE_FLASH_REQUIRED = 4, Q20_AE_STATE_PRECAPTURE = 5 };
/* android.control.aePrecaptureTrigger, android.control.afTrigger */
enum { Q20_TRIGGER_IDLE = 0, Q20_TRIGGER_START = 1, Q20_TRIGGER_CANCEL = 2 };
/* android.control.aeAntibandingMode */
enum { Q20_ANTIBANDING_OFF = 0, Q20_ANTIBANDING_50HZ = 1, Q20_ANTIBANDING_60HZ = 2, Q20_ANTIBANDING_AUTO = 3 };
/* android.control.afMode */
enum { Q20_AF_OFF = 0, Q20_AF_AUTO = 1, Q20_AF_MACRO = 2, Q20_AF_CONTINUOUS_VIDEO = 3,
       Q20_AF_CONTINUOUS_PICTURE = 4, Q20_AF_EDOF = 5 };
/* android.control.afState */
enum { Q20_AF_STATE_INACTIVE = 0, Q20_AF_STATE_PASSIVE_SCAN = 1, Q20_AF_STATE_PASSIVE_FOCUSED = 2,
       Q20_AF_STATE_ACTIVE_SCAN = 3, Q20_AF_STATE_FOCUSED_LOCKED = 4, Q20_AF_STATE_NOT_FOCUSED_LOCKED = 5,
       Q20_AF_STATE_PASSIVE_UNFOCUSED = 6 };
/* android.control.awbMode */
enum { Q20_AWB_OFF = 0, Q20_AWB_AUTO = 1, Q20_AWB_INCANDESCENT = 2, Q20_AWB_FLUORESCENT = 3,
       Q20_AWB_WARM_FLUORESCENT = 4, Q20_AWB_DAYLIGHT = 5, Q20_AWB_CLOUDY_DAYLIGHT = 6, Q20_AWB_TWILIGHT = 7,
       Q20_AWB_SHADE = 8 };
/* android.control.awbState */
enum { Q20_AWB_STATE_INACTIVE = 0, Q20_AWB_STATE_SEARCHING = 1, Q20_AWB_STATE_CONVERGED = 2,
       Q20_AWB_STATE_LOCKED = 3 };
/* android.flash.mode, android.flash.state */
enum { Q20_FLASH_OFF = 0, Q20_FLASH_SINGLE = 1, Q20_FLASH_TORCH = 2 };
enum { Q20_FLASH_STATE_UNAVAILABLE = 0, Q20_FLASH_STATE_CHARGING = 1, Q20_FLASH_STATE_READY = 2,
       Q20_FLASH_STATE_FIRED = 3, Q20_FLASH_STATE_PARTIAL = 4 };
/* android.control.captureIntent */
enum { Q20_INTENT_CUSTOM = 0, Q20_INTENT_PREVIEW = 1, Q20_INTENT_STILL_CAPTURE = 2, Q20_INTENT_VIDEO_RECORD = 3,
       Q20_INTENT_VIDEO_SNAPSHOT = 4, Q20_INTENT_ZERO_SHUTTER_LAG = 5, Q20_INTENT_MANUAL = 6 };
/* android.lens.state */
enum { Q20_LENS_STATIONARY = 0, Q20_LENS_MOVING = 1 };

/* Exposure compensation: steps of 1/3 EV, -6..6. */
#define Q20_EV_STEP_DEN 3
#define Q20_EV_COMP_MAX 6

/* The 3A part of one request. */
struct q20_ctl {
    uint8_t mode;
    uint8_t ae_mode, ae_lock, ae_trigger, antibanding;
    int32_t ae_comp;
    int32_t fps_min, fps_max;
    int64_t exposure_ns;  /* manual (control mode OFF or AE OFF) */
    int32_t iso;
    uint8_t awb_mode, awb_lock;
    uint8_t af_mode, af_trigger;
    float focus_diopters; /* AF OFF */
    struct q20_rect af_region; /* raw coordinates; w == 0: none */
    uint8_t flash_mode;
    uint8_t intent;
};

/* What the sensor can do in the current mode. */
struct q20_exposure_limits {
    int64_t exp_min_ns, exp_max_ns; /* exposure time limits at the nominal frame time */
    int64_t frame_ns;               /* nominal frame time of the mode */
    int64_t frame_max_ns;           /* longest frame time the sensor can stretch to (= frame_ns if it cannot) */
    float again_min, again_max;     /* analogue gain */
    float dgain_max;                /* digital gain in the tone tables */
};

/* One exposure: what a frame was taken with, or what the AE asks for. */
struct q20_exposure {
    int64_t exp_ns;
    int64_t frame_ns;
    float again;
    float dgain;
};

struct q20_ae {
    struct q20_exposure want;  /* last request to the sensor */
    int state;
    int precapture;            /* precapture running (frames so far + 1), 0: not */
    int flash_wanted;          /* the AE wants the flash lit (precapture with a flash mode) */
    int converged_frames;
    int dark;                  /* converged at the longest exposure and highest gain, still too dark */
    double last_ratio;
};

/* Starts with a middle exposure. */
void q20_ae_init(struct q20_ae *ae, const struct q20_exposure_limits *lim);
/*
 * One frame. got: the exposure the frame was taken with (from the engine's latency model). Updates ae->want
 * and ae->state. has_flash: the camera has a flash unit (flash AE modes are honoured).
 */
void q20_ae_frame(struct q20_ae *ae, const struct q20_ctl *ctl, const struct q20_exposure_limits *lim,
                  const struct q20_exposure *got, const struct q20_stats *st, int white_minus_black, int has_flash);
/* The same total exposure split again for other limits (a sensor mode switch). */
void q20_ae_resplit(struct q20_ae *ae, const struct q20_ctl *ctl, const struct q20_exposure_limits *lim);
/* ISO the result reports for a gain (100 at 1x). */
int32_t q20_ae_iso(const struct q20_exposure *e);
/* Exposure for manual control (control mode OFF or AE mode OFF), clamped to the limits. */
void q20_ae_manual(const struct q20_ctl *ctl, const struct q20_exposure_limits *lim, struct q20_exposure *out);

struct q20_awb {
    float gain[3];  /* current R, G, B gains (G = 1) */
    int state;
    int mode;
};

void q20_awb_init(struct q20_awb *awb);
void q20_awb_frame(struct q20_awb *awb, const struct q20_ctl *ctl, const struct q20_stats *st);

#define Q20_AF_MAX_STEPS 16
struct q20_af {
    int fixed;              /* fixed-focus lens: no focus control */
    int min, max;           /* lens control range (DAC codes) */
    int hyperfocal;         /* rest position for preview */
    int pos;                /* lens position asked for */
    int state;
    int mode;
    int moved;              /* frames since the lens was last moved (lens state MOVING while < settle) */
    int settle;             /* frames to wait at a position */
    /* sweep */
    int sweeping;           /* 0 none, 1 coarse, 2 fine */
    int n, i;               /* positions in this pass, current index */
    int positions[Q20_AF_MAX_STEPS];
    double values[Q20_AF_MAX_STEPS];
    int best_pos;
    double best, worst;
    int frames;             /* frames in this sweep */
};

void q20_af_init(struct q20_af *af, int fixed, int min, int max, int hyperfocal);
/* One frame: st->contrast is the focus measure of a frame taken with the lens at the position asked for
 * af->moved frames ago. Updates af->pos (the engine moves the lens) and af->state. min_focus_diopters maps
 * android.lens.focusDistance onto the lens range for AF OFF. */
void q20_af_frame(struct q20_af *af, const struct q20_ctl *ctl, const struct q20_stats *st, float min_focus_diopters);
/* The lens state and the focus distance (diopters, uncalibrated scale) the result reports. */
int q20_af_lens_state(const struct q20_af *af);
float q20_af_diopters(const struct q20_af *af, float min_focus_diopters);

#ifdef __cplusplus
}
#endif
