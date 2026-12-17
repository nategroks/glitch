/*
 * wolf.h - the white wolf's run, rest and howl in glitch's image lane.
 *
 * She gallops in from the left across the glyph field, slows in the image
 * lane, turns back toward the field, rears onto her hind legs and howls
 * while a pixel heart blinks above her. Kitty-capable terminals get her in
 * real pixels (scaled by a whole number, so she stays crisp); UTF-8
 * terminals without kitty graphics get her in braille dots at half size.
 *
 * The script is counted in frame ticks, so --speed changes her pace too.
 */
#ifndef GLITCH_WOLF_H
#define GLITCH_WOLF_H

#include <stdint.h>

#include "wolfart.h"

/* Her canvas: the art plus headroom for the heart above her head. */
#define WOLF_HEADROOM (WOLF_HEART_H + 3)
#define WOLF_CANVAS_W WOLF_ART_W
#define WOLF_CANVAS_H (WOLF_ART_H + WOLF_HEADROOM)

enum { WOLF_HEART_NONE = 0, WOLF_HEART_SOLID, WOLF_HEART_PALE };

/* Pixel roles past the art's own: the heart's rim, fill and highlight. */
enum {
    WOLF_ROLE_HEART_RIM = WOLF_ART_COLORS,
    WOLF_ROLE_HEART_FILL,
    WOLF_ROLE_HEART_LIGHT,
    WOLF_ROLES
};

/* One tick of the script. */
typedef struct {
    int rest;   /* 0: a gallop pose (facing right); 1: a rest pose */
    int pose;   /* index into WOLF_ART_RUN or WOLF_ART_REST */
    double at;  /* 0: entering at the stage's left edge; 1: standing on her mark */
    int heart;  /* WOLF_HEART_* */
} WolfShot;

int wolf_script_ticks(void); /* ticks until she holds her last pose */
int wolf_howl_tick(void);    /* the tick the howl starts */

/* The shot for a tick. A tick past the script, or negative, gives the final
 * pose; that pose keeps blinking its heart unless `still` is set. */
void wolf_shot(int tick, int still, WolfShot *s);

/* Canvas pixel (x, y) of a shot: 0 when transparent, otherwise 1 with *rgb
 * set; *role (may be NULL) gets an ART_* role, or one of the WOLF_ROLE_HEART_*
 * roles for the heart. */
int wolf_pixel(const WolfShot *s, int x, int y, uint32_t *rgb, int *role);

/* One braille cell of the stage. */
typedef struct {
    uint8_t bits; /* braille dot bits, 0 when she is not in this cell */
    uint32_t rgb;
} WolfCell;

typedef struct {
    int on;
    int kitty;           /* 1: kitty graphics; 0: braille cells */
    int rows;            /* stage height in cells (the stat rows) */
    int cols;            /* stage width in cells (glyph field + lane) */
    int lane_col;        /* first lane column, 0-based */
    int lane_cols;       /* lane width in cells */
    int top_row;         /* screen row of the stage's top, 1-based */
    int cell_w, cell_h;  /* cell size in pixels (kitty) */
    int scale;           /* screen pixels per art pixel (kitty) */
    uint32_t id_base;    /* kitty image ids for this run */
    uint32_t shown;      /* image id on screen, 0 for none */
    uint64_t uploaded;   /* bit per image slot already sent */
} WolfStage;

/* Set up the stage. `kitty` picks pixels over braille; `seed` keys this run's
 * kitty image ids so an earlier run's final pose on screen is left alone. */
void wolf_stage_init(WolfStage *st, int kitty, int rows, int lane_col, int lane_cols,
                     int top_row, uint32_t seed);

/* Kitty: upload the shot's image if needed, place it, drop the last one. */
void wolf_stage_kitty(WolfStage *st, const WolfShot *s);

/* Braille: fill cells[rows * cols] (row-major) with her dots for the shot. */
void wolf_stage_cells(const WolfStage *st, const WolfShot *s, WolfCell *cells);

/* Kitty: free every uploaded image but the one on screen. */
void wolf_stage_finish(WolfStage *st);

#endif
