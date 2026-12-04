/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef DSH_WINDOW_FRAME_H
#define DSH_WINDOW_FRAME_H

#include <stdint.h>

/* Private DSWL scenes. Version two adds a coherent one-shot status blob.
 * Version three appends the page's visible rectangle count and screen-space
 * x/y/width/height rectangles. A zero status resource reuses the current
 * page lease and only changes its visible rectangles. */
#define DSH_WINDOW_FRAME_BLOB UINT64_C(0x4453574c00000002)
#define DSH_WINDOW_FRAME_STATUS_SIZE (16U * 1024U)
#define DSH_WINDOW_FRAME_CLIPPED_SCENE 3U
#define DSH_WINDOW_FRAME_MAX_CLIP_RECTS 256U

enum dsh_window_frame_state {
    DSH_WINDOW_FRAME_PENDING = 0,
    DSH_WINDOW_FRAME_REJECTED,
    DSH_WINDOW_FRAME_ACCEPTED,
    DSH_WINDOW_FRAME_RELEASED,
};

#endif
