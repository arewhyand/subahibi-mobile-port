/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef BGI_MOVIE_MPEG_H_
#define BGI_MOVIE_MPEG_H_

#include <stdint.h>

typedef struct MpegMovieFrame
{
	const uint32_t* pixels; // top-down BGRA bytes
	int width, height, pitch;
	int x, y, w, h; // destination in client pixels
	uint32_t serial;
} MpegMovieFrame_t;

/* A changed frame is returned with the picture locked until Unlock. */
int MpegMovie_Lock(uint32_t lastSerial, MpegMovieFrame_t* out, int* playing);
void MpegMovie_Unlock(void);
void MpegMovie_MixAudio(int16_t* samples, int frames, int rate);
void MpegMovie_SetActive(int active);
/* Call on the engine thread to deliver the completion of the current movie. */
int MpegMovie_TakeCompletion(void);

#endif
