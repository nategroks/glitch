/*
 * wolf.c - the white wolf's script and her two renderings: kitty pixels and
 * braille dots. See wolf.h.
 */
#include "wolf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <zlib.h>

/* ---------- the script ---------- */

/* Gallop: two ticks a pose, covering most of the way to her mark. */
#define RUN_TICKS  18
#define RUN_REACH  0.9
/* Her last pose, held with the heart blinking, before the script counts as
 * played out. */
#define HOLD_TICKS 16
#define BLINK_TICKS 4

/* Rest poses in order, with how long each shows. The first two are her
 * slowing down and still carry her the rest of the way to her mark. */
static const struct {
    unsigned char pose, ticks;
} REST_STEPS[] = {
    { 0, 2 }, { 1, 2 },                         /* slowing */
    { 2, 2 }, { 3, 2 },                         /* turning back toward the field */
    { 4, 3 }, { 5, 3 },                         /* standing, growling */
    { 6, 2 }, { 7, 2 }, { 8, 2 }, { 9, 2 }, { 10, 2 }, /* rearing */
    { 11, 3 }, { 12, 3 },                       /* howling */
};
#define REST_STEP_COUNT ((int)(sizeof(REST_STEPS) / sizeof(REST_STEPS[0])))
#define SLOWING_STEPS 2
#define HOWL_POSE 11
#define FINAL_POSE (WOLF_REST_FRAMES - 1)

static int rest_ticks(void) {
    int n = 0;
    for (int i = 0; i < REST_STEP_COUNT; ++i) n += REST_STEPS[i].ticks;
    return n;
}

int wolf_script_ticks(void) {
    return RUN_TICKS + rest_ticks() + HOLD_TICKS;
}

int wolf_howl_tick(void) {
    int t = RUN_TICKS;
    for (int i = 0; i < REST_STEP_COUNT && REST_STEPS[i].pose < HOWL_POSE; ++i) {
        t += REST_STEPS[i].ticks;
    }
    return t;
}

void wolf_shot(int tick, int still, WolfShot *s) {
    memset(s, 0, sizeof(*s));

    if (tick >= 0 && tick < RUN_TICKS) {
        s->rest = 0;
        s->pose = (tick / 2) % WOLF_RUN_FRAMES;
        s->at = RUN_REACH * (double)(tick + 1) / RUN_TICKS;
        return;
    }

    if (tick >= RUN_TICKS) {
        int t = tick - RUN_TICKS;
        int slow_ticks = 0;
        for (int i = 0; i < SLOWING_STEPS; ++i) slow_ticks += REST_STEPS[i].ticks;
        int walked = 0;
        for (int i = 0; i < REST_STEP_COUNT; ++i) {
            if (t < REST_STEPS[i].ticks) {
                s->rest = 1;
                s->pose = REST_STEPS[i].pose;
                if (i < SLOWING_STEPS) {
                    double u = (double)(walked + t + 1) / slow_ticks;
                    s->at = RUN_REACH + (1.0 - RUN_REACH) * u;
                } else {
                    s->at = 1.0;
                }
                s->heart = s->pose >= HOWL_POSE ? WOLF_HEART_SOLID : WOLF_HEART_NONE;
                return;
            }
            t -= REST_STEPS[i].ticks;
            walked += REST_STEPS[i].ticks;
        }
        /* holding the last pose: the heart blinks between its two looks */
        s->rest = 1;
        s->pose = FINAL_POSE;
        s->at = 1.0;
        s->heart = (still || (t / BLINK_TICKS) % 2 == 0) ? WOLF_HEART_SOLID : WOLF_HEART_PALE;
        return;
    }

    /* negative: straight to the final pose */
    s->rest = 1;
    s->pose = FINAL_POSE;
    s->at = 1.0;
    s->heart = WOLF_HEART_SOLID;
}

/* ---------- pixels ---------- */

static const char *art_row(const WolfShot *s, int y) {
    if (y < 0 || y >= WOLF_ART_H) return NULL;
    if (s->rest) {
        int p = s->pose < 0 ? 0 : s->pose >= WOLF_REST_FRAMES ? WOLF_REST_FRAMES - 1 : s->pose;
        return WOLF_ART_REST[p][y];
    }
    int p = s->pose < 0 ? 0 : s->pose % WOLF_RUN_FRAMES;
    return WOLF_ART_RUN[p][y];
}

/* Where the heart sits: centred over her head in the final pose, its point a
 * couple of pixels above her highest pixel. Canvas coordinates. */
static void heart_anchor(int *hx, int *hy) {
    static int done = 0, ax = 0, ay = 0;

    if (!done) {
        const char *const *rows = WOLF_ART_REST[FINAL_POSE];
        int top = -1;
        for (int y = 0; y < WOLF_ART_H && top < 0; ++y) {
            for (int x = 0; x < WOLF_ART_W; ++x) {
                if (rows[y][x] != '.') {
                    top = y;
                    break;
                }
            }
        }
        if (top < 0) top = 0;
        long sum = 0, n = 0;
        for (int y = top; y < top + 6 && y < WOLF_ART_H; ++y) {
            for (int x = 0; x < WOLF_ART_W; ++x) {
                if (rows[y][x] != '.') {
                    sum += x;
                    n++;
                }
            }
        }
        int cx = n ? (int)(sum / n) : WOLF_ART_W / 2;
        ax = cx - WOLF_HEART_W / 2;
        if (ax < 0) ax = 0;
        if (ax > WOLF_CANVAS_W - WOLF_HEART_W) ax = WOLF_CANVAS_W - WOLF_HEART_W;
        ay = WOLF_HEADROOM + top - 2 - WOLF_HEART_H;
        if (ay < 0) ay = 0;
        done = 1;
    }
    *hx = ax;
    *hy = ay;
}

static int heart_pixel(const WolfShot *s, int x, int y, uint32_t *rgb, int *role) {
    if (s->heart == WOLF_HEART_NONE) return 0;
    int hx, hy;
    heart_anchor(&hx, &hy);
    x -= hx;
    y -= hy;
    if (x < 0 || y < 0 || x >= WOLF_HEART_W || y >= WOLF_HEART_H) return 0;

    int r;
    switch (WOLF_HEART[y][x]) {
        case 'R': r = WOLF_ROLE_HEART_RIM; break;
        case 'F': r = WOLF_ROLE_HEART_FILL; break;
        case 'H': r = WOLF_ROLE_HEART_LIGHT; break;
        default: return 0;
    }
    /* the scan-lined look: every other row of the inside goes rim-coloured */
    if (s->heart == WOLF_HEART_PALE && r != WOLF_ROLE_HEART_RIM && (y % 2) == 1) {
        r = WOLF_ROLE_HEART_RIM;
    }
    *rgb = WOLF_HEART_RGB[r - WOLF_ROLE_HEART_RIM + 1];
    if (role) *role = r;
    return 1;
}

int wolf_pixel(const WolfShot *s, int x, int y, uint32_t *rgb, int *role) {
    if (x < 0 || y < 0 || x >= WOLF_CANVAS_W || y >= WOLF_CANVAS_H) return 0;
    if (heart_pixel(s, x, y, rgb, role)) return 1;

    const char *row = art_row(s, y - WOLF_HEADROOM);
    if (!row) return 0;
    char c = row[x];
    if (c < '1' || c > '0' + WOLF_ART_COLORS - 1) return 0;
    int r = c - '0';
    *rgb = WOLF_ART_RGB[r];
    if (role) *role = r;
    return 1;
}

/* ---------- the stage ---------- */

void wolf_stage_init(WolfStage *st, int kitty, int rows, int lane_col, int lane_cols,
                     int top_row, uint32_t seed) {
    memset(st, 0, sizeof(*st));
    st->on = 1;
    st->kitty = kitty;
    st->rows = rows < 1 ? 1 : rows;
    st->lane_col = lane_col < 0 ? 0 : lane_col;
    st->lane_cols = lane_cols < 1 ? 1 : lane_cols;
    st->cols = st->lane_col + st->lane_cols;
    st->top_row = top_row < 1 ? 1 : top_row;

    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col && ws.ws_row &&
        ws.ws_xpixel >= ws.ws_col * 2 && ws.ws_ypixel >= ws.ws_row * 4) {
        st->cell_w = ws.ws_xpixel / ws.ws_col;
        st->cell_h = ws.ws_ypixel / ws.ws_row;
    } else {
        st->cell_w = 10; /* a common cell size; only her placement depends on it */
        st->cell_h = 20;
    }

    /* the largest whole scale that keeps her inside the lane */
    int by_h = (st->rows * st->cell_h * 92 / 100) / WOLF_CANVAS_H;
    int by_w = (st->lane_cols * st->cell_w) / WOLF_CANVAS_W;
    st->scale = by_h < by_w ? by_h : by_w;
    if (st->scale < 1) st->scale = 1;

    /* 48 slots per run; keep ids well clear of the small ones apps pick */
    st->id_base = 0x10000000u + (seed & 0x00ffffffu) * 64u;
}

/* Left edge on the stage in its own units (pixels or dots), given her width
 * and the size of one cell in those units. */
static int stage_left(const WolfStage *st, const WolfShot *s, int width, int cell) {
    int mark = st->lane_col * cell + (st->lane_cols * cell - width) / 2;
    int start = -(width * 3) / 4;
    double at = s->at < 0 ? 0 : s->at > 1 ? 1 : s->at;
    return start + (int)((mark - start) * at + 0.5);
}

static int image_slot(const WolfShot *s) {
    if (!s->rest) return s->pose % WOLF_RUN_FRAMES;                  /* 0..5 */
    return WOLF_RUN_FRAMES + s->pose * 3 + s->heart;                 /* 6..47 */
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* Send `len` bytes as a kitty graphics transmission, 4096 base64 bytes a chunk. */
static void kitty_send(const char *keys, const unsigned char *data, size_t len) {
    char chunk[4096 + 4];
    size_t i = 0;
    int first = 1;

    while (first || i < len) {
        size_t n = 0;
        while (i < len && n + 4 <= 4096) {
            size_t rem = len - i;
            unsigned v = (unsigned)data[i] << 16;
            if (rem > 1) v |= (unsigned)data[i + 1] << 8;
            if (rem > 2) v |= data[i + 2];
            chunk[n++] = B64[(v >> 18) & 63];
            chunk[n++] = B64[(v >> 12) & 63];
            chunk[n++] = rem > 1 ? B64[(v >> 6) & 63] : '=';
            chunk[n++] = rem > 2 ? B64[v & 63] : '=';
            i += rem > 3 ? 3 : rem;
        }
        int more = i < len;
        if (first) {
            printf("\033_G%s,m=%d;%.*s\033\\", keys, more, (int)n, chunk);
            first = 0;
        } else {
            printf("\033_Gm=%d;%.*s\033\\", more, (int)n, chunk);
        }
    }
}

/* Draw the shot at the stage's scale and send it as image `id`. */
static int kitty_upload(const WolfStage *st, const WolfShot *s, uint32_t id) {
    int k = st->scale;
    int w = WOLF_CANVAS_W * k, h = WOLF_CANVAS_H * k;
    size_t raw_len = (size_t)w * (size_t)h * 4u;
    unsigned char *raw = calloc(raw_len, 1);
    if (!raw) return 0;

    for (int y = 0; y < WOLF_CANVAS_H; ++y) {
        for (int x = 0; x < WOLF_CANVAS_W; ++x) {
            uint32_t rgb;
            if (!wolf_pixel(s, x, y, &rgb, NULL)) continue;
            for (int dy = 0; dy < k; ++dy) {
                unsigned char *p = raw + ((size_t)(y * k + dy) * (size_t)w + (size_t)x * (size_t)k) * 4u;
                for (int dx = 0; dx < k; ++dx, p += 4) {
                    p[0] = (unsigned char)(rgb >> 16);
                    p[1] = (unsigned char)(rgb >> 8);
                    p[2] = (unsigned char)rgb;
                    p[3] = 255;
                }
            }
        }
    }

    uLongf zlen = compressBound((uLong)raw_len);
    unsigned char *z = malloc(zlen);
    if (!z || compress2(z, &zlen, raw, (uLong)raw_len, 6) != Z_OK) {
        free(z);
        free(raw);
        return 0;
    }
    free(raw);

    char keys[96];
    snprintf(keys, sizeof(keys), "a=t,f=32,o=z,s=%d,v=%d,i=%u,q=2", w, h, id);
    kitty_send(keys, z, (size_t)zlen);
    free(z);
    return 1;
}

void wolf_stage_kitty(WolfStage *st, const WolfShot *s) {
    if (!st->on || !st->kitty) return;

    int slot = image_slot(s);
    uint32_t id = st->id_base + (uint32_t)slot;
    if (!(st->uploaded & (1ull << slot))) {
        if (!kitty_upload(st, s, id)) return;
        st->uploaded |= 1ull << slot;
    }

    int k = st->scale, cw = st->cell_w, ch = st->cell_h;
    int w = WOLF_CANVAS_W * k, h = WOLF_CANVAS_H * k;
    int left = stage_left(st, s, w, cw);
    int top = st->rows * ch - h; /* she stands on the stage's floor */

    int sx = 0, sy = 0, sw = 0, sh = 0;
    if (left < 0) {
        sx = -left;
        sw = w - sx;
        left = 0;
    }
    if (top < 0) {
        sy = -top;
        sh = h - sy;
        top = 0;
    }
    if (sw < 0 || sh < 0 || (sx && sw == 0) || (sy && sh == 0)) return;

    printf("\033[s\033[%d;%dH", st->top_row + top / ch, 1 + left / cw);
    printf("\033_Ga=p,i=%u,p=1,X=%d,Y=%d,x=%d,y=%d,w=%d,h=%d,z=2,C=1,q=2\033\\",
           id, left % cw, top % ch, sx, sy, sw, sh);
    if (st->shown && st->shown != id) {
        printf("\033_Ga=d,d=i,i=%u,p=1,q=2\033\\", st->shown);
    }
    printf("\033[u");
    st->shown = id;
}

void wolf_stage_finish(WolfStage *st) {
    if (!st->on || !st->kitty) return;
    for (int slot = 0; slot < 64; ++slot) {
        if (!(st->uploaded & (1ull << slot))) continue;
        uint32_t id = st->id_base + (uint32_t)slot;
        if (id == st->shown) continue;
        printf("\033_Ga=d,d=I,i=%u,q=2\033\\", id);
    }
    st->uploaded = 0;
    fflush(stdout);
}

/* Braille dot bit for dot (dx, dy) of a cell. */
static uint8_t dot_bit(int dx, int dy) {
    static const uint8_t bits[4][2] = { { 0x01, 0x08 }, { 0x02, 0x10 }, { 0x04, 0x20 }, { 0x40, 0x80 } };
    return bits[dy][dx];
}

void wolf_stage_cells(const WolfStage *st, const WolfShot *s, WolfCell *cells) {
    int ncells = st->rows * st->cols;
    memset(cells, 0, sizeof(*cells) * (size_t)ncells);
    if (!st->on || st->kitty) return;

    /* per-cell vote over the roles of the dots she puts there */
    unsigned char *votes = calloc((size_t)ncells * WOLF_ROLES, 1);
    if (!votes) return;

    /* her body at half size: one dot per 2x2 block of art pixels, lit when
     * most of the block is fur (her dark line work reads as gaps in dots) */
    const int dw = (WOLF_CANVAS_W + 1) / 2, dh = (WOLF_CANVAS_H + 1) / 2;
    int left = stage_left(st, s, dw, 2);
    int top = st->rows * 4 - dh;
    WolfShot body = *s;
    body.heart = WOLF_HEART_NONE;

    for (int wy = 0; wy < dh; ++wy) {
        int y = top + wy;
        if (y < 0 || y >= st->rows * 4) continue;
        for (int wx = 0; wx < dw; ++wx) {
            int x = left + wx;
            if (x < 0 || x >= st->cols * 2) continue;
            int count[WOLF_ROLES] = { 0 };
            int lit = 0, best = 0;
            for (int by = 0; by < 2; ++by) {
                for (int bx = 0; bx < 2; ++bx) {
                    uint32_t rgb;
                    int role;
                    if (!wolf_pixel(&body, wx * 2 + bx, wy * 2 + by, &rgb, &role)) continue;
                    if (role == ART_DARK) continue;
                    lit++;
                    count[role]++;
                    if (count[role] > count[best]) best = role;
                }
            }
            if (lit < 2) continue;
            int ci = (y / 4) * st->cols + x / 2;
            cells[ci].bits |= dot_bit(x % 2, y % 4);
            if (votes[ci * WOLF_ROLES + best] < 255) votes[ci * WOLF_ROLES + best]++;
        }
    }

    for (int ci = 0; ci < ncells; ++ci) {
        if (!cells[ci].bits) continue;
        int best = 1;
        for (int r = 1; r < WOLF_ART_COLORS; ++r) {
            if (votes[ci * WOLF_ROLES + r] > votes[ci * WOLF_ROLES + best]) best = r;
        }
        cells[ci].rgb = WOLF_ART_RGB[best];
    }
    free(votes);

    /* the heart at full size, so it still reads as a heart in dots; its
     * point sits where the half-size heart's point would */
    if (s->heart != WOLF_HEART_NONE) {
        int hx, hy;
        heart_anchor(&hx, &hy);
        int cx = left + (hx + WOLF_HEART_W / 2) / 2;
        int bottom = top + (hy + WOLF_HEART_H) / 2;
        int x0 = cx - WOLF_HEART_W / 2, y0 = bottom - WOLF_HEART_H;
        uint32_t rgb = s->heart == WOLF_HEART_PALE ? WOLF_HEART_RGB[1] : WOLF_HEART_RGB[2];
        for (int j = 0; j < WOLF_HEART_H; ++j) {
            int y = y0 + j;
            if (y < 0 || y >= st->rows * 4) continue;
            for (int i = 0; i < WOLF_HEART_W; ++i) {
                int x = x0 + i;
                if (x < 0 || x >= st->cols * 2 || WOLF_HEART[j][i] == '.') continue;
                int ci = (y / 4) * st->cols + x / 2;
                cells[ci].bits |= dot_bit(x % 2, y % 4);
                cells[ci].rgb = rgb;
            }
        }
    }
}
