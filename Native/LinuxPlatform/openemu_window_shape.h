// SPDX-License-Identifier: BSD-3-Clause
/* Player window shape: pure size math, no toolkit types.
 *
 * Sizes are window sizes unless named picture. @chrome is the window minus the game
 * island (title bar, the 8 px island gutter). @bounds is the largest window the
 * screen offers, @minimum the window's smallest size. */
#ifndef OPENEMU_WINDOW_SHAPE_H
#define OPENEMU_WINDOW_SHAPE_H

#include <math.h>
#include <stdbool.h>

typedef struct OEShapeSize {
    int width;
    int height;
} OEShapeSize;

typedef struct OEShapeRect {
    int x;
    int y;
    int width;
    int height;
} OEShapeRect;

static inline bool oe_shape_aspect_valid(double aspect) {
    return aspect > .01 && aspect < 100;
}

/* The largest picture of @aspect inside max_w x max_h (at least 1 x 1). */
static inline OEShapeSize oe_shape_fit(double aspect, double max_w, double max_h) {
    if (!oe_shape_aspect_valid(aspect) || max_w < 1 || max_h < 1)
        return (OEShapeSize){max_w < 1 ? 1 : (int)max_w, max_h < 1 ? 1 : (int)max_h};
    const double w = fmin(max_w, max_h * aspect);
    const int width = (int)lround(w), height = (int)lround(w / aspect);
    return (OEShapeSize){width < 1 ? 1 : width, height < 1 ? 1 : height};
}

/* The window around a picture @picture_w wide (or tall when @by_height). */
static inline OEShapeSize oe_shape_window_for(double aspect, OEShapeSize chrome, double picture, bool by_height) {
    const double w = by_height ? picture * aspect : picture, h = by_height ? picture : picture / aspect;
    return (OEShapeSize){(int)lround(w) + chrome.width, (int)lround(h) + chrome.height};
}

/* Keep @size's picture at @aspect, no larger than @bounds and no smaller than
 * @minimum (the minimum wins: a window cannot be smaller than its content). */
static inline OEShapeSize oe_shape_clamp(double aspect, OEShapeSize chrome, OEShapeSize size,
                                         OEShapeSize bounds, OEShapeSize minimum) {
    /* The smallest picture of the shape that meets the minimum, and the largest
     * that fits the bounds (never below the smallest). */
    const double low = fmax(minimum.width - chrome.width, (minimum.height - chrome.height) * aspect);
    OEShapeSize high = oe_shape_fit(aspect, bounds.width - chrome.width, bounds.height - chrome.height);
    double width = fmin(size.width - chrome.width, fmax(high.width, low));
    if (width < low) width = low;
    const OEShapeSize picture = {(int)lround(width), (int)lround(width / aspect)};
    return (OEShapeSize){picture.width + chrome.width, picture.height + chrome.height};
}

/* A new game: the largest window inside 960 x 720 and 80% of the screen. */
static inline OEShapeSize oe_shape_initial(double aspect, OEShapeSize chrome, OEShapeSize screen,
                                           OEShapeSize minimum) {
    const OEShapeSize box = {(int)fmin(960, screen.width * .8), (int)fmin(720, screen.height * .8)};
    const OEShapeSize fit = oe_shape_fit(aspect, box.width - chrome.width, box.height - chrome.height);
    return oe_shape_clamp(aspect, chrome, (OEShapeSize){fit.width + chrome.width, fit.height + chrome.height},
                          screen, minimum);
}

/* After a resize from @before to @now: keep the dimension the person changed (the
 * larger relative change; width on a tie) and give the other the game's shape. */
static inline OEShapeSize oe_shape_snap(double aspect, OEShapeSize chrome, OEShapeSize before, OEShapeSize now,
                                        OEShapeSize bounds, OEShapeSize minimum) {
    if (!oe_shape_aspect_valid(aspect)) return now;
    const double dw = before.width > 0 ? fabs((double)now.width - before.width) / before.width : 1;
    const double dh = before.height > 0 ? fabs((double)now.height - before.height) / before.height : 0;
    const bool by_height = dh > dw;
    const double picture = by_height ? now.height - chrome.height : now.width - chrome.width;
    return oe_shape_clamp(aspect, chrome, oe_shape_window_for(aspect, chrome, picture, by_height), bounds, minimum);
}

/* The game's shape changed (another core or system): keep the picture's height. */
static inline OEShapeSize oe_shape_reshape(double aspect, OEShapeSize chrome, OEShapeSize now,
                                           OEShapeSize bounds, OEShapeSize minimum) {
    if (!oe_shape_aspect_valid(aspect)) return now;
    return oe_shape_clamp(aspect, chrome, oe_shape_window_for(aspect, chrome, now.height - chrome.height, true),
                          bounds, minimum);
}

/* The island in a body of @body: the game's shape, as large as fits, centred. Any
 * space left over (a maximised or tiled window, Free shape) is the window's own
 * background, evenly on both sides. */
static inline OEShapeRect oe_shape_place(double aspect, OEShapeSize body, OEShapeSize island_minimum) {
    OEShapeSize fit = oe_shape_fit(aspect, body.width, body.height);
    /* A window the compositor keeps at the shape can round a pixel off it: fill the
     * body rather than leave a one-pixel sliver of background. */
    if (body.width - fit.width <= 2 && body.height - fit.height <= 2) fit = body;
    if (fit.width < island_minimum.width) fit.width = island_minimum.width < body.width ? island_minimum.width : body.width;
    if (fit.height < island_minimum.height) fit.height = island_minimum.height < body.height ? island_minimum.height : body.height;
    return (OEShapeRect){(body.width - fit.width) / 2, (body.height - fit.height) / 2, fit.width, fit.height};
}

#endif
