/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "rgb24.h"
#include "scrnintstr.h"
#include "input.h"

void xsixelOpen(int *width, int *height);
void xsixelClose(void);
Bool xsixelAttach(ScreenPtr screen);
void xsixelInput(DeviceIntPtr keyboard, DeviceIntPtr pointer);
Bool xsixelWantsCellSize(void);
Bool xsixelUsesLocalCursor(void);
Bool xsixelUsesAutoResize(void);
Bool xsixelUsesFrameAcks(void);
Bool xsixelWantsSixelPlus(void);
Bool xsixelWantsLegacyRGB(void);
unsigned xsixelSelectFeatures(Bool announced, unsigned offered, Bool rgbFits);
void xsixelAcknowledgeFrame(ScreenPtr screen, unsigned id);
extern Bool xsixelRGB;
extern Bool xsixelScroll;
void xsixelRejectFrame(ScreenPtr screen, unsigned id);
enum { XSIXEL_MAX_WIDTH = XSIXEL_RGB_LIMIT, XSIXEL_MAX_HEIGHT = XSIXEL_RGB_LIMIT };
Bool xsixelResizeScreen(int width, int height, int cols, int rows);
void xsixelResizeOutput(ScreenPtr screen, int width, int height, int cols, int rows);
void xsixelQueueCursor(ScreenPtr screen, CursorPtr cursor);
void xsixelStartOutput(int width, int height, int cols, int rows, int cw, int ch);
void xsixelStopOutput(void);
