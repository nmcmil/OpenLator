// SPDX-License-Identifier: BSD-3-Clause
/* Player window shape math: every resize ends at the game's shape, compositor-sized
 * windows centre the game, Free leaves the size alone, a new system reshapes. */
#include "openemu_window_shape.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static const OEShapeSize chrome = {16, 54};     /* 8 px gutters, 46 px title bar */
static const OEShapeSize screen = {1600, 950};  /* largest window on the screen */
static const OEShapeSize minimum = {360, 294};

/* The picture inside @window is @aspect within a pixel of rounding. */
static void assert_shape(OEShapeSize window, double aspect, const char *what) {
    const double w = window.width - chrome.width, h = window.height - chrome.height;
    printf("%-34s %4dx%-4d picture %.0fx%.0f (%.4f)\n", what, window.width, window.height, w, h, w / h);
    assert(fabs(w - h * aspect) <= aspect + .5);
    assert(window.width <= screen.width && window.height <= screen.height);
    assert(window.width >= minimum.width || window.height >= minimum.height);
}

static OEShapeSize resize(double aspect, OEShapeSize before, int dw, int dh, const char *what) {
    const OEShapeSize now = {before.width + dw, before.height + dh};
    const OEShapeSize snapped = oe_shape_snap(aspect, chrome, before, now, screen, minimum);
    assert_shape(snapped, aspect, what);
    return snapped;
}

int main(void) {
    const double n64 = 4.0 / 3.0, gba = 1.5, nes = 8.0 / 7.0 * 256.0 / 240.0;
    /* A new game opens inside 960 x 720 at its shape. */
    const OEShapeSize start = oe_shape_initial(n64, chrome, screen, minimum);
    assert_shape(start, n64, "initial 4:3");
    assert(start.width <= 960 && start.height <= 720);
    assert(start.width == 904 && start.height == 720);

    /* Each edge keeps what the person changed and gives the other side the shape. */
    OEShapeSize s;
    s = resize(n64, start, 0, 160, "bottom edge down");
    assert(s.height == start.height + 160 && s.width > start.width);
    s = resize(n64, start, 0, -200, "top edge down (shorter)");
    assert(s.height == start.height - 200 && s.width < start.width);
    s = resize(n64, start, 240, 0, "right edge out");
    assert(s.width == start.width + 240 && s.height > start.height);
    s = resize(n64, start, -300, 0, "left edge in");
    assert(s.width == start.width - 300 && s.height < start.height);
    /* A corner follows the larger relative change; a jitter in the other axis of a
     * one-edge drag never decides it. */
    s = resize(n64, start, -200, -60, "corner, mostly narrower");
    assert(s.width == start.width - 200);
    s = resize(n64, start, 20, 200, "corner, mostly taller");
    assert(s.height == start.height + 200);
    s = resize(n64, start, 3, 150, "bottom edge with 3 px drift");
    assert(s.height == start.height + 150);
    s = resize(n64, start, 100, 100 * 720 / 904, "corner, equal change");
    assert(s.width == start.width + 100);
    /* A resize past the screen keeps the shape inside it. */
    s = resize(n64, start, 900, 0, "right edge past the screen");
    assert(s.height == screen.height);
    /* Below the window's minimum the shape grows back to it. */
    s = resize(n64, start, -700, 0, "left edge to 204 px");
    assert(s.width >= minimum.width);
    /* Content wider than a small screen: the minimum wins over the screen, at the shape. */
    s = oe_shape_snap(n64, chrome, (OEShapeSize){630, 470}, (OEShapeSize){900, 500}, (OEShapeSize){640, 456},
                      (OEShapeSize){630, 470});
    printf("%-34s %4dx%-4d\n", "small screen, wide content", s.width, s.height);
    assert(s.width == 630 && s.height == 515); /* 614 x 460.5 picture */
    /* No resize: the shape stays put. */
    s = oe_shape_snap(n64, chrome, start, start, screen, minimum);
    assert(s.width == start.width && s.height == start.height);
    /* Other systems' shapes, wide and narrow. */
    resize(gba, oe_shape_initial(gba, chrome, screen, minimum), 0, 90, "GBA bottom edge");
    resize(nes, oe_shape_initial(nes, chrome, screen, minimum), -120, 0, "NES (8:7 pixels) side edge");
    resize(10.0 / 9.0, oe_shape_initial(10.0 / 9.0, chrome, screen, minimum), 50, 40, "Game Boy corner");

    /* Maximised (1584 x 946 body): full height, the matching width, centred. */
    OEShapeRect r = oe_shape_place(n64, (OEShapeSize){1584, 946}, (OEShapeSize){0, 0});
    printf("maximised: island %dx%d at %d,%d\n", r.width, r.height, r.x, r.y);
    assert(r.height == 946 && r.width == 1261 && r.y == 0 && abs(r.x - (1584 - 1261) / 2) <= 1);
    /* Half tile (784 x 946 body): full width, centred top to bottom. */
    r = oe_shape_place(n64, (OEShapeSize){784, 946}, (OEShapeSize){0, 0});
    printf("half tile: island %dx%d at %d,%d\n", r.width, r.height, r.x, r.y);
    assert(r.width == 784 && r.height == 588 && r.x == 0 && r.y == (946 - 588) / 2);
    /* Free: any window, the island is the game's shape, centred, both margins equal. */
    r = oe_shape_place(gba, (OEShapeSize){700, 700}, (OEShapeSize){0, 0});
    assert(r.width == 700 && r.height == 467 && r.y == 116 && 700 - r.y - r.height - r.y <= 1);
    /* A body taller than the picture (a drag not yet snapped): the island spans the
     * body's full width from x 0, so the window's gutters stay equal on both sides. */
    r = oe_shape_place(n64, (OEShapeSize){1360, 1100}, (OEShapeSize){120, 80});
    assert(r.x == 0 && r.width == 1360 && r.height == 1020 && r.y == 40);
    /* The compositor's shape rounded a pixel off the picture's: no sliver shows. */
    r = oe_shape_place(n64, (OEShapeSize){933, 699}, (OEShapeSize){0, 0});
    assert(r.x == 0 && r.y == 0 && r.width == 933 && r.height == 699);
    /* The island never drops below its own minimum. */
    r = oe_shape_place(n64, (OEShapeSize){300, 120}, (OEShapeSize){200, 150});
    assert(r.width == 200 && r.height == 120);

    /* Another core or system mid-session keeps the picture's height. */
    s = oe_shape_reshape(gba, chrome, start, screen, minimum);
    assert_shape(s, gba, "system change 4:3 -> 3:2");
    assert(s.height == start.height);
    s = oe_shape_reshape(n64, chrome, s, screen, minimum);
    assert(s.width == start.width && s.height == start.height);
    /* A very wide shape at full height is narrowed to the screen. */
    s = oe_shape_reshape(3.0, chrome, (OEShapeSize){800, 900}, screen, minimum);
    assert_shape(s, 3.0, "system change to 3:1 at full height");
    assert(s.width == screen.width);
    /* An invalid aspect never moves the window. */
    s = oe_shape_snap(0, chrome, start, (OEShapeSize){700, 500}, screen, minimum);
    assert(s.width == 700 && s.height == 500);
    printf("window shape: edges, corners, bounds, maximise, tile, free and system change passed\n");
    return 0;
}
