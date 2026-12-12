/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/*

Copyright 1993, 1998  The Open Group

Permission to use, copy, modify, distribute, and sell this software and its
documentation for any purpose is hereby granted without fee, provided that
the above copyright notice appear in all copies and that both that
copyright notice and this permission notice appear in supporting
documentation.

The above copyright notice and this permission notice shall be included
in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE OPEN GROUP BE LIABLE FOR ANY CLAIM, DAMAGES OR
OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of The Open Group shall
not be used in advertising or otherwise to promote the sale, use or
other dealings in this Software without prior written authorization
from The Open Group.

*/

/* Derived from hw/vfb/InitOutput.c. */

#include <dix-config.h>
#include "xsixel.h"

#include "dix/dix_priv.h"
#include "dix/screenint_priv.h"
#include "mi/mi_priv.h"
#include "mi/mipointer_priv.h"
#include "os/cmdline.h"
#include "os/ddx_priv.h"

#include "fb.h"
#include "glx_extinit.h"
#include "miline.h"
#include "mipointer.h"
#include "randrstr.h"
#include "servermd.h"

enum { XSIXEL_DEPTH = 24, XSIXEL_BPP = 32 };

static void *framebuffer;
static int fbWidth, fbHeight;
static CloseScreenProcPtr closeScreen;

void
ddxGiveUp(enum ExitCode error)
{
    xsixelClose();
    free(framebuffer);
}

void
OsVendorInit(void)
{
}

void
OsVendorFatalError(const char *f, va_list args)
{
}

#if INPUTTHREAD
void
ddxInputThreadInit(void)
{
}
#endif

static Bool
cursorOffScreen(ScreenPtr *ppScreen, int *x, int *y)
{
    return FALSE;
}

static void
crossScreen(ScreenPtr pScreen, Bool entering)
{
}

static miPointerScreenFuncRec pointerCursorFuncs = {
    cursorOffScreen,
    crossScreen,
    miPointerWarpCursor
};

static Bool
realizeLocalCursor(DeviceIntPtr device, ScreenPtr screen, CursorPtr cursor)
{
    return TRUE;
}

static void
setLocalCursor(DeviceIntPtr device, ScreenPtr screen, CursorPtr cursor, int x, int y)
{
    xsixelQueueCursor(screen, cursor);
}

static void
moveLocalCursor(DeviceIntPtr device, ScreenPtr screen, int x, int y)
{
    /* The client has already moved its own pointer. */
}

static Bool
initLocalCursor(DeviceIntPtr device, ScreenPtr screen)
{
    return TRUE;
}

static void
cleanupLocalCursor(DeviceIntPtr device, ScreenPtr screen)
{
}

static miPointerSpriteFuncRec localCursorFuncs = {
    .RealizeCursor = realizeLocalCursor,
    .UnrealizeCursor = realizeLocalCursor,
    .SetCursor = setLocalCursor,
    .MoveCursor = moveLocalCursor,
    .DeviceCursorInitialize = initLocalCursor,
    .DeviceCursorCleanup = cleanupLocalCursor,
};

static Bool
xsixelCloseScreen(ScreenPtr pScreen)
{
    pScreen->CloseScreen = closeScreen;
    /* fb overwrites miCloseScreen, so destroy the screen pixmap here. */
    dixDestroyPixmap(pScreen->devPrivate, 0);
    pScreen->devPrivate = NULL;
    return pScreen->CloseScreen(pScreen);
}

static Bool
outputValidateMode(ScreenPtr pScreen, RROutputPtr output, RRModePtr mode)
{
    rrScrPriv(pScreen);

    return pScrPriv->minWidth <= mode->mode.width &&
           pScrPriv->maxWidth >= mode->mode.width &&
           pScrPriv->minHeight <= mode->mode.height &&
           pScrPriv->maxHeight >= mode->mode.height;
}

static Bool
setScreenDimensions(ScreenPtr pScreen, CARD16 width, CARD16 height,
                    CARD32 mmWidth, CARD32 mmHeight)
{
    rrScrPrivPtr pScrPriv = rrGetScrPriv(pScreen);

    pScreen->width = width;
    pScreen->height = height;
    pScreen->mmWidth = mmWidth;
    pScreen->mmHeight = mmHeight;
    SetRootClip(pScreen, ROOT_CLIP_FULL);
    if (!RROutputSetPhysicalSize(pScrPriv->outputs[0], mmWidth, mmHeight))
        return FALSE;
    RRScreenSizeNotify(pScreen);
    RRTellChanged(pScreen);
    return TRUE;
}

static Bool
screenSetSize(ScreenPtr screen, CARD16 width, CARD16 height, CARD32 mmWidth, CARD32 mmHeight)
{
    if (xsixelUsesAutoResize())
        return width == fbWidth && height == fbHeight; /* The PTY is authoritative. */
    SetRootClip(screen, ROOT_CLIP_NONE);
    return setScreenDimensions(screen, width, height, mmWidth, mmHeight);
}

static RRModePtr
xsixelMode(int width, int height)
{
    char name[64];
    snprintf(name, sizeof(name), "%dx%d", width, height);
    xRRModeInfo mode = {.width = width, .height = height, .nameLength = strlen(name)};
    return RRModeGet(&mode, name);
}

Bool
xsixelResizeScreen(int width, int height, int cols, int rows)
{
    ScreenPtr screen = screenInfo.screens[0];
    PixmapPtr pixmap = screen->GetScreenPixmap(screen);
    rrScrPrivPtr randr = rrGetScrPriv(screen);
    RROutputPtr output = randr->outputs[0];
    int stride = PixmapBytePad(width, XSIXEL_DEPTH);
    int copyWidth = min(fbWidth, width) * (XSIXEL_BPP / 8);
    unsigned char *pixels = calloc(height, stride);
    RRModePtr mode = pixels ? xsixelMode(width, height) : NULL;
    if (!mode || !RROutputSetModes(output, &mode, 1, 0)) {
        if (mode)
            RRModeDestroy(mode);
        free(pixels);
        return FALSE;
    }

    SetRootClip(screen, ROOT_CLIP_NONE);
    for (int y = 0; y < min(fbHeight, height); ++y)
        memcpy(pixels + (size_t)y * stride,
               (unsigned char *)framebuffer + (size_t)y * pixmap->devKind, copyWidth);
    if (!screen->ModifyPixmapHeader(pixmap, width, height, -1, -1, stride, pixels))
        FatalError("Could not resize the Xsixel screen pixmap\n");
    free(framebuffer);
    framebuffer = pixels;
    fbWidth = width;
    fbHeight = height;
    xsixelResizeOutput(screen, width, height, cols, rows);

    int mmWidth = max(1, width * 25.4 / monitorResolution);
    int mmHeight = max(1, height * 25.4 / monitorResolution);
    if (!RRCrtcNotify(randr->crtcs[0], mode, 0, 0, RR_Rotate_0, NULL, 1, &output) ||
        !setScreenDimensions(screen, width, height, mmWidth, mmHeight))
        FatalError("Could not publish the resized Xsixel screen\n");
    return TRUE;
}

static Bool
crtcSet(ScreenPtr pScreen, RRCrtcPtr crtc, RRModePtr mode, int x, int y,
        Rotation rotation, int numOutputs, RROutputPtr *outputs)
{
    return RRCrtcNotify(crtc, mode, x, y, rotation, NULL, numOutputs, outputs);
}

static Bool
getInfo(ScreenPtr pScreen, Rotation *rotations)
{
    *rotations = RR_Rotate_0;
    return TRUE;
}

static Bool
xsixelRandRInit(ScreenPtr pScreen)
{
    if (!RRScreenInit(pScreen))
        return FALSE;
    rrScrPrivPtr pScrPriv = rrGetScrPriv(pScreen);
    pScrPriv->rrGetInfo = getInfo;
    pScrPriv->rrCrtcSet = crtcSet;
    pScrPriv->rrScreenSetSize = screenSetSize;
    pScrPriv->rrOutputValidateMode = outputValidateMode;

    RRScreenSetSizeRange(pScreen, 1, 1, xsixelUsesAutoResize() ? XSIXEL_MAX_WIDTH : fbWidth,
                         xsixelUsesAutoResize() ? XSIXEL_MAX_HEIGHT : fbHeight);

    RRCrtcPtr crtc = RRCrtcCreate(pScreen, NULL);
    if (!crtc)
        return FALSE;
    RRCrtcGammaSetSize(crtc, 256);

    int mmWidth = fbWidth * 25.4 / monitorResolution;
    int mmHeight = fbHeight * 25.4 / monitorResolution;
    RROutputPtr output = RROutputCreate(pScreen, "screen", 6, NULL);
    if (!output ||
        !RROutputSetClones(output, NULL, 0) ||
        !RROutputSetCrtcs(output, &crtc, 1) ||
        !RROutputSetConnection(output, RR_Connected) ||
        !RROutputSetPhysicalSize(output, mmWidth, mmHeight))
        return FALSE;

    RRModePtr mode = xsixelMode(fbWidth, fbHeight);
    return mode &&
           RROutputSetModes(output, &mode, 1, 0) &&
           RRCrtcNotify(crtc, mode, 0, 0, RR_Rotate_0, NULL, 1, &output);
}

static Bool
xsixelScreenInit(ScreenPtr pScreen, int argc, char **argv)
{
    int stride = PixmapBytePad(fbWidth, XSIXEL_DEPTH);
    if (!framebuffer) {
        framebuffer = calloc(fbHeight, stride);
        if (!framebuffer)
            return FALSE;
    }

    miSetVisualTypesAndMasks(XSIXEL_DEPTH, (1 << TrueColor) | (1 << DirectColor),
                             8, TrueColor, 0xff0000, 0x00ff00, 0x0000ff);
    miSetPixmapDepths();
    if (!fbScreenInit(pScreen, framebuffer, fbWidth, fbHeight,
                      monitorResolution, monitorResolution,
                      stride / (XSIXEL_BPP / 8), XSIXEL_BPP))
        return FALSE;

    fbPictureInit(pScreen, 0, 0);
    if (!xsixelRandRInit(pScreen))
        return FALSE;
    if (xsixelUsesLocalCursor()) {
        if (!miPointerInitialize(pScreen, &localCursorFuncs, &pointerCursorFuncs, FALSE))
            return FALSE;
    } else if (!miDCInitialize(pScreen, &pointerCursorFuncs)) {
        return FALSE;
    }

    pScreen->blackPixel = 0;
    pScreen->whitePixel = 1;
    Bool haveColormap = fbCreateDefColormap(pScreen);
    miSetZeroLineBias(pScreen, 0);

    closeScreen = pScreen->CloseScreen;
    pScreen->CloseScreen = xsixelCloseScreen;
    return haveColormap && xsixelAttach(pScreen);
}

void
InitOutput(int argc, char **argv)
{
    int width, height;

    xsixelOpen(&width, &height);
    if (!monitorResolution)
        monitorResolution = 96;
    if (framebuffer && (width != fbWidth || height != fbHeight))
        FatalError("Terminal size changed. Restart Xsixel to resize the display.\n");
    fbWidth = width;
    fbHeight = height;

    /* Keep Xvfb's software RENDER pixmap formats. */
    static const PixmapFormatRec formats[] = {
        { 1, 1, BITMAP_SCANLINE_PAD },
        { 4, 8, BITMAP_SCANLINE_PAD },
        { 8, 8, BITMAP_SCANLINE_PAD },
        { 16, 16, BITMAP_SCANLINE_PAD },
        { XSIXEL_DEPTH, XSIXEL_BPP, BITMAP_SCANLINE_PAD },
        { 32, 32, BITMAP_SCANLINE_PAD },
    };

    xorgGlxCreateVendor();
    screenInfo.imageByteOrder = IMAGE_BYTE_ORDER;
    screenInfo.bitmapScanlineUnit = BITMAP_SCANLINE_UNIT;
    screenInfo.bitmapScanlinePad = BITMAP_SCANLINE_PAD;
    screenInfo.bitmapBitOrder = BITMAP_BIT_ORDER;
    screenInfo.numPixmapFormats = ARRAY_SIZE(formats);
    memcpy(screenInfo.formats, formats, sizeof(formats));

    if (AddScreen(xsixelScreenInit, argc, argv) == -1)
        FatalError("Couldn't add the Xsixel screen\n");
}
