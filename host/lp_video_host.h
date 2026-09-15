// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Host model of the Loopy video backend (host/lp_video_host.c).

#ifndef LP_VIDEO_HOST_H
#define LP_VIDEO_HOST_H

#include <stdint.h>

// The picture the modelled VDP shows now, 256x224, Loopy RGB555 (red in
// bits 10-14).
void LP_ModelRender(uint16_t *out);

#endif
