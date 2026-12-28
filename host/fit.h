/* Where a frame goes inside the window, in real pixels. Pure. */
#ifndef BADGER_FIT_H
#define BADGER_FIT_H

typedef struct fit_rect {
    int x, y, w, h;
    int scale; /* whole number, or 0 when the window is smaller than the frame */
} fit_rect;

/* The largest whole-number scale that fits, centred. A window smaller than the frame gets a shrunk
 * picture with the right proportions instead (then source pixels are skipped, so not every one shows). */
static inline fit_rect fit(int out_w, int out_h, int w, int h) {
    fit_rect r = {0, 0, 0, 0, 0};
    if (out_w < 1 || out_h < 1 || w < 1 || h < 1) return r;
    int sx = out_w / w, sy = out_h / h;
    r.scale = sx < sy ? sx : sy;
    if (r.scale > 0) {
        r.w = w * r.scale;
        r.h = h * r.scale;
    } else if ((long long)out_w * h <= (long long)out_h * w) {
        r.w = out_w;
        r.h = (int)((long long)h * out_w / w);
    } else {
        r.h = out_h;
        r.w = (int)((long long)w * out_h / h);
    }
    if (r.w < 1) r.w = 1;
    if (r.h < 1) r.h = 1;
    r.x = (out_w - r.w) / 2;
    r.y = (out_h - r.h) / 2;
    return r;
}

#endif
