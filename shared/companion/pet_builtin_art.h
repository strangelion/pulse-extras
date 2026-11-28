#ifndef PULSE_PET_BUILTIN_ART_H
#define PULSE_PET_BUILTIN_ART_H

/* SPDX-License-Identifier: AGPL-3.0-only
 * Original "Dango Cat" / 团子猫 pixel artwork created for Pulse Extras.
 * Procedural artwork, authored with AI assistance; no third-party images,
 * character sheets, fonts or runtime asset downloads.
 * Keep this portable: no Win32, file I/O, heap allocation or floating point.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PET_ART_W 48
#define PET_ART_H 52
#define PET_ART_SCALE 4u
#define PET_ART_COLUMNS 8u
#define PET_ART_ROWS 11u
#define PET_ART_ATLAS_WIDTH (PET_ART_W * PET_ART_SCALE * PET_ART_COLUMNS)
#define PET_ART_ATLAS_BYTES ((size_t)PET_ART_ATLAS_WIDTH * PET_ART_H * PET_ART_SCALE * PET_ART_ROWS * 4u)

typedef uint8_t pet_art_cell[PET_ART_H][PET_ART_W][4];

static inline void pet_art_pixel(pet_art_cell cell, int x, int y, uint32_t rgba) {
    if (x < 0 || x >= PET_ART_W || y < 0 || y >= PET_ART_H) return;
    cell[y][x][0] = (uint8_t)(rgba >> 24);
    cell[y][x][1] = (uint8_t)(rgba >> 16);
    cell[y][x][2] = (uint8_t)(rgba >> 8);
    cell[y][x][3] = (uint8_t)rgba;
}

static inline void pet_art_oval(pet_art_cell cell, int x, int y, int rx, int ry, uint32_t color) {
    if (rx <= 0 || ry <= 0) return;
    int xx = rx * rx, yy = ry * ry;
    for (int v = -ry; v <= ry; ++v)
        for (int u = -rx; u <= rx; ++u)
            if (u*u*yy + v*v*xx <= xx*yy) pet_art_pixel(cell, x+u, y+v, color);
}

static inline void pet_art_rect(pet_art_cell cell, int x, int y, int w, int h, uint32_t color) {
    for (int v = 0; v < h; ++v)
        for (int u = 0; u < w; ++u) pet_art_pixel(cell, x+u, y+v, color);
}

static inline int pet_art_edge(int ax, int ay, int bx, int by, int x, int y) {
    return (bx-ax)*(y-ay) - (by-ay)*(x-ax);
}

static inline void pet_art_triangle(pet_art_cell cell, int ax, int ay, int bx, int by,
    int cx, int cy, uint32_t color) {
    for (int y = 0; y < PET_ART_H; ++y) {
        for (int x = 0; x < PET_ART_W; ++x) {
            int a = pet_art_edge(ax, ay, bx, by, x, y);
            int b = pet_art_edge(bx, by, cx, cy, x, y);
            int c = pet_art_edge(cx, cy, ax, ay, x, y);
            if ((a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0))
                pet_art_pixel(cell, x, y, color);
        }
    }
}

static inline void pet_art_line(pet_art_cell cell, int x, int y, int ex, int ey,
    int radius, uint32_t color) {
    int dx = ex > x ? ex-x : x-ex, dy = ey > y ? ey-y : y-ey;
    int sx = x < ex ? 1 : -1, sy = y < ey ? 1 : -1;
    int err = dx-dy;
    for (;;) {
        if (radius) pet_art_oval(cell, x, y, radius, radius, color);
        else pet_art_pixel(cell, x, y, color);
        if (x == ex && y == ey) break;
        int e = 2*err;
        if (e > -dy) { err -= dy; x += sx; }
        if (e < dx) { err += dx; y += sy; }
    }
}

static inline void pet_art_eye(pet_art_cell cell, int x, int y, int dx, int dy, int closed) {
    const uint32_t ink = UINT32_C(0x563C42FF), pupil = UINT32_C(0x312D3CFF);
    if (closed) {
        pet_art_line(cell, x-3, y, x, y+1, 0, ink);
        pet_art_line(cell, x, y+1, x+3, y, 0, ink);
        return;
    }
    pet_art_oval(cell, x, y, 3, 4, ink);
    pet_art_oval(cell, x, y, 2, 3, UINT32_C(0xAD8176FF));
    // Shift inside the eye mask, never paint outside the eye contour.
    for (int v = -3; v <= 3; ++v) {
        for (int u = -2; u <= 2; ++u) {
            if (u*u*9 + v*v*4 > 36) continue;
            int a = u-dx, b = v-dy;
            if (a*a+b*b <= 4) pet_art_pixel(cell, x+u, y+v, pupil);
            if (a == -1 && b == -1) pet_art_pixel(cell, x+u, y+v, UINT32_C(0xFFF9ECFF));
            if (a == 1 && b == 1) pet_art_pixel(cell, x+u, y+v, UINT32_C(0xDEBDA8FF));
        }
    }
}

/* Rows match animation.zig: idle, right, left, wave, jump, failed,
 * waiting, running, review, then 16 gaze sectors clockwise from up.
 * Idle column 6 is a neutral still for reduced motion. Every cell has
 * a complete pose, including otherwise-unused padding columns. */
static inline void pet_art_draw(pet_art_cell cell, unsigned row, unsigned col) {
    const uint32_t ink = UINT32_C(0x563C42FF), shadow = UINT32_C(0xD5A285FF);
    const uint32_t fur = UINT32_C(0xF3CF9EFF), cream = UINT32_C(0xFFF0D2FF);
    const uint32_t orange = UINT32_C(0xDFA070FF), ear = UINT32_C(0xE69A9DFF);
    const uint32_t blush = UINT32_C(0xF2AA9FFF), scarf_dark = UINT32_C(0x326767FF);
    const uint32_t scarf = UINT32_C(0x60B4A6FF), scarf_light = UINT32_C(0xA6DBBDFF);
    static const int idle[8] = {0,1,1,0,-1,0,0,0};
    static const int jump[8] = {1,-3,-6,-3,1,0,0,0};
    static const int stride[8] = {0,1,0,-1,0,1,0,-1};
    static const int look_x[16] = {0,1,1,2,2,2,1,1,0,-1,-1,-2,-2,-2,-1,-1};
    static const int look_y[16] = {-2,-2,-1,-1,0,1,1,2,2,2,1,1,0,-1,-1,-2};
    memset(cell, 0, sizeof(pet_art_cell));
    int x = 23, y = 23, step = 0, gx = 0, gy = 0;
    int closed = 0, wave = row == 3, sleepy = row == 6, review = row == 8;
    if (row == 0) { y += idle[col]; closed = col == 4; }
    if (row == 1 || row == 2 || row == 7) {
        step = stride[col]; y += step;
        x += row == 1 ? 1 : row == 2 ? -1 : step;
        gx = row == 1 ? 1 : row == 2 ? -1 : step;
    }
    if (row == 3) y += col % 2 ? -1 : 0;
    if (row == 4) y += jump[col];
    if (row == 5) { x += stride[col]; y += 1; gy = 1; closed = col == 3 || col == 4; }
    if (sleepy) { y += 2; closed = 1; }
    if (review) { y += idle[col]; gy = 1; closed = col == 4; }
    if (row >= 9) {
        unsigned sector = (row-9u)*8u+col;
        gx = look_x[sector]; gy = look_y[sector];
    }

    /* A grounded, translucent shadow stays separate during a hop. */
    pet_art_oval(cell, 24, 46, row == 4 && jump[col] < -2 ? 10 : 14, 2,
        UINT32_C(0x563C4238));

    /* Curled tail and small body. The swish is part of the authored pose. */
    int tail_y = y+5+(int)(col % 3);
    pet_art_line(cell, x+9, y+14, x+17, y+13, 4, ink);
    pet_art_line(cell, x+17, y+13, x+18, tail_y, 4, ink);
    pet_art_line(cell, x+18, tail_y, x+16, tail_y-3, 4, ink);
    pet_art_line(cell, x+9, y+14, x+17, y+13, 2, orange);
    pet_art_line(cell, x+17, y+13, x+18, tail_y, 2, fur);
    pet_art_line(cell, x+18, tail_y, x+16, tail_y-3, 2, cream);
    pet_art_oval(cell, x, y+12, 13, 10, ink);
    pet_art_oval(cell, x, y+12, 12, 9, shadow);
    pet_art_oval(cell, x-1, y+10, 10, 8, fur);
    pet_art_oval(cell, x-2, y+14, 7, 6, cream);

    /* Feet alternate on walk/run; ears use a two-tone outlined triangle. */
    pet_art_oval(cell, x-8, y+19+step, 5, 3, ink);
    pet_art_oval(cell, x+7, y+19-step, 5, 3, ink);
    pet_art_oval(cell, x-8, y+18+step, 4, 2, cream);
    pet_art_oval(cell, x+7, y+18-step, 4, 2, cream);
    pet_art_pixel(cell, x-9, y+19+step, shadow);
    pet_art_pixel(cell, x+6, y+19-step, shadow);
    pet_art_triangle(cell, x-13, y-4, x-13, y-16, x-2, y-8, ink);
    pet_art_triangle(cell, x+13, y-4, x+13, y-16, x+2, y-8, ink);
    pet_art_triangle(cell, x-12, y-5, x-12, y-14, x-4, y-7, orange);
    pet_art_triangle(cell, x+12, y-5, x+12, y-14, x+4, y-7, fur);
    pet_art_triangle(cell, x-11, y-7, x-11, y-13, x-6, y-7, ear);
    pet_art_triangle(cell, x+11, y-7, x+11, y-13, x+6, y-7, ear);

    /* Rounded cream face, asymmetric forehead patch and tiny tabby marks. */
    pet_art_oval(cell, x, y, 15, 12, ink);
    pet_art_oval(cell, x, y, 14, 11, shadow);
    pet_art_oval(cell, x, y-1, 13, 10, fur);
    pet_art_oval(cell, x-1, y+2, 12, 7, cream);
    pet_art_oval(cell, x-8, y-6, 5, 3, orange);
    pet_art_line(cell, x-3, y-9, x-2, y-7, 0, shadow);
    pet_art_line(cell, x+1, y-10, x+1, y-8, 0, shadow);
    pet_art_line(cell, x+4, y-9, x+3, y-7, 0, shadow);

    pet_art_eye(cell, x-6, y-1, gx, gy, closed);
    pet_art_eye(cell, x+6, y-1, gx, gy, closed);
    pet_art_oval(cell, x-10, y+4, 3, 1, blush);
    pet_art_oval(cell, x+10, y+4, 3, 1, blush);
    pet_art_pixel(cell, x-1, y+3, ink);
    pet_art_pixel(cell, x, y+3, ink);
    pet_art_pixel(cell, x+1, y+3, ink);
    pet_art_pixel(cell, x, y+4, ink);
    if (row == 4 || wave) {
        pet_art_oval(cell, x, y+6, 2, 2, ink);
        pet_art_pixel(cell, x, y+7, ear);
    } else if (row == 5) {
        pet_art_line(cell, x-2, y+7, x, y+5, 0, ink);
        pet_art_line(cell, x, y+5, x+2, y+7, 0, ink);
    } else {
        pet_art_line(cell, x-2, y+5, x-1, y+6, 0, ink);
        pet_art_line(cell, x-1, y+6, x, y+5, 0, ink);
        pet_art_line(cell, x, y+5, x+1, y+6, 0, ink);
        pet_art_line(cell, x+1, y+6, x+2, y+5, 0, ink);
    }
    pet_art_pixel(cell, x-12, y+2, shadow);
    pet_art_pixel(cell, x+12, y+2, shadow);

    /* Signature sage-green scarf with a small gold bell. */
    pet_art_oval(cell, x, y+11, 10, 3, scarf_dark);
    pet_art_oval(cell, x, y+10, 9, 2, scarf);
    pet_art_line(cell, x+5, y+12, x+7+step, y+17, 3, scarf_dark);
    pet_art_line(cell, x+5, y+12, x+7+step, y+16, 2, scarf);
    pet_art_line(cell, x+5, y+15, x+8+step, y+15, 0, scarf_light);
    pet_art_oval(cell, x-1, y+13, 3, 3, ink);
    pet_art_oval(cell, x-1, y+13, 2, 2, UINT32_C(0xE4B85BFF));
    pet_art_pixel(cell, x-2, y+12, UINT32_C(0xFFF0B1FF));
    pet_art_pixel(cell, x-1, y+14, ink);

    /* Different actions are drawn, rather than recoloring one blob. */
    if (wave) {
        int px = x+14+(int)(col % 2), py = y+2-(int)(col % 2)*4;
        pet_art_line(cell, x+10, y+13, px, py, 3, ink);
        pet_art_line(cell, x+10, y+13, px, py, 2, fur);
        pet_art_oval(cell, px, py, 3, 4, cream);
        pet_art_pixel(cell, px-1, py-1, blush);
        pet_art_pixel(cell, px+1, py-1, blush);
    } else if (review) {
        pet_art_rect(cell, x-8, y+14, 15, 8, ink);
        pet_art_rect(cell, x-7, y+15, 6, 6, UINT32_C(0xE7D3A8FF));
        pet_art_rect(cell, x, y+15, 6, 6, UINT32_C(0xFFF0D2FF));
        pet_art_line(cell, x-6, y+17, x-3, y+17, 0, shadow);
        pet_art_line(cell, x+1, y+17, x+4, y+17, 0, shadow);
        pet_art_oval(cell, x-8, y+18, 2, 2, fur);
        pet_art_oval(cell, x+7, y+18, 2, 2, fur);
    } else if (row == 5) {
        pet_art_triangle(cell, x+15, y-10, x+12, y-5, x+16, y-5, UINT32_C(0x87C8DBFF));
        pet_art_oval(cell, x+14, y-5, 2, 2, UINT32_C(0x87C8DBFF));
    } else if (sleepy && col % 3 != 0) {
        pet_art_line(cell, x+14, y-14, x+18, y-14, 0, scarf_dark);
        pet_art_line(cell, x+18, y-14, x+14, y-10, 0, scarf_dark);
        pet_art_line(cell, x+14, y-10, x+18, y-10, 0, scarf_dark);
    }
}

static inline int pet_art_fill_atlas(uint8_t *atlas, size_t bytes) {
    if (!atlas || bytes != PET_ART_ATLAS_BYTES) return 0;
    pet_art_cell cell;
    for (unsigned r = 0; r < PET_ART_ROWS; ++r) {
        for (unsigned c = 0; c < PET_ART_COLUMNS; ++c) {
            pet_art_draw(cell, r, c);
            for (unsigned y = 0; y < PET_ART_H*PET_ART_SCALE; ++y) {
                uint8_t *dst = atlas + ((size_t)(r*PET_ART_H*PET_ART_SCALE+y) *
                    PET_ART_ATLAS_WIDTH+c*PET_ART_W*PET_ART_SCALE)*4u;
                for (unsigned x = 0; x < PET_ART_W*PET_ART_SCALE; ++x)
                    memcpy(dst+x*4u, cell[y/PET_ART_SCALE][x/PET_ART_SCALE], 4);
            }
        }
    }
    return 1;
}

/* Used by the existing hidden smoke, not by each normal launch. Check
 * complete alpha bounds and representative pose differences. */
static inline int pet_art_check_atlas(const uint8_t *atlas, size_t bytes) {
    if (!atlas || bytes != PET_ART_ATLAS_BYTES) return 0;
    uint32_t signatures[PET_ART_ROWS][PET_ART_COLUMNS] = {{0}};
    for (unsigned r = 0; r < PET_ART_ROWS; ++r) {
        for (unsigned c = 0; c < PET_ART_COLUMNS; ++c) {
            uint32_t hash = UINT32_C(2166136261);
            unsigned opaque = 0;
            for (unsigned y = 0; y < PET_ART_H*PET_ART_SCALE; ++y) {
                for (unsigned x = 0; x < PET_ART_W*PET_ART_SCALE; ++x) {
                    const uint8_t *p = atlas+((size_t)(r*PET_ART_H*PET_ART_SCALE+y)*
                        PET_ART_ATLAS_WIDTH+c*PET_ART_W*PET_ART_SCALE+x)*4u;
                    if ((x == 0 || y == 0 || x+1 == PET_ART_W*PET_ART_SCALE ||
                         y+1 == PET_ART_H*PET_ART_SCALE) && p[3]) return 0;
                    if (p[3] == 255) ++opaque;
                    for (unsigned k = 0; k < 4; ++k) hash = (hash ^ p[k])*UINT32_C(16777619);
                }
            }
            if (opaque < 1000u) return 0;
            signatures[r][c] = hash;
        }
    }
    // Gaze sectors must differ from one another, not just from idle.
    for (unsigned i = 0; i < 16u; ++i)
        for (unsigned j = 0; j < i; ++j)
            if (signatures[9u+i/8u][i%8u] == signatures[9u+j/8u][j%8u]) return 0;
    return signatures[0][0] != signatures[0][4] &&
        signatures[0][0] != signatures[3][0] &&
        signatures[4][0] != signatures[4][2] &&
        signatures[6][0] != signatures[8][0] &&
        signatures[9][0] != signatures[10][0] &&
        signatures[9][4] != signatures[10][4];
}
#endif
