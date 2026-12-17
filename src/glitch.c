/*
 * glitch 1.5
 * animated fork of sxl 1.1 by stx4
 *
 * Original project: sxl (MIT-licensed)
 * This modified version is also released under the MIT license.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/utsname.h>
#include <sys/sysinfo.h>
#include <time.h>
#include <stdint.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/statvfs.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <math.h>
#include <ctype.h>
#include <limits.h>
#include <signal.h>

#ifndef MINIMAL_BUILD
#include <curl/curl.h>
#endif

#define XXH_INLINE_ALL
#include "xxhash.h"
#include "img.h"
#include "wolf.h"

#include "colors.h"
#include "shape.h"   /* kept for future use (sprites / logos) */

#define GLITCH_VERSION "1.5"
#define FRAMES         1
#define LINES          10
#define MAX_STATS      14
#define SHAPE_COLS     12   /* left glyph field */
#define JITTER_PCT     20
#define FRAME_TOP_ROW  1    /* first content row (1-based) after leading newline */
#define IMG_PAD_LEFT   0
#define IMG_PAD_RIGHT  0
#define IMG_COL        ((SHAPE_COLS - IMG_DRAW_WIDTH) / 2)  /* center over banner */
#define IMG_ROW        0    /* row (0-based), align with banner top */
#define IMG_WIDTH      17   /* image width in cells */
#define IMG_DRAW_WIDTH 18   /* nominal kitty render width (cells) */
#define IMG_PAD        1   /* padding on both sides of image lane */
#define IMG_DRAW_HEIGHT 5  /* nominal kitty render height (cells) */
#define IMG_DRAW_SHIFT 0    /* no extra shift */
#define IMG_GAP        0   /* base gap; actual gap computed at runtime */
#define ENTROPY_TARGET_BYTES 4096
#define ENTROPY_ADD_BYTES    512

#define MASK_RECT     0
#define MASK_ELLIPSE  1
#define MASK_DIAMOND  2
#define MASK_TRI_UP   3
#define MASK_TRI_DOWN 4
#define MASK_TRI_LEFT 5
#define MASK_TRI_RIGHT 6
#define MASK_TRAP_UP  7
#define MASK_TRAP_DOWN 8
#define MASK_TRAP_LEFT 9
#define MASK_TRAP_RIGHT 10
#define MASK_HOURGLASS 11
#define MASK_HEX      12
#define MASK_OCT      13
#define MASK_CHEV_UP  14
#define MASK_CHEV_DOWN 15
#define MASK_CHEV_LEFT 16
#define MASK_CHEV_RIGHT 17
#define MASK_WAVE     18
#define MASK_NOTCH_TOP 19
#define MASK_NOTCH_BOTTOM 20
#define MASK_PILL     21
#define MASK_STAIRS_UP 22
#define MASK_STAIRS_DOWN 23
#define MASK_CROSS    24
#define MASK_HASH     25
#define MASK_JELLY    26
#define MASK_SPIRAL_SHELL 27
#define MASK_SWORD    28
#define MASK_XMARK    29
#define MASK_DOLLAR   30
#define MASK_COUNT    31

#define COLOR_CODE_LEN 32

static char g_bg_codes[4][COLOR_CODE_LEN];
static char g_fg_codes[5][COLOR_CODE_LEN]; /* DIS, KER, UPT, MEM, PIPE */
static char g_palette_source[1024];
static const char *g_bg_defaults[4] = { BG1, BG2, BG3, BG4 };
static const char *g_fg_defaults[5] = { FG_DIS, FG_KER, FG_UPT, FG_MEM, FG_PIPE };
static size_t g_entropy_current = 0;
static char g_color_config_path[512];
static int g_color_config_set = 0; /* COLOR_CONFIG named the palette file */
static int g_fast_mode = 0;
static int g_net_stats_enabled = 1;
static int g_allow_any_variant = 0;

static const char *bg_code(int idx) {
    if (idx < 0 || idx >= 4) return "";
    return g_bg_codes[idx][0] ? g_bg_codes[idx] : g_bg_defaults[idx];
}

static const char *fg_code(int idx) {
    if (idx < 0 || idx >= 5) return "";
    return g_fg_codes[idx][0] ? g_fg_codes[idx] : g_fg_defaults[idx];
}

static int readable_png(const char *path);
static void read_ip_addr(char *out, size_t out_sz);
static void read_ip4(char *out, size_t out_sz);
static void read_ip6(char *out, size_t out_sz);
static void read_public_ip(int use_v6, char *out, size_t out_sz);
static void read_dns_servers(char *out, size_t out_sz);
static void read_ntp_status(char *out, size_t out_sz);
static void read_fs_usage(char *out, size_t out_sz);
static void read_disk_usage(char *out, size_t out_sz);
static void read_open_ports(char *out, size_t out_sz);

/* Kernel randomness: getrandom(2), retried on EINTR and short reads.
 * Returns 0 when all len bytes were filled, -1 otherwise. */
static int kernel_random(void *buf, size_t len) {
    unsigned char *b = (unsigned char *)buf;
    while (len > 0) {
        size_t want = len > 256 ? 256 : len;
        ssize_t n = getrandom(b, want, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        b += n;
        len -= (size_t)n;
    }
    return 0;
}

static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;

static void rng_seed(uint64_t seed) {
    if (seed == 0) seed = 0xfeedbeefcafef00dULL;
    rng_state ^= seed;
    rng_state ^= rng_state >> 12;
    rng_state ^= rng_state << 25;
    rng_state ^= rng_state >> 27;
}

static uint32_t rng_u32(void) {
    uint64_t x = rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return (uint32_t)((x * 0x2545F4914F6CDD1DULL) >> 32);
}

static int rng_range(int max) {
    if (max <= 0) return 0;
    return (int)(rng_u32() % (uint32_t)max);
}

/* Randomness for the animation only (noise, automaton seeds): kernel bytes
 * when available, else the xorshift generator. Never use it for secrets. */
static void get_random_bytes(void *buf, size_t len) {
    if (kernel_random(buf, len) != 0) {
        unsigned char *b = (unsigned char *)buf;
        for (size_t i = 0; i < len; ++i) b[i] = (unsigned char)(rng_u32() & 0xFF);
    }
}

/* Randomness for secrets (entropy, passphrases, keyfiles): kernel bytes or
 * nothing. There is no fallback; the caller exits with an error instead. */
static int secret_random_bytes(void *buf, size_t len) {
    if (kernel_random(buf, len) == 0) return 0;
    fprintf(stderr, "glitch: no kernel randomness (getrandom: %s); refusing to make secrets\n",
            strerror(errno));
    return -1;
}

static int write_all(int fd, const void *buf, size_t len) {
    const unsigned char *b = (const unsigned char *)buf;
    while (len > 0) {
        ssize_t n = write(fd, b, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        b += n;
        len -= (size_t)n;
    }
    return 0;
}

/* Ends a secret-printing subcommand: 0 when stdout took every byte. */
static int finish_stdout(void) {
    if (fflush(stdout) != 0 || ferror(stdout)) {
        fprintf(stderr, "glitch: write to stdout failed: %s\n", strerror(errno));
        return 1;
    }
    return 0;
}

static int gen_entropy_bytes(size_t len) {
    unsigned char tmp[4096];
    while (len > 0) {
        size_t chunk = (len > sizeof(tmp)) ? sizeof(tmp) : len;
        if (secret_random_bytes(tmp, chunk) != 0) return 1;
        if (fwrite(tmp, 1, chunk, stdout) != chunk) break;
        len -= chunk;
    }
    explicit_bzero(tmp, sizeof(tmp));
    return finish_stdout();
}

/* Characters drawn without modulo bias: bytes at or above the largest
 * multiple of the alphabet size are thrown away and redrawn. */
static int gen_passphrase(int len) {
    static const char alphabet[] =
        "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789!@#$%^&*?-_=+:/";
    const unsigned a_len = (unsigned)(sizeof(alphabet) - 1);
    const unsigned limit = 256u - (256u % a_len);
    char out[128];
    unsigned char pool[64];
    size_t used = sizeof(pool);
    if (len < 1) len = 1;
    if (len > (int)sizeof(out) - 1) len = (int)sizeof(out) - 1;
    for (int i = 0; i < len;) {
        if (used == sizeof(pool)) {
            if (secret_random_bytes(pool, sizeof(pool)) != 0) return 1;
            used = 0;
        }
        unsigned v = pool[used++];
        if (v >= limit) continue;
        out[i++] = alphabet[v % a_len];
    }
    out[len] = '\n';
    fwrite(out, 1, (size_t)len + 1, stdout);
    explicit_bzero(pool, sizeof(pool));
    explicit_bzero(out, sizeof(out));
    return finish_stdout();
}

/* Writes len fresh secret bytes to path, readable by the owner only:
 * a new temp file (O_EXCL, never through a symlink), fsynced, then renamed
 * over path. Returns 0 on success. */
static int write_entropy_file(const char *path, size_t len) {
    char tmp_path[1024];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.%ld.tmp", path, (long)getpid());
    if (n < 0 || (size_t)n >= sizeof(tmp_path)) return -1;
    unsigned char *buf = (unsigned char *)malloc(len ? len : 1);
    if (!buf) return -1;
    int rc = -1;
    if (secret_random_bytes(buf, len) == 0) {
        int fd = open(tmp_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0) {
            int ok = write_all(fd, buf, len) == 0 && fsync(fd) == 0;
            if (close(fd) != 0) ok = 0;
            if (ok && rename(tmp_path, path) == 0) rc = 0;
            else unlink(tmp_path);
        }
    }
    explicit_bzero(buf, len);
    free(buf);
    return rc;
}

static int entropy_cache(const char *home, size_t len) {
    char dir[1024], path[1100];
    int n = snprintf(dir, sizeof(dir), "%s/.config/glitch", home);
    if (n < 0 || (size_t)n >= sizeof(dir)) return 1;
    snprintf(path, sizeof(path), "%s/entropy.bin", dir);
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) {
        fprintf(stderr, "glitch: cannot create %s: %s\n", dir, strerror(errno));
        return 1;
    }

    struct stat st;
    int need_refresh = 1;
    if (lstat(path, &st) == 0) {
        time_t now = time(NULL);
        if (S_ISREG(st.st_mode) && st.st_uid == getuid() && (st.st_mode & 077) == 0 &&
            st.st_size == (off_t)len && (now - st.st_mtime) < (time_t)(30 * 24 * 3600)) {
            need_refresh = 0;
        }
    }
    if (need_refresh && write_entropy_file(path, len) != 0) {
        fprintf(stderr, "glitch: cannot write %s: %s\n", path, strerror(errno));
        return 1;
    }

    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "glitch: cannot read %s: %s\n", path, strerror(errno));
        return 1;
    }
    unsigned char buf[4096];
    size_t remaining = len;
    while (remaining > 0) {
        size_t chunk = remaining > sizeof(buf) ? sizeof(buf) : remaining;
        ssize_t got = read(fd, buf, chunk);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        fwrite(buf, 1, (size_t)got, stdout);
        remaining -= (size_t)got;
    }
    close(fd);
    explicit_bzero(buf, sizeof(buf));
    if (remaining > 0) {
        fprintf(stderr, "glitch: %s is shorter than expected\n", path);
        return 1;
    }
    return finish_stdout();
}

static size_t update_entropy_progress(const char *home, size_t add_bytes, size_t target_bytes) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/.config/glitch/entropy.progress", home);
    time_t now = time(NULL);
    size_t current = 0;
    struct stat st;
    if (stat(path, &st) == 0) {
        double age = difftime(now, st.st_mtime);
        if (age < 30.0 * 24 * 3600) {
            FILE *f = fopen(path, "r");
            if (f) {
                if (fscanf(f, "%zu", &current) != 1) {
                    current = 0;
                }
                fclose(f);
            }
        }
    }

    current += add_bytes;
    if (current >= target_bytes) {
        current = 0;
    }

    char tmp[1024];
    size_t needed = strlen(path) + 4;
    if (needed >= sizeof(tmp)) return current;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (f) {
        fprintf(f, "%zu\n", current);
        fclose(f);
        rename(tmp, path);
    }
    return current;
}

static void format_entropy_bar(char *out, size_t out_sz, size_t current, size_t target) {
    if (target == 0) {
        snprintf(out, out_sz, "n/a");
        return;
    }
    double pct = (double)current / (double)target;
    if (pct > 1.0) pct = 1.0;
    int bars = (int)(pct * 10.0 + 0.5);
    if (bars > 10) bars = 10;
    char bar[16];
    int idx = 0;
    bar[idx++] = '[';
    for (int i = 0; i < 10; ++i) {
        bar[idx++] = (i < bars) ? '#' : '-';
    }
    bar[idx++] = ']';
    bar[idx] = '\0';
    double kb = (double)current / 1024.0;
    double kb_target = (double)target / 1024.0;
    snprintf(out, out_sz, "%s %.1f/%.1f KiB", bar, kb, kb_target);
}

/* The wolf's braille cells over the lane; defined with the field printer. */
static void put_braille(uint8_t bits);
static void put_fg_rgb(uint32_t rgb);

/* The image lane: a disc of the row's colour, the stage for the PNG and the
 * wolf. `wolf` (wolf_n cells, may be NULL) is her braille in this row. */
static void
print_img_gap_line(int palette_idx, int row, int total_rows, int width, int lane,
                   const WolfCell *wolf, int wolf_n)
{
	int radius, cx, cy, dy, dy2, x, inside;
	const char *color;

	if (width <= 0) {
		return;
	}
	if (!lane) {
		printf("%*s", width, "");
		return;
	}

	radius = (width < total_rows ? width : total_rows) / 2;
	cx = width / 2;
	cy = total_rows / 2;
	dy = (row - cy);
	dy2 = dy * dy;
	color = bg_code(palette_idx);

	for (x = 0; x < width; ++x) {
		int dx = x - cx;
		const WolfCell *w = (wolf && x < wolf_n && wolf[x].bits) ? &wolf[x] : NULL;
		inside = (dx * dx + dy2) <= (radius * radius);
		if (inside && color && *color) {
			printf("%s", color);
		}
		if (w) {
			put_fg_rgb(w->rgb);
			put_braille(w->bits);
		} else {
			putchar(' ');
		}
		if ((inside && color && *color) || w) {
			printf(F_RESET);
		}
	}
}


static int hex_to_rgb_triplet(const char *hex, int *r, int *g, int *b) {
    if (!hex || strlen(hex) < 7 || hex[0] != '#') return 0;
    char buf[3] = {0};

    buf[0] = hex[1]; buf[1] = hex[2];
    *r = (int)strtol(buf, NULL, 16);

    buf[0] = hex[3]; buf[1] = hex[4];
    *g = (int)strtol(buf, NULL, 16);

    buf[0] = hex[5]; buf[1] = hex[6];
    *b = (int)strtol(buf, NULL, 16);

    return 1;
}

static void make_color_code(char *out, size_t out_size, int is_bg, int r, int g, int b) {
    snprintf(out, out_size, "\033[%d;2;%d;%d;%dm", is_bg ? 48 : 38, r, g, b);
}

static void clear_palette(void) {
    for (int i = 0; i < 4; ++i) {
        g_bg_codes[i][0] = '\0';
    }
    for (int i = 0; i < 5; ++i) {
        g_fg_codes[i][0] = '\0';
    }
    g_palette_source[0] = '\0';
}

static void bg_to_fg(const char *bg, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!bg || !*bg) return;
    if (strncmp(bg, "\033[48;", 6) == 0) {
        snprintf(out, out_sz, "\033[38;%s", bg + 6);
    }
}

static const char *color_config_path(char *buf, size_t buf_sz) {
    if (g_color_config_path[0]) {
        return g_color_config_path;
    }
    const char *home = getenv("HOME");
    if (!home || !*home || !buf || buf_sz == 0) return NULL;
    snprintf(buf, buf_sz, "%s/.config/glitch/color.config", home);
    return buf;
}

typedef struct {
    char key[16];
    char label[8];
    char value[128];
} StatEntry;

typedef struct {
    int net_images;
	int fetch_count;
	int fetch_max;
	char fetch_source[32];
	char local_dir[512];
	int stats_count;
	char stats_keys[MAX_STATS][32];
	char image_url[512];
	int fast;
	int net_stats;
	char ca[32];
	int wolf;   /* 1: the wolf runs (default) */
	int dots;   /* 1: braille-dot field, 0: glyphs, -1: by locale */
} AppConfig;

static const char *default_variant_dir(char *buf, size_t buf_size);

static void apply_palette_entry(const char *key, const char *val) {
    int r, g, b;
    if (!key || !val) return;
    if (!hex_to_rgb_triplet(val, &r, &g, &b)) return;

    if (strcmp(key, "BG1") == 0) {
        make_color_code(g_bg_codes[0], sizeof(g_bg_codes[0]), 1, r, g, b);
    } else if (strcmp(key, "BG2") == 0) {
        make_color_code(g_bg_codes[1], sizeof(g_bg_codes[1]), 1, r, g, b);
    } else if (strcmp(key, "BG3") == 0) {
        make_color_code(g_bg_codes[2], sizeof(g_bg_codes[2]), 1, r, g, b);
    } else if (strcmp(key, "BG4") == 0) {
        make_color_code(g_bg_codes[3], sizeof(g_bg_codes[3]), 1, r, g, b);
    } else if (strcmp(key, "FG_DIS") == 0) {
        make_color_code(g_fg_codes[0], sizeof(g_fg_codes[0]), 0, r, g, b);
    } else if (strcmp(key, "FG_KER") == 0) {
        make_color_code(g_fg_codes[1], sizeof(g_fg_codes[1]), 0, r, g, b);
    } else if (strcmp(key, "FG_UPT") == 0) {
        make_color_code(g_fg_codes[2], sizeof(g_fg_codes[2]), 0, r, g, b);
    } else if (strcmp(key, "FG_MEM") == 0) {
        make_color_code(g_fg_codes[3], sizeof(g_fg_codes[3]), 0, r, g, b);
    } else if (strcmp(key, "FG_PIPE") == 0) {
        make_color_code(g_fg_codes[4], sizeof(g_fg_codes[4]), 0, r, g, b);
    } else if (strcmp(key, "PRIMARY") == 0) {
        snprintf(g_palette_source, sizeof(g_palette_source), "%s", val);
    }
}

static int load_palette_from_config(void) {
    char path_buf[512];
    const char *path = color_config_path(path_buf, sizeof(path_buf));
    if (!path || !*path) return 0;

    FILE *f = fopen(path, "r");
    if (!f) return 0;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        char *nl = strchr(val, '\n');
        if (nl) *nl = '\0';
        apply_palette_entry(key, val);
    }

    fclose(f);
    return 1;
}

static double lum_rgb(int r, int g, int b)
{
	double rf = r / 255.0;
	double gf = g / 255.0;
	double bf = b / 255.0;
	double fr = (rf <= 0.03928) ? rf / 12.92 : pow((rf + 0.055) / 1.055, 2.4);
	double fg = (gf <= 0.03928) ? gf / 12.92 : pow((gf + 0.055) / 1.055, 2.4);
	double fb = (bf <= 0.03928) ? bf / 12.92 : pow((bf + 0.055) / 1.055, 2.4);

	return 0.2126 * fr + 0.7152 * fg + 0.0722 * fb;
}

static void mix_rgb(int r1, int g1, int b1, int r2, int g2, int b2, double t,
		    int *or_, int *og, int *ob)
{
	*or_ = (int)round(r1 * (1.0 - t) + r2 * t);
	*og  = (int)round(g1 * (1.0 - t) + g2 * t);
	*ob  = (int)round(b1 * (1.0 - t) + b2 * t);
}

static void rgb_to_hex(int r, int g, int b, char *out, size_t out_sz)
{
	snprintf(out, out_sz, "#%02x%02x%02x", r, g, b);
}

static int sample_palette_from_rgba(const unsigned char *rgba, int w, int h,
				    uint32_t out_bg[4])
{
	struct Bucket {
		uint64_t sum_r, sum_g, sum_b, count;
	};
	struct Pick {
		uint32_t color;
		uint64_t count;
		double lum;
	};
	struct Bucket buckets[4096];
	struct Pick picks[4];
	int stride, max_dim, x, y, i, j, k, key;
	const unsigned char *row, *p;
	uint64_t cnt;
	int r, g, b;
	double l;

	if (!rgba || w <= 0 || h <= 0)
		return 0;

	memset(buckets, 0, sizeof(buckets));

	stride = 1;
	max_dim = (w > h) ? w : h;
	if (max_dim > 96) {
		stride = max_dim / 96;
		if (stride < 1)
			stride = 1;
	}

	for (y = 0; y < h; y += stride) {
		row = rgba + (size_t)y * w * 4;
		for (x = 0; x < w; x += stride) {
			p = row + (size_t)x * 4;
			if (p[3] < 10)
				continue;
			r = p[0];
			g = p[1];
			b = p[2];
			key = ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);
			struct Bucket *bk = &buckets[key];
			bk->sum_r += (uint64_t)r;
			bk->sum_g += (uint64_t)g;
			bk->sum_b += (uint64_t)b;
			bk->count++;
		}
	}

	for (i = 0; i < 4; ++i) {
		picks[i].color = 0;
		picks[i].count = 0;
		picks[i].lum = 0.0;
	}

	for (i = 0; i < 4096; ++i) {
		if (buckets[i].count == 0)
			continue;
		cnt = buckets[i].count;
		r = (int)(buckets[i].sum_r / cnt);
		g = (int)(buckets[i].sum_g / cnt);
		b = (int)(buckets[i].sum_b / cnt);
		l = lum_rgb(r, g, b);
		for (j = 0; j < 4; ++j) {
			if (cnt > picks[j].count) {
				for (k = 3; k > j; --k)
					picks[k] = picks[k - 1];
				picks[j].color = ((uint32_t)r << 16) |
						 ((uint32_t)g << 8) | (uint32_t)b;
				picks[j].count = cnt;
				picks[j].lum = l;
				break;
			}
		}
	}

	if (picks[0].count == 0)
		return 0;

	for (i = 1; i < 4; ++i) {
		if (picks[i].count == 0)
			picks[i] = picks[0];
	}

	for (i = 0; i < 4; ++i) {
		for (j = i + 1; j < 4; ++j) {
			if (picks[i].lum > picks[j].lum) {
				struct Pick tmp = picks[i];
				picks[i] = picks[j];
				picks[j] = tmp;
			}
		}
	}

	for (i = 0; i < 4; ++i) {
		r = (picks[i].color >> 16) & 0xFF;
		g = (picks[i].color >> 8) & 0xFF;
		b = picks[i].color & 0xFF;
		l = lum_rgb(r, g, b);
		if (l < 0.08) {
			mix_rgb(r, g, b, 255, 255, 255, 0.5, &r, &g, &b);
		} else if (l > 0.92) {
			mix_rgb(r, g, b, 0, 0, 0, 0.4, &r, &g, &b);
		} else if (l < 0.12) {
			mix_rgb(r, g, b, 255, 255, 255, 0.35, &r, &g, &b);
		}
		out_bg[i] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
	}

	return 1;
}


static int load_palette_from_image(const char *image_path) {
    if (!image_path || !*image_path) return 0;

    clear_palette();

    if (getenv("GLITCH_DEBUG")) {
        fprintf(stderr, "[glitch] palette: load from %s\n", image_path);
    }

    int w = 0, h = 0;
    unsigned char *rgba = NULL;
    if (!img_load_rgba(image_path, &rgba, &w, &h)) {
        if (getenv("GLITCH_DEBUG")) {
            fprintf(stderr, "[glitch] palette: load failed for %s\n", image_path);
        }
        return 0;
    }

    uint32_t bg[4];
    int ok = sample_palette_from_rgba(rgba, w, h, bg);
    img_free(rgba);
    if (!ok) {
        if (getenv("GLITCH_DEBUG")) {
            fprintf(stderr, "[glitch] palette: sampling failed for %s\n", image_path);
        }
        return 0;
    }

    /* derive foregrounds */
    char config_lines[16][256];
    char hex[16];
    for (int i = 0; i < 4; ++i) {
        int r = (bg[i] >> 16) & 0xFF;
        int g = (bg[i] >> 8) & 0xFF;
        int b = bg[i] & 0xFF;
        rgb_to_hex(r, g, b, hex, sizeof(hex));
        snprintf(config_lines[i], sizeof(config_lines[i]), "BG%d=%s", i + 1, hex);
        char key[8];
        snprintf(key, sizeof(key), "BG%d", i + 1);
        apply_palette_entry(key, hex);
    }

    for (int i = 0; i < 4; ++i) {
        int r = (bg[i] >> 16) & 0xFF;
        int g = (bg[i] >> 8) & 0xFF;
        int b = bg[i] & 0xFF;
        double l = lum_rgb(r, g, b);
        int ar = (l < 0.55) ? 255 : 0;
        int ag = (l < 0.55) ? 255 : 0;
        int ab = (l < 0.55) ? 255 : 0;
        double factor = (l < 0.55) ? 0.45 : 0.35;
        mix_rgb(r, g, b, ar, ag, ab, factor, &r, &g, &b);
        rgb_to_hex(r, g, b, hex, sizeof(hex));
        const char *label = (i == 0) ? "DIS" : (i == 1) ? "KER" : (i == 2) ? "UPT" : "MEM";
        snprintf(config_lines[4 + i], sizeof(config_lines[0]), "FG_%s=%s", label, hex);
        char key[16];
        snprintf(key, sizeof(key), "FG_%s", label);
        apply_palette_entry(key, hex);
    }

    /* pipe color based on darkest bg */
    int pr = (bg[0] >> 16) & 0xFF;
    int pg = (bg[0] >> 8) & 0xFF;
    int pb = bg[0] & 0xFF;
    mix_rgb(pr, pg, pb, 255, 255, 255, 0.3, &pr, &pg, &pb);
    rgb_to_hex(pr, pg, pb, hex, sizeof(hex));
    snprintf(config_lines[8], sizeof(config_lines[0]), "FG_PIPE=%s", hex);
    apply_palette_entry("FG_PIPE", hex);
    snprintf(config_lines[9], sizeof(config_lines[0]), "PRIMARY=%.240s", image_path);
    snprintf(g_palette_source, sizeof(g_palette_source), "%s", image_path);

    /* remember the sampled palette in the default color.config, unless COLOR_CONFIG names
     * the user's own palette file: then nothing is written */
    const char *home = getenv("HOME");
    if (home && *home && !g_color_config_set) {
        char cfg_path[512];
        snprintf(cfg_path, sizeof(cfg_path), "%s/.config/glitch/color.config", home);
        FILE *out = fopen(cfg_path, "w");
        if (out) {
            fprintf(out, "# ~/.config/glitch/color.config\n");
            fprintf(out, "# Auto-generated from %s\n", image_path);
            for (int i = 0; i < 10; ++i) {
                fprintf(out, "%s\n", config_lines[i]);
            }
            fclose(out);
        }
    }

    return 1;
}

static void init_palette(const char *image_path) {
    clear_palette();

    /* A palette file named by COLOR_CONFIG wins over the image */
    if (g_color_config_set) {
        if (load_palette_from_config()) {
            return;
        }
        fprintf(stderr, "glitch: COLOR_CONFIG: cannot read %s: %s\n", g_color_config_path,
                strerror(errno));
    }

    /* Try palette from the selected image first */
    if (image_path && access(image_path, R_OK) == 0) {
        if (getenv("GLITCH_DEBUG")) {
            fprintf(stderr, "[glitch] palette: sampling %s\n", image_path);
        }
        if (load_palette_from_image(image_path)) {
            return;
        }
    }

    /* Fallback to user config */
    if (!g_color_config_set && load_palette_from_config()) {
        return;
    }

    /* Final fallback: keep compile-time defaults */
}

static int choose_random_variant(char *name_buf, size_t name_sz, char *path_buf, size_t path_sz) {
    const char *custom = getenv("GLITCH_VARIANT_DIR");
    char dir_path[1024];
    if (custom && *custom) {
        snprintf(dir_path, sizeof(dir_path), "%s", custom);
    } else {
        const char *home = getenv("HOME");
        if (!home || !*home) return 0;
        snprintf(dir_path, sizeof(dir_path), "%s/.config/glitch/variants", home);
    }

    DIR *dir = opendir(dir_path);
    if (!dir) return 0;

    const char *pngs[256];
    int count = 0;

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && count < (int)(sizeof(pngs) / sizeof(pngs[0]))) {
        size_t len = strlen(ent->d_name);
        if (len < 5) continue;
        if (strcmp(ent->d_name + len - 4, ".png") != 0) continue;
        char full[1024];
        int written = snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        if (written <= 0 || written >= (int)sizeof(full)) continue;
        if (!readable_png(full)) continue;
        pngs[count++] = strdup(ent->d_name);
    }
    closedir(dir);

    if (count == 0) return 0;

    int idx = rng_range(count);
    snprintf(name_buf, name_sz, "%s", pngs[idx]);
    int written = snprintf(path_buf, path_sz, "%s/%s", dir_path, pngs[idx]);
    if (written <= 0 || (size_t)written >= path_sz) {
        for (int i = 0; i < count; ++i) {
            free((void *)pngs[i]);
        }
        return 0;
    }

    for (int i = 0; i < count; ++i) {
        free((void *)pngs[i]);
    }
    return 1;
}

typedef struct {
	unsigned char *data;
	size_t len;
	size_t cap;
} MemBuf;

#define DOWNLOAD_MAX (16u * 1024u * 1024u) /* bytes; larger downloads are dropped */

static size_t
curl_write_cb(void *ptr, size_t size, size_t nmemb, void *userdata)
{
	size_t total = size * nmemb;
	MemBuf *b = (MemBuf *)userdata;
	size_t new_cap;
	unsigned char *p;

	if (total == 0)
		return 0;
	if (size && total / size != nmemb)
		return 0;
	if (total > DOWNLOAD_MAX || b->len > DOWNLOAD_MAX - total)
		return 0; /* over the cap: curl aborts the transfer */
	if (b->len + total + 1 > b->cap) {
		new_cap = (b->cap == 0) ? (total + 1024) : (b->cap * 2 + total);
		p = realloc(b->data, new_cap);
		if (!p)
			return 0;
		b->data = p;
		b->cap = new_cap;
	}
	memcpy(b->data + b->len, ptr, total);
	b->len += total;
	b->data[b->len] = 0;
	return total;
}

#ifdef MINIMAL_BUILD
static int
download_url(const char *url, MemBuf *out)
{
	(void)url;
	(void)out;
	return 0;
}
#else
static int
download_url(const char *url, MemBuf *out)
{
	CURL *curl;
	CURLcode rc;
	long timeout = 2L;

	curl = curl_easy_init();
	if (!curl)
		return 0;
	curl_easy_setopt(curl, CURLOPT_URL, url);
	/* https only, also after redirects: no file://, no plain-text downgrade */
#if LIBCURL_VERSION_NUM >= 0x075500
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS, (long)CURLPROTO_HTTPS);
	curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, (long)CURLPROTO_HTTPS);
#endif
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
	curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)DOWNLOAD_MAX);
	curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "glitch-fetch/1.0");
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 1L);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, out);
	rc = curl_easy_perform(curl);
	curl_easy_cleanup(curl);
	return rc == CURLE_OK;
}
#endif

static int
crop_square_rgba(const unsigned char *src, int w, int h,
		 unsigned char **out, int *side_out)
{
	int side, x0, y0, y;
	size_t bytes;
	unsigned char *dst;
	const unsigned char *row;

	side = (w < h) ? w : h;
	if (side <= 0)
		return 0;
	x0 = (w - side) / 2;
	y0 = (h - side) / 2;
	bytes = (size_t)side * side * 4;
	dst = (unsigned char *)malloc(bytes);
	if (!dst)
		return 0;
	for (y = 0; y < side; ++y) {
		row = src + ((size_t)(y0 + y) * (size_t)w + (size_t)x0) * 4;
		memcpy(dst + (size_t)y * side * 4, row, (size_t)side * 4);
	}
	*out = dst;
	if (side_out)
		*side_out = side;
	return 1;
}

static int
ensure_dir(const char *path)
{
	struct stat st;

	if (stat(path, &st) == 0) {
		if (S_ISDIR(st.st_mode))
			return 1;
		return 0;
	}
	return mkdir(path, 0755) == 0 || errno == EEXIST;
}

/* "img-" + 16 lowercase hex digits + ".png": the names save_variant_png gives. */
static int
is_fetched_name(const char *name, size_t len)
{
	if (len != 24 || strncmp(name, "img-", 4) != 0 || strcmp(name + 20, ".png") != 0)
		return 0;
	for (size_t i = 4; i < 20; ++i)
		if (!isdigit((unsigned char)name[i]) && (name[i] < 'a' || name[i] > 'f'))
			return 0;
	return 1;
}

static int
prune_variants_dir(const char *dir, int max_files)
{
	struct Entry {
		char path[1024];
		time_t mtime;
	};
	struct Entry ents[512], tmp;
	struct dirent *ent;
	DIR *d;
	int count, i, j, removed;
	size_t len;
	char full[1024];
	struct stat st;

	if (max_files <= 0)
		return 0;
	d = opendir(dir);
	if (!d)
		return 0;
	count = 0;
	while ((ent = readdir(d)) != NULL &&
	       count < (int)(sizeof(ents) / sizeof(ents[0]))) {
		len = strlen(ent->d_name);
		if (!is_fetched_name(ent->d_name, len))
			continue; /* only ever delete what the fetcher saved */
		if (snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name) >= (int)sizeof(full))
			continue;
		if (lstat(full, &st) != 0 || !S_ISREG(st.st_mode))
			continue;
		snprintf(ents[count].path, sizeof(ents[count].path), "%s", full);
		ents[count].mtime = st.st_mtime;
		count++;
	}
	closedir(d);
	if (count <= max_files)
		return 0;
	for (i = 0; i < count; ++i) {
		for (j = i + 1; j < count; ++j) {
			if (ents[i].mtime > ents[j].mtime) {
				tmp = ents[i];
				ents[i] = ents[j];
				ents[j] = tmp;
			}
		}
	}
	removed = 0;
	for (i = 0; i < count - max_files; ++i) {
		unlink(ents[i].path);
		removed++;
	}
	return removed;
}

static int
save_variant_png(const unsigned char *rgba, int side, const char *dir,
		 char *out_path, size_t out_sz)
{
	uint64_t h;
	char fname[256];
	char full[1024];

	if (!rgba || side <= 0 || !dir)
		return 0;
	if (!ensure_dir(dir))
		return 0;
	h = XXH3_64bits(rgba, (size_t)side * side * 4);
	snprintf(fname, sizeof(fname), "img-%016llx.png", (unsigned long long)h);
	snprintf(full, sizeof(full), "%s/%s", dir, fname);
	if (access(full, R_OK) == 0) {
		if (out_path && out_sz > 0)
			snprintf(out_path, out_sz, "%s", full);
		return 1;
	}
	if (!img_write_png(full, side, side, rgba))
		return 0;
	if (out_path && out_sz > 0)
		snprintf(out_path, out_sz, "%s", full);
	return 1;
}

static int
download_image_from_url(const char *url, char *out_path, size_t out_sz)
{
#ifdef MINIMAL_BUILD
	(void)url;
	(void)out_path;
	(void)out_sz;
	return 0;
#else
	if (g_fast_mode) {
		return 0;
	}
	MemBuf buf = {0};
	unsigned char *rgba = NULL;
	unsigned char *square = NULL;
	int w = 0, h = 0, side = 0;
	char dir_buf[512];
	const char *dir = default_variant_dir(dir_buf, sizeof(dir_buf));
	int ok;

	if (!url || !*url || !dir)
		return 0;

	if (!download_url(url, &buf)) {
		free(buf.data);
		return 0;
	}
	ok = img_load_rgba_mem(buf.data, (int)buf.len, &rgba, &w, &h);
	free(buf.data);
	if (!ok || !rgba)
		return 0;

	ok = crop_square_rgba(rgba, w, h, &square, &side);
	img_free(rgba);
	if (!ok) {
		return 0;
	}

	ok = save_variant_png(square, side, dir, out_path, out_sz);
	free(square);
	return ok;
#endif
}

static int
fetch_one_image(const AppConfig *cfg, const char *dir)
{
#ifdef MINIMAL_BUILD
	(void)cfg;
	(void)dir;
	return 0;
#else
	char url[256];
	const char *src;
	MemBuf buf = {0};
	unsigned char *rgba = NULL;
	unsigned char *square = NULL;
	int w = 0, h = 0, side = 0;
	int ok, saved;
	unsigned int seed;

	src = (cfg && cfg->fetch_source[0]) ? cfg->fetch_source : "picsum";
	if (strcmp(src, "unsplash") == 0) {
		snprintf(url, sizeof(url), "https://source.unsplash.com/random/900x900");
	} else {
		seed = rng_u32();
		snprintf(url, sizeof(url), "https://picsum.photos/seed/%08x/900/900", seed);
	}
	if (!download_url(url, &buf)) {
		free(buf.data);
		return 0;
	}
	ok = img_load_rgba_mem(buf.data, (int)buf.len, &rgba, &w, &h);
	free(buf.data);
	if (!ok || !rgba)
		return 0;

	ok = crop_square_rgba(rgba, w, h, &square, &side);
	img_free(rgba);
	if (!ok)
		return 0;

	saved = save_variant_png(square, side, dir, NULL, 0);
	free(square);
	return saved;
#endif
}

static void
variant_dir_stats(const char *dir, int *png_count, time_t *latest_mtime)
{
        struct dirent *ent;
        struct stat st;
        char full[1024];
        int count = 0;
        time_t newest = 0;
        DIR *d;

        if (!dir)
                goto out;
        d = opendir(dir);
        if (!d)
                goto out;
        while ((ent = readdir(d)) != NULL) {
                size_t len = strlen(ent->d_name);
                if (len < 5 || strcmp(ent->d_name + len - 4, ".png") != 0)
                        continue;
                snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name);
                if (stat(full, &st) != 0)
                        continue;
                if (st.st_mtime > newest)
                        newest = st.st_mtime;
                count++;
        }
        closedir(d);
out:
        if (png_count)
                *png_count = count;
        if (latest_mtime)
                *latest_mtime = newest;
}

static void
run_fetcher(const AppConfig *cfg, int force_fetch)
{
#ifdef MINIMAL_BUILD
        (void)cfg;
        (void)force_fetch;
        return;
#else
        char dir_buf[512];
        const char *dir;
        int i, existing = 0;
        time_t newest = 0;

        if (!cfg || !cfg->net_images)
                return;
        /* LOCAL_IMAGES_DIR / GLITCH_VARIANT_DIR hold the user's own pictures:
           never download into them, never prune them */
        {
                const char *custom = getenv("GLITCH_VARIANT_DIR");
                if (custom && *custom)
                        return;
        }
        dir = default_variant_dir(dir_buf, sizeof(dir_buf));
        if (!dir)
                return;

        ensure_dir(dir);
        variant_dir_stats(dir, &existing, &newest);
        if (!force_fetch && existing >= cfg->fetch_count) {
                time_t now = time(NULL);
                double age = difftime(now, newest);
                if (age >= 0 && age < 6 * 3600) { /* refresh at most every 6h */
                        prune_variants_dir(dir, cfg->fetch_max);
                        return;
                }
        }

        for (i = 0; i < cfg->fetch_count; ++i)
                fetch_one_image(cfg, dir);
        prune_variants_dir(dir, cfg->fetch_max);
#endif
}

static const char *label_for_key(const char *key) {
    if (!key) return "stat";
    if (strcmp(key, "distro") == 0 || strcmp(key, "dis") == 0) return "dis";
    if (strcmp(key, "kernel") == 0 || strcmp(key, "ker") == 0) return "ker";
    if (strcmp(key, "uptime") == 0 || strcmp(key, "upt") == 0) return "upt";
    if (strcmp(key, "mem") == 0 || strcmp(key, "memory") == 0) return "mem";
    if (strcmp(key, "host") == 0) return "hst";
    if (strcmp(key, "user") == 0) return "usr";
    if (strcmp(key, "shell") == 0) return "shl";
    if (strcmp(key, "cpu") == 0) return "cpu";
    if (strcmp(key, "ip") == 0) return "ip";
    if (strcmp(key, "ip4") == 0 || strcmp(key, "ipv4") == 0) return "ip4";
    if (strcmp(key, "ip6") == 0 || strcmp(key, "ipv6") == 0) return "ip6";
    if (strcmp(key, "pub4") == 0) return "p4";
    if (strcmp(key, "pub6") == 0) return "p6";
    if (strcmp(key, "dns") == 0) return "dns";
    if (strcmp(key, "ntp") == 0) return "ntp";
    if (strcmp(key, "fs") == 0) return "fs";
    return key;
}

static void build_stats(const AppConfig *cfg,
                        const char *distro,
                        const char *kernel,
                        const char *uptime_buf,
                        const char *mem_buf,
                        const char *cpu_name,
                        const struct utsname *un,
                        StatEntry *out,
                        int *out_count) {
    const char *home = getenv("HOME");
    char entropy_buf[64] = {0};
    if (home && *home) {
        size_t cur = update_entropy_progress(home, ENTROPY_ADD_BYTES, ENTROPY_TARGET_BYTES);
        g_entropy_current = cur;
        format_entropy_bar(entropy_buf, sizeof(entropy_buf), cur, ENTROPY_TARGET_BYTES);
    } else {
        snprintf(entropy_buf, sizeof(entropy_buf), "n/a");
        g_entropy_current = 0;
    }

    char ip_buf[64] = {0};
    char ip4_buf[64] = {0};
    char ip6_buf[64] = {0};
    char pub4_buf[64] = {0};
    char pub6_buf[64] = {0};
    char dns_buf[128] = {0};
    char ntp_buf[64] = {0};
    char fs_buf[64] = {0};
    char disk_buf[64] = {0};
    char ports_buf[32] = {0};
    int ip_ready = 0, disk_ready = 0, ports_ready = 0;
    int ip4_ready = 0, ip6_ready = 0, pub4_ready = 0, pub6_ready = 0;
    int dns_ready = 0, ntp_ready = 0, fs_ready = 0;

    int count = 0;
    int max = (cfg && cfg->stats_count > 0) ? cfg->stats_count : 4;
    for (int i = 0; i < max && count < MAX_STATS; ++i) {
        const char *key = (cfg && cfg->stats_keys[i][0]) ? cfg->stats_keys[i] : NULL;
        if (!key) continue;
        StatEntry *st = &out[count];
        snprintf(st->key, sizeof(st->key), "%s", key);
        const char *lbl = label_for_key(key);
        snprintf(st->label, sizeof(st->label), "%s", lbl);
        for (size_t li = 0; li < strlen(st->label); ++li) {
            st->label[li] = (char)toupper((unsigned char)st->label[li]);
        }

        if (strcmp(key, "distro") == 0 || strcmp(key, "dis") == 0) {
            snprintf(st->value, sizeof(st->value), "%s", distro);
        } else if (strcmp(key, "kernel") == 0 || strcmp(key, "ker") == 0) {
            snprintf(st->value, sizeof(st->value), "%s", kernel);
        } else if (strcmp(key, "uptime") == 0 || strcmp(key, "upt") == 0) {
            snprintf(st->value, sizeof(st->value), "%s", uptime_buf);
        } else if (strcmp(key, "mem") == 0 || strcmp(key, "memory") == 0) {
            snprintf(st->value, sizeof(st->value), "%s", mem_buf);
        } else if (strcmp(key, "host") == 0) {
            snprintf(st->value, sizeof(st->value), "%s", un->nodename);
        } else if (strcmp(key, "user") == 0) {
            const char *u = getenv("USER");
            snprintf(st->value, sizeof(st->value), "%s", u ? u : "unknown");
        } else if (strcmp(key, "shell") == 0) {
            const char *s = getenv("SHELL");
            snprintf(st->value, sizeof(st->value), "%s", s ? s : "unknown");
        } else if (strcmp(key, "cpu") == 0) {
            snprintf(st->value, sizeof(st->value), "%s", cpu_name);
        } else if (strcmp(key, "ip") == 0) {
            if (!ip_ready) {
                read_ip_addr(ip_buf, sizeof(ip_buf));
                ip_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s", ip_buf);
        } else if (strcmp(key, "ip4") == 0 || strcmp(key, "ipv4") == 0) {
            if (!ip4_ready) {
                read_ip4(ip4_buf, sizeof(ip4_buf));
                ip4_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s", ip4_buf);
        } else if (strcmp(key, "ip6") == 0 || strcmp(key, "ipv6") == 0) {
            if (!ip6_ready) {
                read_ip6(ip6_buf, sizeof(ip6_buf));
                ip6_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s", ip6_buf);
        } else if (strcmp(key, "pub4") == 0) {
            if (!pub4_ready) {
                read_public_ip(0, pub4_buf, sizeof(pub4_buf));
                pub4_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s", pub4_buf);
        } else if (strcmp(key, "pub6") == 0) {
            if (!pub6_ready) {
                read_public_ip(1, pub6_buf, sizeof(pub6_buf));
                pub6_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s", pub6_buf);
        } else if (strcmp(key, "dns") == 0) {
            if (!dns_ready) {
                read_dns_servers(dns_buf, sizeof(dns_buf));
                dns_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s", dns_buf);
        } else if (strcmp(key, "ntp") == 0) {
            if (!ntp_ready) {
                read_ntp_status(ntp_buf, sizeof(ntp_buf));
                ntp_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s", ntp_buf);
        } else if (strcmp(key, "fs") == 0) {
            if (!fs_ready) {
                read_fs_usage(fs_buf, sizeof(fs_buf));
                fs_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s", fs_buf);
        } else if (strcmp(key, "disk") == 0) {
            if (!disk_ready) {
                read_disk_usage(disk_buf, sizeof(disk_buf));
                disk_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s", disk_buf);
        } else if (strcmp(key, "ports") == 0) {
            if (!ports_ready) {
                read_open_ports(ports_buf, sizeof(ports_buf));
                ports_ready = 1;
            }
            snprintf(st->value, sizeof(st->value), "%s open", ports_buf);
        } else if (strcmp(key, "entropy") == 0) {
            snprintf(st->value, sizeof(st->value), "%s", entropy_buf);
        } else {
            snprintf(st->value, sizeof(st->value), "n/a");
        }
        count++;
    }
    if (count == 0) {
        snprintf(out[0].label, sizeof(out[0].label), "stat");
        snprintf(out[0].value, sizeof(out[0].value), "n/a");
        count = 1;
    }
    *out_count = count;
}

static void read_cpu_name(char *out, size_t out_sz) {
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (!f) {
        snprintf(out, out_sz, "cpu");
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "model name", 10) == 0) {
            char *colon = strchr(line, ':');
            if (colon) {
                colon++;
                while (*colon == ' ' || *colon == '\t') colon++;
                char *nl = strchr(colon, '\n');
                if (nl) *nl = '\0';
                char *ghz = strstr(colon, "GHz");
                if (ghz && ghz > colon) {
                    char *at = strrchr(colon, '@');
                    if (at && at < ghz) *at = '\0';
                    *(ghz - 1) = '\0'; /* trim space before GHz */
                }
                snprintf(out, out_sz, "%s", colon);
                fclose(f);
                return;
            }
        }
    }
    fclose(f);
    snprintf(out, out_sz, "cpu");
}

static void trim_newline(char *s) {
    if (!s) return;
    char *nl = strchr(s, '\n');
    if (nl) *nl = '\0';
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[len - 1] = '\0';
        len--;
    }
}

static void read_ip_generic(int use_v6, char *out, size_t out_sz) {
    FILE *fp = NULL;
    char line[256];
    const char *cmd_primary = use_v6 ?
        "timeout 1 ip -6 addr show scope global 2>/dev/null" :
        "timeout 1 ip -4 addr show scope global 2>/dev/null";
    const char *cmd_fallback = use_v6 ?
        "ip -6 addr show scope global 2>/dev/null" :
        "ip -4 addr show scope global 2>/dev/null";
    fp = popen(cmd_primary, "r");
    if (!fp)
        fp = popen(cmd_fallback, "r");
    if (fp) {
        while (fgets(line, sizeof(line), fp)) {
            const char *needle = use_v6 ? "inet6 " : "inet ";
            char *p = strstr(line, needle);
            char *end;
            if (!p)
                continue;
            p += strlen(needle);
            while (*p == ' ')
                p++;
            end = p;
            while (*end && *end != '/' && *end != ' ' && *end != '\n')
                end++;
            *end = '\0';
            if (*p) {
                snprintf(out, out_sz, "%s", p);
                pclose(fp);
                return;
            }
        }
        pclose(fp);
    }

    fp = popen("hostname -I 2>/dev/null", "r");
    if (fp) {
        if (fgets(out, (int)out_sz, fp)) {
            trim_newline(out);
            /* pick first address matching family */
            char *saveptr = NULL;
            char *tok = strtok_r(out, " ", &saveptr);
            while (tok) {
                int has_colon = strchr(tok, ':') != NULL;
                int has_dot = strchr(tok, '.') != NULL;
                if ((use_v6 && has_colon) || (!use_v6 && has_dot)) {
                    snprintf(out, out_sz, "%s", tok);
                    pclose(fp);
                    return;
                }
                tok = strtok_r(NULL, " ", &saveptr);
            }
        }
        pclose(fp);
    }
    snprintf(out, out_sz, "n/a");
}

static void read_ip4(char *out, size_t out_sz) { read_ip_generic(0, out, out_sz); }
static void read_ip6(char *out, size_t out_sz) { read_ip_generic(1, out, out_sz); }

static void read_ip_addr(char *out, size_t out_sz) { read_ip4(out, out_sz); }

static void read_disk_usage(char *out, size_t out_sz) {
    struct statvfs vfs;
    if (statvfs("/", &vfs) != 0) {
        snprintf(out, out_sz, "n/a");
        return;
    }
    double total = (double)vfs.f_blocks * vfs.f_frsize / (1024.0 * 1024.0 * 1024.0);
    double free = (double)vfs.f_bfree * vfs.f_frsize / (1024.0 * 1024.0 * 1024.0);
    double used = total - free;
    snprintf(out, out_sz, "%.1f/%.1f GiB", used, total);
}

static void read_fs_usage(char *out, size_t out_sz) {
    char fs_type[64] = {0};
    FILE *f = fopen("/proc/mounts", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char dev[128], mnt[128], type[64];
            if (sscanf(line, "%127s %127s %63s", dev, mnt, type) == 3) {
                if (strcmp(mnt, "/") == 0) {
                    snprintf(fs_type, sizeof(fs_type), "%s", type);
                    break;
                }
            }
        }
        fclose(f);
    }

    struct statvfs vfs;
    double pct = -1.0;
    if (statvfs("/", &vfs) == 0 && vfs.f_blocks > 0) {
        double total = (double)vfs.f_blocks * vfs.f_frsize;
        double used = total - (double)vfs.f_bfree * vfs.f_frsize;
        if (total > 0.0) {
            pct = (used / total) * 100.0;
        }
    }

    if (pct >= 0.0) {
        snprintf(out, out_sz, "%s %d%%", fs_type[0] ? fs_type : "fs", (int)(pct + 0.5));
    } else {
        snprintf(out, out_sz, "%s n/a", fs_type[0] ? fs_type : "fs");
    }
}

/* A reply from an IP echo service is shown only if it is an address: digits,
 * hex, dots and colons. Anything else (an HTML error page, escape codes) is
 * dropped rather than printed to the terminal. */
#ifndef MINIMAL_BUILD
static int looks_like_ip(const char *s) {
    size_t n = 0;
    if (!s || !*s) return 0;
    for (; s[n]; ++n) {
        if (n >= 45) return 0;
        if (!isxdigit((unsigned char)s[n]) && s[n] != '.' && s[n] != ':') return 0;
    }
    return 1;
}
#endif

static void read_public_ip(int use_v6, char *out, size_t out_sz) {
#ifdef MINIMAL_BUILD
	(void)use_v6;
	snprintf(out, out_sz, "n/a");
	return;
#else
	if (g_fast_mode || !g_net_stats_enabled) {
		snprintf(out, out_sz, "skip");
		return;
	}
	const char *flag = use_v6 ? "-6" : "-4";
    char cmd[256];
    int ok = 0;

    /* Prefer ARIN whoami */
    snprintf(cmd, sizeof(cmd), "curl %s -m 1 -s https://whoami.arin.net/v1/ip 2>/dev/null", flag);
    FILE *fp = popen(cmd, "r");
    if (fp) {
        if (fgets(out, (int)out_sz, fp)) {
            trim_newline(out);
            ok = looks_like_ip(out);
        }
        pclose(fp);
    }

    /* Fallback to ifconfig.co */
    if (!ok) {
        snprintf(cmd, sizeof(cmd), "curl %s -m 1 -s https://ifconfig.co 2>/dev/null", flag);
        fp = popen(cmd, "r");
        if (fp) {
            if (fgets(out, (int)out_sz, fp)) {
                trim_newline(out);
                ok = looks_like_ip(out);
            }
            pclose(fp);
        }
    }

    if (!ok) {
        snprintf(out, out_sz, "n/a");
    }
#endif
}

static void read_dns_servers(char *out, size_t out_sz) {
    if (g_fast_mode || !g_net_stats_enabled) {
        snprintf(out, out_sz, "skip");
        return;
    }

    /* Prefer systemd-resolved if present */
    FILE *fp = popen("resolvectl dns 2>/dev/null | awk '{for(i=2;i<=NF;i++)print $i}'", "r");
    char line[256];
    char buf[128] = {0};
    size_t pos = 0;
    int count = 0;
    if (fp) {
        while (fgets(line, sizeof(line), fp)) {
            trim_newline(line);
            if (line[0] == '\0')
                continue;
            if (count > 0 && pos < sizeof(buf) - 1) {
                buf[pos++] = ',';
            }
            int n = snprintf(buf + pos, sizeof(buf) - pos, "%s", line);
            if (n < 0 || (size_t)n >= sizeof(buf) - pos) {
                pos = sizeof(buf) - 1; /* truncated: the buffer is full */
                count++;
                break;
            }
            pos += (size_t)n;
            count++;
            if (count >= 2) break;
        }
        pclose(fp);
    }
    if (count == 0) {
        /* Fallback: parse resolv.conf */
        FILE *f = fopen("/etc/resolv.conf", "r");
        if (f) {
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "nameserver", 10) != 0)
                    continue;
                char *p = line + 10;
                while (*p == ' ' || *p == '\t')
                    p++;
                trim_newline(p);
                if (*p == '\0')
                    continue;
                if (count > 0 && pos < sizeof(buf) - 1) {
                    buf[pos++] = ',';
                }
                int n = snprintf(buf + pos, sizeof(buf) - pos, "%s", p);
                if (n < 0 || (size_t)n >= sizeof(buf) - pos) {
                    pos = sizeof(buf) - 1;
                    count++;
                    break;
                }
                pos += (size_t)n;
                count++;
                if (count >= 2) break; /* keep it short */
            }
            fclose(f);
        }
    }
    if (count == 0) {
        snprintf(out, out_sz, "n/a");
    } else {
        snprintf(out, out_sz, "%s", buf);
    }
}

static void read_ntp_status(char *out, size_t out_sz) {
    if (g_fast_mode || !g_net_stats_enabled) {
        snprintf(out, out_sz, "skip");
        return;
    }

    FILE *fp = popen("chronyc tracking 2>/dev/null", "r");
    char line[256];
    int synced = -1;
    char ntp[64] = {0};
    if (fp) {
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "Reference ID", 12) == 0) {
                synced = 1;
                snprintf(ntp, sizeof(ntp), "chrony");
                break;
            }
            if (strstr(line, "System time") || strstr(line, "Last offset")) {
                synced = 1;
            }
        }
        pclose(fp);
    }
    if (synced == -1) {
        fp = popen("ntpq -pn 2>/dev/null", "r");
        if (fp) {
            while (fgets(line, sizeof(line), fp)) {
                if (line[0] == '*') {
                    synced = 1;
                    snprintf(ntp, sizeof(ntp), "ntpd");
                    break;
                }
            }
            pclose(fp);
        }
    }
    if (synced == -1) {
        fp = popen("timedatectl show -p NTP -p NTPSynchronized 2>/dev/null", "r");
        if (fp) {
            while (fgets(line, sizeof(line), fp)) {
                if (strncmp(line, "NTP=", 4) == 0) {
                    char *v = line + 4;
                    trim_newline(v);
                    strncpy(ntp, v, sizeof(ntp) - 1);
                    ntp[sizeof(ntp) - 1] = '\0';
                } else if (strncmp(line, "NTPSynchronized=", 16) == 0) {
                    const char *v = line + 16;
                    if (strncmp(v, "yes", 3) == 0 || strncmp(v, "true", 4) == 0)
                        synced = 1;
                    else if (strncmp(v, "no", 2) == 0 || strncmp(v, "false", 5) == 0)
                        synced = 0;
                }
            }
            pclose(fp);
        }
    }
    if (ntp[0] == '\0' && synced == -1) {
        snprintf(out, out_sz, "n/a");
    } else if (synced == 1) {
        snprintf(out, out_sz, "on (sync)");
    } else if (synced == 0) {
        snprintf(out, out_sz, "on (unsynced)");
    } else {
        snprintf(out, out_sz, "%s", ntp[0] ? ntp : "n/a");
    }
}

static void
read_open_ports(char *out, size_t out_sz)
{
	struct PortCount { int port; int count; } ports[512];
	int port_count = 0;
	FILE *fp;
	char line[256];

	fp = popen("timeout 1 ss -H -tan 2>/dev/null", "r");
	if (!fp)
		fp = popen("ss -H -tan 2>/dev/null", "r");
	if (!fp) {
		snprintf(out, out_sz, "n/a");
		return;
	}

	while (fgets(line, sizeof(line), fp)) {
		char *tok, *save = NULL;
		int field = 0;
		char local[128] = {0};
		int port = 0;

		for (tok = strtok_r(line, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save)) {
			if (*tok == '\0')
				continue;
			if (field == 3) {
				snprintf(local, sizeof(local), "%s", tok);
				break;
			}
			field++;
		}
		if (local[0] == '\0')
			continue;

		char *last_colon = strrchr(local, ':');
		if (!last_colon || !*(last_colon + 1))
			continue;
		port = atoi(last_colon + 1);
		if (port <= 0)
			continue;

		int found = 0;
		for (int i = 0; i < port_count; ++i) {
			if (ports[i].port == port) {
				ports[i].count++;
				found = 1;
				break;
			}
		}
		if (!found && port_count < (int)(sizeof(ports) / sizeof(ports[0]))) {
			ports[port_count].port = port;
			ports[port_count].count = 1;
			port_count++;
		}
	}
	pclose(fp);

	/* sort by count desc, then port asc */
	for (int i = 0; i < port_count; ++i) {
		for (int j = i + 1; j < port_count; ++j) {
			if (ports[j].count > ports[i].count ||
			    (ports[j].count == ports[i].count && ports[j].port < ports[i].port)) {
				struct PortCount tmp = ports[i];
				ports[i] = ports[j];
				ports[j] = tmp;
			}
		}
	}

	char buf[128] = {0};
	size_t pos = 0;
	int limit = port_count < 5 ? port_count : 5;
	for (int i = 0; i < limit; ++i) {
		if (pos && pos < sizeof(buf) - 1)
			buf[pos++] = ',';
		int n = snprintf(buf + pos, sizeof(buf) - pos, "%d", ports[i].port);
		if (n < 0 || (size_t)n >= sizeof(buf) - pos)
			break;
		pos += (size_t)n;
	}

	if (pos == 0)
		snprintf(out, out_sz, "none");
	else
		snprintf(out, out_sz, "%s", buf);
}











typedef struct {
    const char *name;          /* GLITCH_NOISE mode name */
    const char *chars;         /* charset used for jitter / style */
    const char *rows[LINES];   /* 4-line base template (tiny glyph) */
} NoiseSet;

/* Noise modes: numeric/symbolic + slash/vein styles */
static const NoiseSet noise_sets[] = {
    /* default – raw static, no fixed template */
    {
        "default",
        "@#%*&",
        { NULL, NULL, NULL, NULL }
    },

    /* signal – tower / antenna with S/E markers */
    {
        "signal",
        "10SE",
        {
            "        1S1     ",
            "       10101    ",
            "       10101    ",
            "        1E1     "
        }
    },

    /* ritual – altar / ring with S/E poles */
    {
        "ritual",
        "10SE",
        {
            "     11111111   ",
            "   1S1000001E1  ",
            "   1E1000001S1  ",
            "     11111111   "
        }
    },

    /* gate – rectangular portal */
    {
        "gate",
        "10",
        {
            "      111111    ",
            "     1    01    ",
            "     1 111 1    ",
            "      111111    "
        }
    },

    /* drift – diagonal fading trace */
    {
        "drift",
        "10",
        {
            " 1              ",
            "  10            ",
            "    101         ",
            "       1011     "
        }
    },

    /* crown – crown-shaped glyph */
    {
        "crown",
        "10",
        {
            "   1  1  1      ",
            "    10101       ",
            "   1111111      ",
            "    10101       "
        }
    },

    /* chill – soft wave */
    {
        "chill",
        " .:*",
        {
            "   .:*.  .:*.   ",
            "  .   *:   *:   ",
            "   *:.   *:.    ",
            "    .  *:  .    "
        }
    },

    /* matrix – tiny 01 rain block */
    {
        "matrix",
        "01",
        {
            "   01010101     ",
            "   10101010     ",
            "   01010101     ",
            "   10101010     "
        }
    },

    /* --------- VAPORWAVE SHAPES --------- */

    /* sunset – stratified sun with horizon scanlines */
    {
        "sunset",
        "=:~",
        {
            "    ==      ",
            "  ======    ",
            " ========   ",
            "~==~==~==~  "
        }
    },

    /* palm – palm tree silhouette */
    {
        "palm",
        "/\\\\|",
        {
            "     |      ",
            "  /\\ | /\\   ",
            "   |||/|    ",
            "    ||      "
        }
    },

    /* gridwave – perspective synth grid */
    {
        "gridwave",
        "/_\\",
        {
            " /\\/\\/\\/\\   ",
            "  /_/\\_/_/  ",
            "   /_/\\_/   ",
            "    // //   "
        }
    },

    /* --------- SYMBOLIC SHAPES --------- */

    /* xmark – bold X */
    {
        "xmark",
        "Xx",
        {
            "X   /\\   X  ",
            " \\ /  \\ /   ",
            "  X    X    ",
            " X   \\/   X "
        }
    },

    /* hash – stacked # blocks */
    {
        "hash",
        "#",
        {
            " ## ## ##   ",
            " #########  ",
            " ## ## ##   ",
            " ## ## ##   "
        }
    },

    /* dollar – simple $ glyph */
    {
        "dollar",
        "$S",
        {
            "    $$      ",
            "  $$ $$     ",
            "    $$      ",
            "  $$ $$     "
        }
    },

    /* jelly – tiny jellyfish */
    {
        "jelly",
        "~|/",
        {
            "    ()      ",
            "   (~~)     ",
            "  (~~~~)    ",
            "   /||\\     "
        }
    },

    /* spiral – tight coil */
    {
        "spiral",
        "@o",
        {
            "    @@@@    ",
            "  @   @     ",
            "   @@@  @   ",
            "    @@@@    "
        }
    },

    /* diamond – lozenge */
    {
        "diamond",
        "<>/\\",
        {
            "    /\\      ",
            "   <  >     ",
            "    \\/      ",
            "    <>      "
        }
    },

    /* sword – blade icon */
    {
        "sword",
        "/|^",
        {
            "     ^      ",
            "     |      ",
            "    /|\\     ",
            "    / \\     "
        }
    },

    /* crosshair – bold cross variant */
    {
        "crosshair",
        "+X",
        {
            "     ++     ",
            "  ++++++++  ",
            "     ++     ",
            "     ++     "
        }
    },

    /* --------- VEIN / SLASH FAMILY --------- */

    /* veil – hanging veins / threads */
    {
        "veil",
        "|/",
        {
            "  |  |  |  |    ",
            "  | /| /| /|    ",
            "   |  |  |      ",
            "   | /| /|      "
        }
    },

    /* slashfall – heavy forward slashes */
    {
        "slashfall",
        "/",
        {
            " //// //// //// ",
            "  //// //// ////",
            " //// //// //// ",
            "  //// //// ////"
        }
    },

    /* backwash – heavy backslashes */
    {
        "backwash",
        "\\\\",
        {
            " \\\\\\\\ \\\\\\\\ \\\\\\\\ ",
            "\\\\\\\\ \\\\\\\\ \\\\\\\\  ",
            " \\\\\\\\ \\\\\\\\ \\\\\\\\ ",
            "\\\\\\\\ \\\\\\\\ \\\\\\\\  "
        }
    },

    /* rail – alternating dashes */
    {
        "rail",
        "-_",
        {
            " --- --- --- ---",
            "--- --- --- --- ",
            " --- --- --- ---",
            "--- --- --- --- "
        }
    },

    /* stripe01 – dense 1/0 stripes */
    {
        "stripe01",
        "10",
        {
            " 10101010101010 ",
            "0101010101010101",
            " 10101010101010 ",
            "0101010101010101"
        }
    },

    /* pulse01 – pulsing 1 blocks */
    {
        "pulse01",
        "10",
        {
            " 1111    1111   ",
            "   11  11   11  ",
            " 1111    1111   ",
            "   11  11   11  "
        }
    },

    /* zed – zzz ladders */
    {
        "zed",
        "zZ",
        {
            " zzzz zzzz zzzz ",
            "    zzzz zzzz   ",
            " zzzz zzzz zzzz ",
            "    zzzz zzzz   "
        }
    },

    /* xo – alternating x/o */
    {
        "xo",
        "xo",
        {
            " xoxoxoxoxoxoxo ",
            " oxoxoxoxoxoxox ",
            " xoxoxoxoxoxoxo ",
            " oxoxoxoxoxoxox "
        }
    },

    /* arrows – dense symbol spray */
    {
        "arrows",
        "@><?",
        {
            " @@@>><<? ? ?>><<@",
            " ?>><<@@@>><<? ? ?",
            " @@@>><<? ? ?>><<@",
            " ?>><<@@@>><<? ? ?"
        }
    },

    /* valve – branching channels, more crossflow */
    {
        "valve",
        "|/_",
        {
            "  |/_  |/_  |   ",
            "   |/_   |/_    ",
            "    |/_   |/_   ",
            "     |/_   |/_  "
        }
    },

    /* tangle – dense crossing slashes, knotted */
    {
        "tangle",
        "|/\\",
        {
            "  |/\\  |/\\  |  ",
            "   /|\\ /|\\ /| ",
            "    |/\\  |/\\  ",
            "     /|\\  /|\\ "
        }
    },

    /* artery – vertical trunks with diagonal offshoots */
    {
        "artery",
        "|/",
        {
            "    |    |      ",
            "   |/   |/      ",
            "   |    |/      ",
            "   |/      /    "
        }
    },

    /* capillary – fine parallel lines and small bends */
    {
        "capillary",
        "|/",
        {
            "  |/|/|/|/|/    ",
            "   | | | | |    ",
            "  |/|/|/|/|/    ",
            "   | | | | |    "
        }
    },

    /* cascade – angled flowing slashes */
    {
        "cascade",
        "/",
        {
            "      /        ",
            "     //        ",
            "    ///        ",
            "   ////        "
        }
    },

    /* lattice – rigid vertical / horizontal mix, vascular grid */
    {
        "lattice",
        "|-",
        {
            "   |-|-|-|-|    ",
            "   | | | | |    ",
            "   |-|-|-|-|    ",
            "   | | | | |    "
        }
    },

    /* braid – interleaved, alternating diagonals */
    {
        "braid",
        "/",
        {
            "  / / / / /    ",
            "   / / / /     ",
            "  / / / / /    ",
            "   / / / /     "
        }
    },

    /* vine – creeping diagonal up the side */
    {
        "vine",
        "/|",
        {
            "         /|     ",
            "        / |     ",
            "       /  |     ",
            "      /   |     "
        }
    },

    /* warp – criss-crossing channels */
    {
        "warp",
        "/|",
        {
            "   /| /| /|    ",
            "    |/ |/ |/   ",
            "   /| /| /|    ",
            "    |/ |/ |/   "
        }
    },

    /* fissure – cracked vertical line */
    {
        "fissure",
        "/|",
        {
            "        |      ",
            "       /|      ",
            "        |/     ",
            "         |     "
        }
    },

    /* branch – forked split */
    {
        "branch",
        "/|",
        {
            "        /      ",
            "       /|      ",
            "      / |      ",
            "        |      "
        }
    },

    /* sluice – long diagonal channel */
    {
        "sluice",
        "/",
        {
            "      /        ",
            "     /         ",
            "    /          ",
            "   /           "
        }
    },

    /* weave – checker of slashes & pillars */
    {
        "weave",
        "|/",
        {
            "  |/ |/ |/ |/  ",
            "   |  |  |  |  ",
            "  |/ |/ |/ |/  ",
            "   |  |  |  |  "
        }
    },

    /* --------- OTHERS --------- */

    /* storm – branching lightning */
    {
        "storm",
        "/\\|_",
        {
            "        /\\     ",
            "       /  \\_   ",
            "      /\\  /\\   ",
            "        \\\\_/   "
        }
    },

    /* pulse – concentric blip */
    {
        "pulse",
        "10",
        {
            "       111      ",
            "      10001     ",
            "       111      ",
            "        1       "
        }
    },

    /* grid – tight blocky mesh */
    {
        "grid",
        "#+",
        {
            "  #+#+#+#+#     ",
            "  +# +# +# +    ",
            "  #+#+#+#+#     ",
            "  +# +# +# +    "
        }
    },

    /* z-shape */
    {
        "zshape",
        "zZ",
        {
            " zzzzzzzzzzz   ",
            "        zzz    ",
            "      zzz      ",
            " zzzzzzzzzzz   "
        }
    },

    /* q-shape */
    {
        "qshape",
        "Q0",
        {
            "   QQQQQQQQ    ",
            "  QQ      QQ   ",
            "  QQ    Q QQ   ",
            "   QQQQQQQQQ   "
        }
    },

    /* hourglass */
    {
        "hourshape",
        "H8",
        {
            "  HHHHHHHHHH   ",
            "    HHHHHH     ",
            "    HHHHHH     ",
            "  HHHHHHHHHH   "
        }
    },

    /* cross */
    {
        "cross",
        "+X",
        {
            "     ++        ",
            "  ++++++++     ",
            "     ++        ",
            "     ++        "
        }
    },

    /* apple-ish */
    {
        "apple",
        "@0",
        {
            "    @@ @@      ",
            "   @0@0@0@     ",
            "   @00000@     ",
            "    @000@      "
        }
    },

    /* echo – ripples outward */
    {
        "echo",
        "10",
        {
            "       1        ",
            "      101       ",
            "     10001      ",
            "    1000001     "
        }
    },

    /* spine – vertical backbone */
    {
        "spine",
        "|1",
        {
            "         |      ",
            "        1|1     ",
            "         |      ",
            "        1|1     "
        }
    },

    /* halo – ring above a line */
    {
        "halo",
        "10",
        {
            "      11111     ",
            "     1  0 1     ",
            "      11111     ",
            "        1       "
        }
    },

    /* flare – asymmetric burst */
    {
        "flare",
        "*+",
        {
            "        *       ",
            "      *+*+*     ",
            "       +*+      ",
            "        *       "
        }
    },

    /* shard – jagged diagonal */
    {
        "shard",
        "/\\",
        {
            "       /        ",
            "      /\\       ",
            "        \\\\     ",
            "         \\\\    "
        }
    },

    /* tunnel – inset rectangles */
    {
        "tunnel",
        "10",
        {
            "     1111111    ",
            "     1 101 1    ",
            "     1 100 1    ",
            "     1111111    "
        }
    },

    /* static – TV snow chunk */
    {
        "static",
        "@#%*+",
        {
            "  @#%*+@#%*+    ",
            "  %*+@#%*+@#    ",
            "  #+@%*#+@%*    ",
            "  *+@#%*+@#%    "
        }
    },

    /* orbit – small core with satellites */
    {
        "orbit",
        "10",
        {
            "        1       ",
            "      1   1     ",
            "       111      ",
            "      1   1     "
        }
    },

    /* husk – broken box */
    {
        "husk",
        "10",
        {
            "     111111     ",
            "     1    01    ",
            "     10   1     ",
            "     111111     "
        }
    },

    /* core – compact solid block */
    {
        "core",
        "10",
        {
            "      1111      ",
            "      1001      ",
            "      1001      ",
            "      1111      "
        }
    },

    { NULL, NULL, { NULL, NULL, NULL, NULL } }
};

static const NoiseSet *active_noise = NULL;
static char user_char = '\0';
static unsigned long g_frame_counter = 0;
static int g_mask_shape = MASK_ELLIPSE;

static int noise_set_count(void) {
    int count = 0;
    while (noise_sets[count].name != NULL) {
        count++;
    }
    return count;
}

static const NoiseSet *pick_noise_by_hash(const char *seed) {
    int count = noise_set_count();
    if (count == 0) return NULL;

    unsigned long h = 5381;
    if (seed && *seed) {
        const unsigned char *p = (const unsigned char *)seed;
        while (*p) {
            h = ((h << 5) + h) + *p; /* djb2 */
            p++;
        }
    } else {
        h = (unsigned long)rng_u32();
    }

    return &noise_sets[h % count];
}

static void init_mask_shape(void) {
    g_mask_shape = rng_range(MASK_COUNT); /* rotate polygon per run */
}

static int mask_for_noise(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "jelly") == 0) return MASK_JELLY;
    if (strcmp(name, "hash") == 0) return MASK_HASH;
    if (strcmp(name, "xmark") == 0) return MASK_XMARK;
    if (strcmp(name, "dollar") == 0) return MASK_DOLLAR;
    if (strcmp(name, "spiral") == 0) return MASK_SPIRAL_SHELL;
    if (strcmp(name, "diamond") == 0) return MASK_DIAMOND;
    if (strcmp(name, "sword") == 0) return MASK_SWORD;
    if (strcmp(name, "crosshair") == 0) return MASK_CROSS;
    return -1;
}

static void set_default_config(AppConfig *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->net_images = 1;
    cfg->fetch_count = 2;
	cfg->fetch_max = 50;
	snprintf(cfg->fetch_source, sizeof(cfg->fetch_source), "picsum");
	cfg->stats_count = 4;
	cfg->image_url[0] = '\0';
	cfg->fast = 0;
	cfg->net_stats = 1;
	snprintf(cfg->ca, sizeof(cfg->ca), "random");
	cfg->wolf = 1;
	cfg->dots = -1;
	g_allow_any_variant = 0;
	snprintf(cfg->stats_keys[0], sizeof(cfg->stats_keys[0]), "distro");
    snprintf(cfg->stats_keys[1], sizeof(cfg->stats_keys[1]), "kernel");
    snprintf(cfg->stats_keys[2], sizeof(cfg->stats_keys[2]), "uptime");
    snprintf(cfg->stats_keys[3], sizeof(cfg->stats_keys[3]), "mem");
}

static void load_app_config(AppConfig *cfg) {
    set_default_config(cfg);
    char path[512];
    const char *home = getenv("HOME");
    if (!home || !*home) return;
    if (!g_color_config_path[0]) {
        snprintf(g_color_config_path, sizeof(g_color_config_path),
                 "%s/.config/glitch/color.config", home);
    }
    snprintf(path, sizeof(path), "%s/.config/glitch/glitch.config", home);
    FILE *f = fopen(path, "r");
    if (!f) return;

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        char *nl = strchr(val, '\n');
        if (nl) *nl = '\0';

        if (strcmp(key, "NET_IMAGES") == 0) {
            cfg->net_images = atoi(val) != 0;
        } else if (strcmp(key, "FETCH_SOURCE") == 0) {
            snprintf(cfg->fetch_source, sizeof(cfg->fetch_source), "%s", val);
        } else if (strcmp(key, "FETCH_COUNT") == 0) {
            int c = atoi(val);
            if (c > 0 && c <= 10) cfg->fetch_count = c;
        } else if (strcmp(key, "FETCH_MAX") == 0) {
            int m = atoi(val);
            if (m > 0 && m <= 200) cfg->fetch_max = m;
        } else if (strcmp(key, "LOCAL_IMAGES_DIR") == 0) {
            snprintf(cfg->local_dir, sizeof(cfg->local_dir), "%s", val);
        } else if (strcmp(key, "COLOR_CONFIG") == 0) {
            if (*val) {
                snprintf(g_color_config_path, sizeof(g_color_config_path), "%s", val);
                g_color_config_set = 1;
            }
		} else if (strcmp(key, "IMAGE_URL") == 0) {
			snprintf(cfg->image_url, sizeof(cfg->image_url), "%s", val);
		} else if (strcmp(key, "FAST") == 0) {
			cfg->fast = atoi(val) != 0;
		} else if (strcmp(key, "NET_STATS") == 0) {
			cfg->net_stats = atoi(val) != 0;
		} else if (strcmp(key, "CA") == 0) {
			snprintf(cfg->ca, sizeof(cfg->ca), "%s", val);
		} else if (strcmp(key, "WOLF") == 0) {
			cfg->wolf = atoi(val) != 0;
		} else if (strcmp(key, "DOTS") == 0) {
			cfg->dots = (strcmp(val, "auto") == 0) ? -1 : (atoi(val) != 0);
		} else if (strcmp(key, "STATS") == 0) {
			int count = 0;
			char *tok = strtok(val, ",");
            while (tok && count < MAX_STATS) {
                while (*tok == ' ' || *tok == '\t') tok++;
                if (*tok) {
                    snprintf(cfg->stats_keys[count], sizeof(cfg->stats_keys[count]), "%s", tok);
                    count++;
                }
                tok = strtok(NULL, ",");
            }
            if (count > 0) {
                cfg->stats_count = count;
            }
        }
    }
    fclose(f);

    if (cfg->local_dir[0]) {
        setenv("GLITCH_VARIANT_DIR", cfg->local_dir, 1);
        g_allow_any_variant = 1;
    }
    if (cfg->net_images == 0) {
        g_allow_any_variant = 1;
    }
}

static const char *default_variant_dir(char *buf, size_t buf_size) {
    const char *dir = getenv("GLITCH_VARIANT_DIR");
    if (dir && *dir) {
        snprintf(buf, buf_size, "%s", dir);
        return buf;
    }

    const char *home = getenv("HOME");
    if (!home || !*home) return NULL;

    snprintf(buf, buf_size, "%s/.config/glitch/variants", home);
    return buf;
}

static int is_png_name(const char *name) {
    if (!name) return 0;
    size_t len = strlen(name);
    if (len < 5) return 0;
    const char *ext = name + len - 4;
    return strcasecmp(ext, ".png") == 0;
}

/* Pick a variant (noise + matching PNG) from ~/.config/glitch/variants.
 * - If GLITCH_VARIANT matches a PNG, it wins and also drives GLITCH_NOISE.
 * - If GLITCH_NOISE is already set, we only try to attach a matching PNG.
 * - Otherwise, we pick a random available variant and set GLITCH_NOISE.
 * Returns 1 if it set img_buf to a readable image path, 0 otherwise.
 */
static int select_variant_image(int noise_locked, char *img_buf, size_t buf_size) {
    char dir_buf[512];
    const char *variant_dir = default_variant_dir(dir_buf, sizeof(dir_buf));
    if (!variant_dir) return 0;

    const char *forced_variant = getenv("GLITCH_VARIANT");
    const char *forced_noise   = getenv("GLITCH_NOISE");

    /* Collect candidates in one pass */
    struct Cand {
        char name[256];
        char path[1024];
    };
    struct Cand noise_matches[128];
    struct Cand any_matches[256];
    int noise_count = 0, any_count = 0;
    char noise_hit_path[1024] = {0};
    int noise_hit = 0;

    DIR *d = opendir(variant_dir);
    if (!d) return 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (!is_png_name(ent->d_name)) continue;
        if (ent->d_name[0] == '.') continue;
        if (any_count < (int)(sizeof(any_matches) / sizeof(any_matches[0]))) {
            snprintf(any_matches[any_count].name, sizeof(any_matches[any_count].name), "%s", ent->d_name);
            snprintf(any_matches[any_count].path, sizeof(any_matches[any_count].path), "%s/%s", variant_dir, ent->d_name);
            any_count++;
        }
        char base[256] = {0};
        snprintf(base, sizeof(base), "%s", ent->d_name);
        char *dot = strrchr(base, '.');
        if (dot) *dot = '\0';
        if (*base) {
            for (int i = 0; noise_sets[i].name != NULL; ++i) {
                if (strcmp(base, noise_sets[i].name) == 0) {
                    if (noise_count < (int)(sizeof(noise_matches) / sizeof(noise_matches[0]))) {
                        snprintf(noise_matches[noise_count].name, sizeof(noise_matches[noise_count].name), "%s", base);
                        snprintf(noise_matches[noise_count].path, sizeof(noise_matches[noise_count].path), "%s/%s", variant_dir, ent->d_name);
                        noise_count++;
                    }
                    break;
                }
            }
            if (forced_variant && *forced_variant && strcmp(base, forced_variant) == 0) {
                snprintf(img_buf, buf_size, "%s/%s", variant_dir, ent->d_name);
                setenv("GLITCH_NOISE", base, 1);
                setenv("GLITCH_VARIANT", base, 1);
                closedir(d);
                return 1;
            }
            if (forced_noise && *forced_noise && strcmp(base, forced_noise) == 0 && noise_locked &&
                !noise_hit) {
                /* keep looking: GLITCH_VARIANT, if set, wins wherever it is listed */
                snprintf(noise_hit_path, sizeof(noise_hit_path), "%s/%s", variant_dir, ent->d_name);
                noise_hit = 1;
            }
        }
    }
    closedir(d);

    if (noise_hit) {
        snprintf(img_buf, buf_size, "%s", noise_hit_path);
        return 1;
    }

    if (noise_count > 0 && !noise_locked) {
        int idx = rng_range(noise_count);
        snprintf(img_buf, buf_size, "%s", noise_matches[idx].path);
        setenv("GLITCH_NOISE", noise_matches[idx].name, 1);
        setenv("GLITCH_VARIANT", noise_matches[idx].name, 1);
        return 1;
    }

    if (g_allow_any_variant && any_count > 0) {
        int idx = rng_range(any_count);
        snprintf(img_buf, buf_size, "%s", any_matches[idx].path);
        if (!noise_locked) {
            char base[256] = {0};
            snprintf(base, sizeof(base), "%s", any_matches[idx].name);
            char *dot = strrchr(base, '.');
            if (dot) *dot = '\0';
            if (*base) {
                setenv("GLITCH_NOISE", base, 1);
                setenv("GLITCH_VARIANT", base, 1);
            }
        }
        return 1;
    }

    return 0;
}

static void init_noise_mode(void) {
    const char *mode = getenv("GLITCH_NOISE");
    active_noise = NULL;

    if (!mode || !*mode) {
        const NoiseSet *pick = pick_noise_by_hash(NULL);
        active_noise = pick;
    } else {
        for (int i = 0; noise_sets[i].name != NULL; ++i) {
            if (strcmp(mode, noise_sets[i].name) == 0) {
                active_noise = &noise_sets[i];
                break;
            }
        }

        if (!active_noise) {
            /* unknown mode -> deterministic pick from the catalogue */
            const NoiseSet *pick = pick_noise_by_hash(mode);
            active_noise = pick;
        }
    }

    if (!active_noise) {
        active_noise = &noise_sets[0];
    }

    int mask = mask_for_noise(active_noise->name);
    if (mask >= 0) {
        g_mask_shape = mask;
    } else {
        init_mask_shape();       /* random polygonal mask each run */
    }
}

static void init_symbol(void) {
    const char *sym = getenv("GLITCH_CHAR");
    if (sym && *sym) {
        user_char = *sym;      /* first byte only */
    }
}

static int term_columns(void) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        return ws.ws_col;
    }
    const char *env = getenv("COLUMNS");
    if (env) {
        int c = atoi(env);
        if (c > 0) return c;
    }
    return 80;
}

static void print_entropy_footer(int img_gap) {
    const char *label = "ENTROPY:";
    const char *bar_color = bg_code(0); /* darkest palette entry */
    if (!bar_color || !*bar_color) bar_color = BG1;
    char bar_color_fg[COLOR_CODE_LEN];
    bg_to_fg(bar_color, bar_color_fg, sizeof(bar_color_fg));
    const int label_field = 6; /* matches stat label width */
    const int pipe_col = 1 + label_field + 2; /* space + label + gap */
    int pad = SHAPE_COLS + img_gap;
    int cols = term_columns();
    int label_len = (int)strlen(label);
    int sep_spaces = pipe_col - (1 + label_len);
    if (sep_spaces < 0) sep_spaces = 0;

    double pct = (double)g_entropy_current / (double)ENTROPY_TARGET_BYTES;
    if (pct > 1.0) pct = 1.0;
    int percent = (int)(pct * 100.0 + 0.5);
    size_t remaining = (g_entropy_current >= ENTROPY_TARGET_BYTES) ? 0 : (ENTROPY_TARGET_BYTES - g_entropy_current);
    int runs_left = (int)((remaining + ENTROPY_ADD_BYTES - 1) / ENTROPY_ADD_BYTES);
    if (runs_left < 0) runs_left = 0;
    int eta_sec = runs_left; /* coarse estimate: one run ~ one unit */

    char suffix[64];
    (void)eta_sec;
    snprintf(suffix, sizeof(suffix), "%3d%%", percent);
    int suffix_len = (int)strlen(suffix);

    /* keep headroom so the bar doesn't wrap */
    int prefix = 1 + label_len + sep_spaces + 3; /* space + label + sep + "|_ " */
    int available = cols - pad - prefix - 2 - suffix_len; /* minus [] and suffix */
    if (available < 6) return;
    const int cell_width = 2;
    const int max_bar_cells = 16;
    int available_for_bar = available / 3; /* keep the bar compact so the suffix stays close */
    int bar_cells = available_for_bar / cell_width;
    if (bar_cells < 4) bar_cells = 4;
    if (bar_cells > max_bar_cells) bar_cells = max_bar_cells;
    if (bar_cells * cell_width > available) {
        bar_cells = available / cell_width;
        if (bar_cells < 1) bar_cells = 1;
    }

    int filled = (int)(pct * (double)bar_cells + 0.5);
    if (filled > bar_cells) filled = bar_cells;

    const char *palette_bg[4] = { bg_code(0), bg_code(1), bg_code(2), bg_code(3) };
    char palette_fg[4][COLOR_CODE_LEN];
    for (int i = 0; i < 4; ++i) {
        if (!palette_bg[i] || !*palette_bg[i]) {
            palette_bg[i] = palette_bg[0] ? palette_bg[0] : BG1;
        }
        bg_to_fg(palette_bg[i], palette_fg[i], sizeof(palette_fg[i]));
    }

    int label_pad = pad; /* match stat indent */
    if (label_pad < 0) label_pad = 0;
    for (int i = 0; i < label_pad; ++i) putchar(' ');
    const char *sep_fg = (bar_color_fg[0] != '\0') ? bar_color_fg : fg_code(3);
    printf(" %s\033[2m%s%*s", fg_code(3), label, sep_spaces, "");
    if (sep_fg && *sep_fg) printf("%s", sep_fg);
    printf("|\033[0m\033[2m_\033[0m \033[2m[\033[0m");
    for (int i = 0; i < bar_cells; ++i) {
        int filled_cell = (i < filled);
        if (filled_cell) {
            int idx = rng_range(4);
            const char *cbg = palette_bg[idx];
            const char *cfg = palette_fg[idx];
            if ((!cbg || !*cbg) && bar_color && *bar_color) cbg = bar_color;
            if (!cfg || !*cfg) cfg = fg_code(idx % 4);
            if ((!cfg || !*cfg) && bar_color_fg[0]) cfg = bar_color_fg;
            if (cbg && *cbg) printf("%s", cbg);
            if (cfg && *cfg) printf("%s", cfg);
            printf("\033[2m█\033[0m "); /* dim block, keep spacing */
        } else {
            printf("  ");       /* match cell width when empty */
        }
    }
    printf(F_RESET "\033[2m]\033[0m \033[2m%s\033[0m\n", suffix);
}

/* ---------- cellular automata field ----------
 *
 * Instead of plain per-cell jitter the glyph field can be driven by a
 * cellular automaton. Two phases:
 *
 *   1. populate - the field starts empty and cells switch on one at a time in
 *      a random sequence drawn from the same entropy source the `entropy`
 *      subcommand uses (/dev/urandom, internal RNG fallback). The order is a
 *      Fisher-Yates shuffle keyed on those bytes, so every run fills in a
 *      different pattern.
 *   2. evolve - once the whole field is populated the automaton starts
 *      stepping, one generation per frame.
 *
 * The seed state also comes from entropy; when the active noise mode carries a
 * template the silhouette is stamped in as live cells so locked glyph modes
 * still read at frame 0.
 */

/* The field can run at braille-dot resolution: two dots across a cell and
 * four down, so the grid is sized for that. */
#define CA_COLS_MAX     (SHAPE_COLS * 2)
#define CA_ROWS_MAX     (MAX_STATS * 4)
#define CA_CELLS_MAX    (CA_COLS_MAX * CA_ROWS_MAX)
#define CA_SEED_PCT     38   /* live-cell density of the entropy seed */
#define CA_REVEAL_FRAMES 12  /* frames the populate phase spans */
#define CA_CYCLIC_STATES 4

enum {
    CA_OFF = 0,
    CA_LIFE,        /* Conway B3/S23 */
    CA_SEEDS,       /* B2/S  */
    CA_BRAIN,       /* Brian's Brain: on -> dying -> off */
    CA_CYCLIC,      /* cyclic CA, CA_CYCLIC_STATES colours */
    CA_ELEMENTARY   /* Wolfram elementary rule, scrolling upward */
};

typedef struct {
    const char *name;
    int kind;
    int rule;   /* elementary rule number; unused otherwise */
} CaMode;

static const CaMode ca_modes[] = {
    { "life",    CA_LIFE,       0   },
    { "seeds",   CA_SEEDS,      0   },
    { "brain",   CA_BRAIN,      0   },
    { "cyclic",  CA_CYCLIC,     0   },
    { "rule30",  CA_ELEMENTARY, 30  },
    { "rule90",  CA_ELEMENTARY, 90  },
    { "rule110", CA_ELEMENTARY, 110 },
    { "rule184", CA_ELEMENTARY, 184 },
    { NULL,      CA_OFF,        0   }
};

static int g_ca_kind = CA_OFF;
static int g_ca_rule = 0;
static const char *g_ca_name = "off";
static int g_ca_instant = 0;        /* --once: skip the populate animation */
static int g_ca_ready = 0;
static int g_ca_rows = 0;
static int g_ca_cols = 0;
static int g_ca_total = 0;
static int g_ca_revealed = 0;
static int g_ca_reveal_step = 1;
static int g_ca_stale = 0;
static unsigned char g_ca_grid[CA_CELLS_MAX];
static unsigned char g_ca_scratch[CA_CELLS_MAX];
static unsigned char g_ca_shown[CA_CELLS_MAX];
static unsigned short g_ca_order[CA_CELLS_MAX];
static unsigned char g_ca_age[CA_CELLS_MAX];  /* generations a cell has kept its state */
static uint64_t g_ca_hist[2];                  /* hashes of the last two generations */
static int g_ca_dots = 0;                      /* 1: draw the field in braille dots */

/* The wolf. She needs a stage at least this many rows tall. */
#define WOLF_MIN_ROWS 8
#define STAGE_COLS_MAX (SHAPE_COLS + IMG_PAD * 2 + IMG_DRAW_WIDTH)
static int g_wolf_enabled = 0;                 /* she runs this time */
static WolfStage g_wolf;
static WolfCell g_wolf_cells[MAX_STATS * STAGE_COLS_MAX];
static int g_wolf_cells_live = 0;              /* g_wolf_cells hold this frame's dots */
static volatile sig_atomic_t g_stop = 0;       /* SIGINT/SIGTERM: finish the frame and leave */

static int frame_rows(int stat_count) {
    int rows = stat_count;
    if (g_wolf_enabled && rows < WOLF_MIN_ROWS) rows = WOLF_MIN_ROWS;
    if (rows > MAX_STATS) rows = MAX_STATS;
    return rows;
}

static int ca_mode_count(void) {
    int n = 0;
    while (ca_modes[n].name != NULL) n++;
    return n;
}

/* Resolve GLITCH_CA / the CA config key. "off" disables, "random" (or an
 * unknown name) picks one for this run. */
static void init_ca_mode(const char *want) {
    if (!want || !*want) want = "random";

    if (strcmp(want, "off") == 0 || strcmp(want, "0") == 0 || strcmp(want, "none") == 0) {
        g_ca_kind = CA_OFF;
        g_ca_name = "off";
        if (getenv("GLITCH_DEBUG")) {
            fprintf(stderr, "[glitch] automaton: off\n");
        }
        return;
    }

    const CaMode *pick = NULL;
    if (strcmp(want, "random") != 0 && strcmp(want, "1") != 0 && strcmp(want, "on") != 0) {
        for (int i = 0; ca_modes[i].name != NULL; ++i) {
            if (strcmp(want, ca_modes[i].name) == 0) {
                pick = &ca_modes[i];
                break;
            }
        }
    }
    if (!pick) {
        pick = &ca_modes[rng_range(ca_mode_count())];
    }

    g_ca_kind = pick->kind;
    g_ca_rule = pick->rule;
    g_ca_name = pick->name;
    g_ca_ready = 0;

    if (getenv("GLITCH_DEBUG")) {
        fprintf(stderr, "[glitch] automaton: %s\n", g_ca_name);
    }
}

static unsigned char ca_elementary_next(const unsigned char *row, int x) {
    int l = row[(x - 1 + g_ca_cols) % g_ca_cols] ? 1 : 0;
    int c = row[x] ? 1 : 0;
    int r = row[(x + 1) % g_ca_cols] ? 1 : 0;
    return (unsigned char)((g_ca_rule >> ((l << 2) | (c << 1) | r)) & 1);
}

/* Count neighbours in `state` on the torus. */
static int mask_inside(int shape, int x, int y, int width, int total_rows);

static int ca_neighbours(int x, int y, int state) {
    int n = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            int nx = (x + dx + g_ca_cols) % g_ca_cols;
            int ny = (y + dy + g_ca_rows) % g_ca_rows;
            if (g_ca_grid[ny * g_ca_cols + nx] == (unsigned char)state) n++;
        }
    }
    return n;
}

/* Sprinkle live cells from fresh entropy; used for the initial seed and to
 * revive a field that has stalled. */
static void ca_sprinkle(int pct) {
    unsigned char bytes[CA_CELLS_MAX];
    get_random_bytes(bytes, (size_t)g_ca_total);
    int states = (g_ca_kind == CA_CYCLIC) ? CA_CYCLIC_STATES : 2;
    for (int i = 0; i < g_ca_total; ++i) {
        if (states > 2) {
            g_ca_grid[i] = (unsigned char)(bytes[i] % (unsigned)states);
            g_ca_age[i] = 0;
        } else if ((bytes[i] % 100u) < (unsigned)pct) {
            if (!g_ca_grid[i]) g_ca_age[i] = 0;
            g_ca_grid[i] = 1;
        }
    }
}

/* Stamp the active noise template in as live cells. */
static void ca_stamp_template(void) {
    if (!active_noise) return;
    int sx = g_ca_dots ? 2 : 1, sy = g_ca_dots ? 4 : 1;
    for (int y = 0; y * sy < g_ca_rows && y < LINES; ++y) {
        const char *tmpl = active_noise->rows[y];
        if (!tmpl) continue;
        int len = (int)strlen(tmpl);
        for (int x = 0; x < len && x * sx < g_ca_cols; ++x) {
            if (tmpl[x] == ' ') continue;
            for (int dy = 0; dy < sy && y * sy + dy < g_ca_rows; ++dy) {
                for (int dx = 0; dx < sx && x * sx + dx < g_ca_cols; ++dx) {
                    g_ca_grid[(y * sy + dy) * g_ca_cols + x * sx + dx] = 1;
                }
            }
        }
    }
}

/* Launch gliders from random spots on the torus, each in one of the four
 * diagonal headings. Life only: elsewhere the shape means nothing. */
static void ca_launch_gliders(int n) {
    static const char glider[3][4] = { ".#.", "..#", "###" };
    if (g_ca_kind != CA_LIFE || g_ca_cols < 3 || g_ca_rows < 3) return;

    for (int k = 0; k < n; ++k) {
        unsigned char b[3];
        get_random_bytes(b, sizeof(b));
        int ox = b[0] % g_ca_cols, oy = b[1] % g_ca_rows;
        int fx = b[2] & 1, fy = (b[2] >> 1) & 1;
        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 3; ++x) {
                int gx = (ox + x) % g_ca_cols, gy = (oy + y) % g_ca_rows;
                int idx = gy * g_ca_cols + gx;
                int on = glider[fy ? 2 - y : y][fx ? 2 - x : x] == '#';
                g_ca_grid[idx] = (unsigned char)on;
                g_ca_age[idx] = 0;
                g_ca_shown[idx] = 1;
            }
        }
    }
}

static void ca_seed(void) {
    unsigned char coin = 0;

    memset(g_ca_grid, 0, sizeof(g_ca_grid));
    memset(g_ca_age, 0, sizeof(g_ca_age));
    memset(g_ca_hist, 0, sizeof(g_ca_hist));

    if (g_ca_kind == CA_ELEMENTARY) {
        unsigned char bytes[CA_COLS_MAX];
        get_random_bytes(bytes, (size_t)g_ca_cols);
        get_random_bytes(&coin, 1);
        if (coin & 1u) {
            /* single live cell: the classic fractal cone */
            g_ca_grid[g_ca_cols / 2] = 1;
        } else {
            int live = 0;
            for (int x = 0; x < g_ca_cols; ++x) {
                g_ca_grid[x] = (unsigned char)(bytes[x] & 1u);
                live += g_ca_grid[x];
            }
            if (!live) g_ca_grid[g_ca_cols / 2] = 1;
        }
        for (int y = 1; y < g_ca_rows; ++y) {
            const unsigned char *prev = &g_ca_grid[(y - 1) * g_ca_cols];
            unsigned char *dst = &g_ca_grid[y * g_ca_cols];
            for (int x = 0; x < g_ca_cols; ++x) {
                dst[x] = ca_elementary_next(prev, x);
            }
        }
        return;
    }

    ca_sprinkle(CA_SEED_PCT);
    ca_stamp_template();
}

/* Fisher-Yates over the cell indices, keyed on entropy bytes. This is the
 * order the field populates in; it is cosmetic, so the slight modulo bias is
 * not worth rejection sampling. */
static void ca_shuffle_order(void) {
    unsigned char bytes[CA_CELLS_MAX * 2];

    for (int i = 0; i < g_ca_total; ++i) {
        g_ca_order[i] = (unsigned short)i;
    }
    get_random_bytes(bytes, (size_t)g_ca_total * 2);
    for (int i = g_ca_total - 1; i > 0; --i) {
        unsigned int r = ((unsigned int)bytes[i * 2] << 8) | (unsigned int)bytes[i * 2 + 1];
        int j = (int)(r % (unsigned int)(i + 1));
        unsigned short tmp = g_ca_order[i];
        g_ca_order[i] = g_ca_order[j];
        g_ca_order[j] = tmp;
    }
}

static void ca_step(void) {
    if (g_ca_kind == CA_ELEMENTARY) {
        /* scroll up one row and grow a new generation at the bottom */
        unsigned char last[CA_COLS_MAX];
        memcpy(last, &g_ca_grid[(g_ca_rows - 1) * g_ca_cols], (size_t)g_ca_cols);
        if (g_ca_rows > 1) {
            memmove(g_ca_grid, g_ca_grid + g_ca_cols,
                    (size_t)((g_ca_rows - 1) * g_ca_cols));
            memmove(g_ca_age, g_ca_age + g_ca_cols,
                    (size_t)((g_ca_rows - 1) * g_ca_cols));
        }
        /* age = how far a row has scrolled up from where it was born */
        for (int i = 0; i < (g_ca_rows - 1) * g_ca_cols; ++i) {
            if (g_ca_age[i] < 255) g_ca_age[i]++;
        }
        unsigned char *dst = &g_ca_grid[(g_ca_rows - 1) * g_ca_cols];
        for (int x = 0; x < g_ca_cols; ++x) {
            dst[x] = ca_elementary_next(last, x);
            g_ca_age[(g_ca_rows - 1) * g_ca_cols + x] = 0;
        }
        return;
    }

    int live = 0;
    for (int y = 0; y < g_ca_rows; ++y) {
        for (int x = 0; x < g_ca_cols; ++x) {
            int idx = y * g_ca_cols + x;
            unsigned char v = g_ca_grid[idx];
            unsigned char nv = v;

            switch (g_ca_kind) {
                case CA_LIFE: {
                    int n = ca_neighbours(x, y, 1);
                    nv = (unsigned char)(v ? (n == 2 || n == 3) : (n == 3));
                    break;
                }
                case CA_SEEDS: {
                    int n = ca_neighbours(x, y, 1);
                    nv = (unsigned char)(!v && n == 2);
                    break;
                }
                case CA_BRAIN: {
                    if (v == 1) nv = 2;              /* on -> dying */
                    else if (v == 2) nv = 0;         /* dying -> off */
                    else nv = (unsigned char)(ca_neighbours(x, y, 1) == 2);
                    break;
                }
                case CA_CYCLIC: {
                    unsigned char want = (unsigned char)((v + 1) % CA_CYCLIC_STATES);
                    nv = ca_neighbours(x, y, want) > 0 ? want : v;
                    break;
                }
                default:
                    break;
            }
            g_ca_scratch[idx] = nv;
            if (nv) live++;
            /* age counts generations in the same state; a Brian's Brain
             * cell going on -> dying keeps aging, so it reads as fading */
            if (!nv) {
                g_ca_age[idx] = 0;
            } else if (nv == v || (g_ca_kind == CA_BRAIN && nv == 2)) {
                if (g_ca_age[idx] < 255) g_ca_age[idx]++;
            } else {
                g_ca_age[idx] = 0;
            }
        }
    }

    /* stalled: the same field as one or two generations ago (still lifes
     * and blinkers) */
    uint64_t h = XXH64(g_ca_scratch, (size_t)g_ca_total, 0);
    if (h == g_ca_hist[0] || h == g_ca_hist[1]) {
        g_ca_stale++;
    } else {
        g_ca_stale = 0;
    }
    g_ca_hist[1] = g_ca_hist[0];
    g_ca_hist[0] = h;
    memcpy(g_ca_grid, g_ca_scratch, (size_t)g_ca_total);

    /* A small torus settles quickly - top it back up from entropy (Life gets
     * a fleet of gliders as well) rather than freezing for the rest of the
     * run. */
    if (live == 0 || g_ca_stale >= 2) {
        if (g_ca_kind == CA_LIFE && g_ca_dots) {
            ca_launch_gliders(3);
            ca_sprinkle(CA_SEED_PCT / 4);
        } else {
            ca_sprinkle(CA_SEED_PCT / 2);
        }
        g_ca_stale = 0;
    }
}

/* Called once per frame before any row is filled. */
static void ca_begin_frame(int rows, int cols) {
    if (g_ca_kind == CA_OFF) return;

    if (g_ca_dots) {
        rows *= 4;
        cols *= 2;
    }
    if (rows < 1) rows = 1;
    if (rows > CA_ROWS_MAX) rows = CA_ROWS_MAX;
    if (cols < 1) cols = 1;
    if (cols > CA_COLS_MAX) cols = CA_COLS_MAX;

    if (!g_ca_ready || rows != g_ca_rows || cols != g_ca_cols) {
        g_ca_rows = rows;
        g_ca_cols = cols;
        g_ca_total = rows * cols;
        g_ca_stale = 0;
        ca_seed();
        ca_shuffle_order();
        memset(g_ca_shown, 0, sizeof(g_ca_shown));
        g_ca_revealed = 0;
        g_ca_reveal_step = (g_ca_total + CA_REVEAL_FRAMES - 1) / CA_REVEAL_FRAMES;
        if (g_ca_reveal_step < 1) g_ca_reveal_step = 1;
        g_ca_ready = 1;
        if (g_ca_instant) {
            memset(g_ca_shown, 1, (size_t)g_ca_total);
            g_ca_revealed = g_ca_total;
        }
        return;
    }

    if (g_ca_revealed < g_ca_total) {
        int target = g_ca_revealed + g_ca_reveal_step;
        if (target > g_ca_total) target = g_ca_total;
        for (; g_ca_revealed < target; ++g_ca_revealed) {
            g_ca_shown[g_ca_order[g_ca_revealed]] = 1;
        }
        return; /* hold the automaton until the field is populated */
    }

    ca_step();
}

static char ca_glyph(int idx, int x, int y, const char *chars, int charset_len) {
    if (!g_ca_shown[idx]) return ' ';

    unsigned char v = g_ca_grid[idx];

    if (g_ca_kind == CA_CYCLIC) {
        if (user_char) return v ? user_char : ' ';
        return chars[v % (unsigned)charset_len];
    }
    if (!v) return ' ';
    if (g_ca_kind == CA_BRAIN && v == 2) {
        return user_char ? user_char : chars[charset_len - 1];
    }
    if (user_char) return user_char;

    /* Live cells shimmer through the mode's charset without strobing. */
    unsigned int h = (unsigned int)x * 73856093u
                   ^ (unsigned int)y * 19349663u
                   ^ (unsigned int)(g_frame_counter / 3u) * 83492791u;
    return chars[h % (unsigned)charset_len];
}

/* Render one automaton row into `out`. Returns 0 when the automaton is not
 * driving the field. */
static int ca_fill_row(int line, char *out, int width) {
    if (g_ca_kind == CA_OFF || !g_ca_ready) return 0;
    if (line < 0 || line >= g_ca_rows) return 0;

    const char *chars = (active_noise && active_noise->chars && *active_noise->chars)
                      ? active_noise->chars : "@#%*&";
    int charset_len = (int)strlen(chars);

    for (int x = 0; x < width; ++x) {
        out[x] = (x < g_ca_cols) ? ca_glyph(line * g_ca_cols + x, x, line, chars, charset_len)
                                 : ' ';
    }
    out[width] = '\0';
    return 1;
}

/* ---------- the field in braille dots ---------- */

/* Dot colours run from newborn (bright) to old (sunk toward the row's
 * background), plus one for Brian's Brain's dying cells. Built from each
 * row's own foreground and background so they suit the palette. */
#define TONES 7
#define TONE_DYING (TONES - 1)
static char g_tone_codes[4][TONES][COLOR_CODE_LEN];
static int g_tones_ready = 0;

static int code_rgb(const char *code, int *r, int *g, int *b) {
    int kind;
    return code && sscanf(code, "\033[%d;2;%d;%d;%dm", &kind, r, g, b) == 4;
}

static void build_tones(void) {
    static const double toward_white[4] = { 0.60, 0.35, 0.15, 0.0 };
    static const double toward_bg[3] = { 0.25, 0.45, 0.62 };

    for (int i = 0; i < 4; ++i) {
        int fr = 220, fg = 220, fb = 230, br = 0, bgc = 0, bb = 0;
        code_rgb(fg_code(i), &fr, &fg, &fb);
        code_rgb(bg_code(i), &br, &bgc, &bb);
        for (int t = 0; t < TONES; ++t) {
            int r, g, b;
            if (t < 4) {
                mix_rgb(fr, fg, fb, 255, 255, 255, toward_white[t], &r, &g, &b);
            } else {
                mix_rgb(fr, fg, fb, br, bgc, bb, toward_bg[t - 4], &r, &g, &b);
            }
            make_color_code(g_tone_codes[i][t], sizeof(g_tone_codes[i][t]), 0, r, g, b);
        }
    }
    g_tones_ready = 1;
}

static int age_tone(int age) {
    if (age <= 0) return 0;
    if (age == 1) return 1;
    if (age < 4) return 2;
    if (age < 8) return 3;
    if (age < 16) return 4;
    return 5;
}

static uint8_t braille_bit(int dx, int dy) {
    static const uint8_t bits[4][2] = { { 0x01, 0x08 }, { 0x02, 0x10 }, { 0x04, 0x20 }, { 0x40, 0x80 } };
    return bits[dy][dx];
}

/* The 2x4 dots of field cell (cx, cy): their braille bits and the tone of
 * the youngest live dot. Returns 0 when the field is not in dots. */
static int ca_dot_cell(int cx, int cy, uint8_t *bits, int *tone) {
    *bits = 0;
    *tone = 0;
    if (!g_ca_dots || g_ca_kind == CA_OFF || !g_ca_ready) return 0;

    int youngest = 256, dying = 0;
    int votes[CA_CYCLIC_STATES] = { 0 };
    for (int dy = 0; dy < 4; ++dy) {
        int y = cy * 4 + dy;
        if (y < 0 || y >= g_ca_rows) continue;
        for (int dx = 0; dx < 2; ++dx) {
            int x = cx * 2 + dx;
            if (x < 0 || x >= g_ca_cols) continue;
            int idx = y * g_ca_cols + x;
            unsigned char v = g_ca_grid[idx];
            if (!g_ca_shown[idx] || !v) continue;
            *bits |= braille_bit(dx, dy);
            if (g_ca_kind == CA_CYCLIC) {
                votes[v % CA_CYCLIC_STATES]++;
            } else if (g_ca_kind == CA_BRAIN && v == 2) {
                dying = 1;
            } else if (g_ca_age[idx] < youngest) {
                youngest = g_ca_age[idx];
            }
        }
    }

    if (g_ca_kind == CA_CYCLIC) {
        static const int state_tone[CA_CYCLIC_STATES] = { 0, 0, 3, 5 };
        int best = 1;
        for (int st = 2; st < CA_CYCLIC_STATES; ++st) {
            if (votes[st] > votes[best]) best = st;
        }
        *tone = state_tone[best];
    } else if (youngest < 256) {
        *tone = age_tone(youngest);
    } else if (dying) {
        *tone = TONE_DYING;
    }
    return 1;
}

static void put_braille(uint8_t bits) {
    putchar(0xE2);
    putchar(0xA0 | (bits >> 6));
    putchar(0x80 | (bits & 0x3F));
}

static void put_fg_rgb(uint32_t rgb) {
    printf("\033[38;2;%u;%u;%um", (unsigned)(rgb >> 16) & 255u, (unsigned)(rgb >> 8) & 255u,
           (unsigned)rgb & 255u);
}

/* One field row in braille dots, under the same mask as the glyph field. The
 * wolf's cells (braille stage only) are drawn over the field. */
static void print_dot_row(int row, int width, int palette_idx, int total_rows,
                          const WolfCell *wolf) {
    const char *bg = bg_code(palette_idx);
    int inside_prev = 0, tone_prev = -1;

    if (!g_tones_ready) build_tones();
    for (int x = 0; x < width; ++x) {
        int inside = mask_inside(g_mask_shape, x, row, width, total_rows);
        if (inside && !inside_prev) {
            if (bg && *bg) printf("%s", bg);
        } else if (!inside && inside_prev) {
            printf(F_RESET);
            tone_prev = -1;
        }
        inside_prev = inside;

        if (wolf && wolf[x].bits) {
            put_fg_rgb(wolf[x].rgb);
            put_braille(wolf[x].bits);
            tone_prev = -1;
            continue;
        }
        uint8_t bits;
        int tone;
        if (inside && ca_dot_cell(x, row, &bits, &tone) && bits) {
            if (tone != tone_prev) {
                printf("%s", g_tone_codes[palette_idx][tone]);
                tone_prev = tone;
            }
            put_braille(bits);
        } else {
            putchar(' ');
        }
    }
    printf(F_RESET);
}

/*
 * Fill one glyph row:
 * - If the mode has a template, use it as a mask.
 * - If user_char is set, use it for non-space cells and animate them
 *   deterministically using g_frame_counter so veins appear to "flow".
 * - Otherwise, use the mode's charset with mild random jitter.
 */
static void fill_noise_row(int line, char *out, int width) {
    if (!active_noise) {
        active_noise = &noise_sets[0];
    }

    if (ca_fill_row(line, out, width)) {
        return;
    }

    const char *chars = active_noise->chars;
    if (!chars || !*chars) {
        chars = "@#%*&";
    }
    int charset_len = (int)strlen(chars);

    const char *tmpl = NULL;
    if (line >= 0 && line < LINES) {
        tmpl = active_noise->rows[line];
    }

    /* No template: full noise field */
    if (!tmpl) {
        for (int i = 0; i < width; ++i) {
            if (user_char) {
                int phase = (int)((g_frame_counter + line + i) % 5);
                out[i] = (phase < 3) ? user_char : ' ';
            } else {
                out[i] = chars[rng_range(charset_len)];
            }
        }
        out[width] = '\0';
        return;
    }

    /* Start with the template silhouette */
    int len = (int)strlen(tmpl);
    if (len > width) len = width;

    memcpy(out, tmpl, len);
    for (int i = len; i < width; ++i) {
        out[i] = ' ';
    }

    if (user_char) {
        /* Custom symbol mode:
         * - Template defines where veins are.
         * - Phase function makes them pulse / flow.
         */
        for (int i = 0; i < width; ++i) {
            if (out[i] == ' ') {
                continue;
            }
            int phase = (int)((g_frame_counter + line + i) % 6);
            if (phase == 0) {
                out[i] = ' ';
            } else {
                out[i] = user_char;
            }
        }
    } else {
        /* Normal mode: template + light random jitter */
        int jitter_pct = JITTER_PCT;
        if (tmpl) {
            jitter_pct = JITTER_PCT / 4; /* keep symbol recognizable */
            if (jitter_pct < 1) jitter_pct = 1;
        }
        for (int i = 0; i < width; ++i) {
            if (out[i] == ' ') continue;
            if ((rng_range(100)) < jitter_pct && charset_len > 0) {
                out[i] = chars[rng_range(charset_len)];
            }
        }
    }

    out[width] = '\0';
}

static int mask_inside(int shape, int x, int y, int width, int total_rows) {
    if (width <= 1 || total_rows <= 1) return 1;

    double a = (width - 1) / 2.0;
    double b = (total_rows - 1) / 2.0;
    double cx = a;
    double cy = b;

    double dx = x - cx;
    double dy = y - cy;
    double adx = dx < 0 ? -dx : dx;
    double ady = dy < 0 ? -dy : dy;

    switch (shape) {
        case MASK_RECT:
            return 1;
        case MASK_ELLIPSE: {
            double v = (dx * dx) / (a * a) + (dy * dy) / (b * b);
            return v <= 1.0;
        }
        case MASK_DIAMOND:
            return (adx / a + ady / b) <= 1.0;
        case MASK_TRI_UP: {
            double span = (double)y / (double)(total_rows - 1);
            double half = a * (1.0 - span);
            return adx <= half;
        }
        case MASK_TRI_DOWN: {
            double span = (double)(total_rows - 1 - y) / (double)(total_rows - 1);
            double half = a * (1.0 - span);
            return adx <= half;
        }
        case MASK_TRI_LEFT: {
            double span = (double)x / (double)(width - 1);
            double half = b * (1.0 - span);
            return ady <= half;
        }
        case MASK_TRI_RIGHT: {
            double span = (double)(width - 1 - x) / (double)(width - 1);
            double half = b * (1.0 - span);
            return ady <= half;
        }
        case MASK_TRAP_UP: {
            double t = (double)y / (double)(total_rows - 1);
            double half = a * (0.6 + 0.4 * t); /* narrow top, wide bottom */
            return adx <= half;
        }
        case MASK_TRAP_DOWN: {
            double t = (double)(total_rows - 1 - y) / (double)(total_rows - 1);
            double half = a * (0.6 + 0.4 * t); /* narrow bottom, wide top */
            return adx <= half;
        }
        case MASK_TRAP_LEFT: {
            double t = (double)x / (double)(width - 1);
            double half = b * (0.6 + 0.4 * t);
            return ady <= half;
        }
        case MASK_TRAP_RIGHT: {
            double t = (double)(width - 1 - x) / (double)(width - 1);
            double half = b * (0.6 + 0.4 * t);
            return ady <= half;
        }
        case MASK_HOURGLASS: {
            double m = ady / b;
            if (m > 1.0) m = 1.0;
            double half = a * (0.25 + 0.75 * m);
            return adx <= half;
        }
        case MASK_HEX: {
            double hband = b / 3.0;
            if (ady <= hband) return 1;
            double shrink = (ady - hband) / hband;
            double half = a * (1.0 - shrink);
            return adx <= half && shrink <= 1.0;
        }
        case MASK_OCT: {
            double corner = (a < b ? a : b) * 0.35;
            if ((adx <= a - corner && ady <= b) || (ady <= b - corner && adx <= a)) return 1;
            return (adx + ady) <= (a + b - corner);
        }
        case MASK_CHEV_UP:
            return dy <= 0 && ady >= (adx * (b / a) * 0.6);
        case MASK_CHEV_DOWN:
            return dy >= 0 && ady >= (adx * (b / a) * 0.6);
        case MASK_CHEV_LEFT:
            return dx <= 0 && adx >= (ady * (a / b) * 0.6);
        case MASK_CHEV_RIGHT:
            return dx >= 0 && adx >= (ady * (a / b) * 0.6);
        case MASK_WAVE: {
            double xn = dx / a; /* -1..1 */
            double yn = dy / b; /* signed */
            double wave = 0.35 * sin(3.14159 * xn);
            return (yn <= wave + 0.4) && (yn >= wave - 0.4);
        }
        case MASK_NOTCH_TOP: {
            double notch_h = b * 0.35;
            double notch_w = a * 0.35;
            if (y < notch_h && adx < notch_w) return 0;
            return 1;
        }
        case MASK_NOTCH_BOTTOM: {
            double notch_h = b * 0.35;
            double notch_w = a * 0.35;
            if ((total_rows - 1 - y) < notch_h && adx < notch_w) return 0;
            return 1;
        }
        case MASK_PILL: {
            double r = (a < b ? a : b) * 0.6;
            if (adx <= a - r || ady <= b - r) return 1;
            return (adx - (a - r)) * (adx - (a - r)) + (ady - (b - r)) * (ady - (b - r)) <= r * r;
        }
        case MASK_STAIRS_UP: {
            double step = (double)(y) / (double)(total_rows - 1);
            double limit = step * (double)(width);
            return x <= limit;
        }
        case MASK_STAIRS_DOWN: {
            double step = (double)(total_rows - 1 - y) / (double)(total_rows - 1);
            double limit = step * (double)(width);
            return x <= limit;
        }
        case MASK_CROSS: {
            double t = 0.18 * (a < b ? a : b);
            return (adx <= t) || (ady <= t);
        }
        case MASK_HASH: {
            double t = 0.12 * (a < b ? a : b);
            double xn = dx / a;
            double yn = dy / b;
            int vertical = (fabs(xn - 0.45) <= t / a) || (fabs(xn + 0.45) <= t / a);
            int horizontal = (fabs(yn - 0.45) <= t / b) || (fabs(yn + 0.45) <= t / b);
            return vertical || horizontal;
        }
        case MASK_JELLY: {
            double xn = dx / a;
            double yn = dy / b;
            /* Dome */
            if (yn < -0.1) {
                double dome = (xn * xn) + ((yn + 0.3) * (yn + 0.3) * 1.2);
                return dome <= 0.9;
            }
            /* Tentacles */
            if (yn <= 1.0) {
                double stripes[] = { -0.45, -0.2, 0.0, 0.2, 0.45 };
                double spread = 0.12;
                for (int i = 0; i < 5; ++i) {
                    if (fabs(xn - stripes[i]) <= spread) return 1;
                }
            }
            return 0;
        }
        case MASK_SPIRAL_SHELL: {
            double xn = dx / a;
            double yn = dy / b;
            double r = sqrt(xn * xn + yn * yn);
            if (r > 1.0) return 0;
            double angle = atan2(yn, xn);
            double two_pi = 6.28318530717958647692;
            if (angle < 0) angle += two_pi;
            double turns = angle / two_pi;
            double target = 0.15 + 0.65 * turns;
            double band = fabs(r - target);
            return (band <= 0.18) || (r <= 0.18);
        }
        case MASK_SWORD: {
            double xn = dx / a;
            double yn = dy / b;
            double blade = (fabs(xn) <= 0.18) && (yn <= 0.9) && (yn >= -0.9);
            double guard = (yn >= -0.05 && yn <= 0.1 && fabs(xn) <= 0.65);
            double pommel = (yn >= 0.7 && fabs(xn) <= 0.25);
            return blade || guard || pommel;
        }
        case MASK_XMARK: {
            double xn = dx / a;
            double yn = dy / b;
            double t = 0.18;
            return (fabs(yn - xn) <= t) || (fabs(yn + xn) <= t);
        }
        case MASK_DOLLAR: {
            double xn = dx / a;
            double yn = dy / b;
            double spine = fabs(xn) <= 0.18;
            double top = (xn * xn + (yn - 0.35) * (yn - 0.35)) <= 0.28;
            double bottom = (xn * xn + (yn + 0.35) * (yn + 0.35)) <= 0.28;
            return spine || top || bottom;
        }
        default:
            return 1;
    }
}

/* Print the noise row with a polygonal mask so the color block changes shape
 * each run (ellipse/diamond/triangles/rectangle), framing the PNG area.
 */
static void print_noise_row(const char *row_buf,
                            int width,
                            int palette_idx,
                            int row_idx,
                            int total_rows,
                            const WolfCell *wolf) {
    if (!row_buf || width <= 0) return;

    const char *bg = bg_code(palette_idx);
    int inside_prev = 0;

    printf("\033[2m"); /* dim noise */
    for (int x = 0; x < width; ++x) {
        int inside = mask_inside(g_mask_shape, x, row_idx, width, total_rows);

        if (inside && !inside_prev && bg && *bg) {
            printf("%s", bg);
        } else if (!inside && inside_prev) {
            printf(F_RESET "\033[2m");
        }

        inside_prev = inside;
        if (wolf && wolf[x].bits) {
            printf("\033[22m");
            put_fg_rgb(wolf[x].rgb);
            put_braille(wolf[x].bits);
            printf("\033[39;2m");
            continue;
        }
        char ch = row_buf[x];
        if (ch == '\0') ch = ' ';
        putchar(inside ? ch : ' ');
    }

    printf(F_RESET);
}

/* ---------- Kitty image support (PNG via file path) ---------- */

static int term_supports_kitty_images(void) {
#ifdef MINIMAL_BUILD
    return 0;
#else
    const char *term = getenv("TERM");
    const char *prog = getenv("TERM_PROGRAM");

    if (term) {
        if (strstr(term, "kitty") || strstr(term, "ghostty") || strstr(term, "wezterm")) {
            return 1;
        }
    }
    if (prog) {
        if (strstr(prog, "Ghostty") || strstr(prog, "WezTerm") || strstr(prog, "kitty")) {
            return 1;
        }
    }

    if (getenv("GLITCH_FORCE_KITTY")) {
        return 1;
    }

    return 0;
#endif
}

static const char b64_table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64_encode(const unsigned char *in, int len, char *out, int out_size) {
    int i = 0;
    int j = 0;

    while (i < len && (j + 4) < out_size) {
        int rem = len - i;
        uint32_t octet_a = in[i++];
        uint32_t octet_b = (rem > 1) ? in[i++] : 0;
        uint32_t octet_c = (rem > 2) ? in[i++] : 0;

        uint32_t triple = (octet_a << 16) | (octet_b << 8) | octet_c;

        out[j++] = b64_table[(triple >> 18) & 0x3F];
        out[j++] = b64_table[(triple >> 12) & 0x3F];
        out[j++] = (rem > 1) ? b64_table[(triple >> 6) & 0x3F] : '=';
        out[j++] = (rem > 2) ? b64_table[triple & 0x3F] : '=';
    }

    if (j < out_size) {
        out[j] = '\0';
    }

    return j;
}

static int readable_png(const char *path) {
    if (!path) return 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    unsigned char sig[8] = {0};
    ssize_t n = read(fd, sig, 8);
    close(fd);
    const unsigned char png_sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n < 8) return 0;
    return memcmp(sig, png_sig, 8) == 0;
}

/* Print a PNG using Kitty graphics protocol in "file" mode.
 * - path is not the raw image; it's base64(path) sent to the terminal.
 * - We assume PNG (f=100).
 */
/* ---------- Frame rendering ---------- */

static void
print_kitty_image_file(const char *path, int stat_rows)
{
#ifdef MINIMAL_BUILD
	(void)path;
	(void)stat_rows;
	return;
#else
	char b64[2048];
	int len, out_len;
	int img_rows, img_cols;
	int target_row, target_col;

	if (!path || !*path)
		return;
	if (!term_supports_kitty_images())
		return;
	if (stat_rows <= 0)
		stat_rows = 1;
	img_rows = stat_rows;
	img_cols = IMG_DRAW_WIDTH;

	target_row = FRAME_TOP_ROW + IMG_ROW;
	target_col = SHAPE_COLS + IMG_PAD + 1;
	if (target_col < 1)
		target_col = 1;

	len = (int)strlen(path);
	if (len <= 0 || len > 512)
		return;
	out_len = b64_encode((const unsigned char *)path, len, b64, sizeof(b64));
	if (out_len <= 0)
		return;

	printf("\033[s");
	printf("\033[%d;%dH", target_row, target_col);
	printf("\033_Ga=T,f=100,t=f,c=%d,r=%d,C=1,q=2;%s\033\\", img_cols, img_rows, b64);
	printf("\033[u");
	fflush(stdout);
#endif
}


/* Draw one frame from the cursor's current spot (the caller homes it).
 * Lines are cleared to their end rather than clearing the screen first, so
 * kitty images placed on earlier frames stay put and nothing flickers. */
static void print_frame(int frame,
                        const StatEntry *stats,
                        int stat_count,
                        int have_image) {
    (void)frame; /* using global g_frame_counter for animation */

    if (stat_count < 1) stat_count = 1;
    if (stat_count > MAX_STATS) stat_count = MAX_STATS;
    int rows = frame_rows(stat_count);

    int lane = have_image || g_wolf_enabled;
    int img_gap = lane ? (IMG_PAD * 2 + IMG_DRAW_WIDTH) : 1; /* left/right pad + image lane */

    ca_begin_frame(rows, SHAPE_COLS);

    for (int i = 0; i < rows; ++i) {
        int palette_idx = i % 4;
        const WolfCell *wrow = (g_wolf_cells_live && i < g_wolf.rows)
                             ? &g_wolf_cells[i * g_wolf.cols] : NULL;

        if (g_ca_dots && g_ca_kind != CA_OFF) {
            print_dot_row(i, SHAPE_COLS, palette_idx, rows, wrow);
        } else {
            char line_buf[SHAPE_COLS + 1];
            fill_noise_row(i, line_buf, SHAPE_COLS);
            print_noise_row(line_buf, SHAPE_COLS, palette_idx, i, rows, wrow);
        }
        print_img_gap_line(palette_idx, i, rows, img_gap, lane,
                           wrow ? wrow + SHAPE_COLS : NULL,
                           wrow ? g_wolf.cols - SHAPE_COLS : 0);
        if (i < stat_count) {
            const StatEntry *st = &stats[i];
            printf(" %s\033[2m%-6s  | %s\033[0m", fg_code(palette_idx), st->label, st->value);
        }
        printf("\033[K\n");
    }

    print_entropy_footer(img_gap);
    printf("\e[0m\033[K\n\033[J");
}









/* ---------- the wolf on stage ---------- */

static int g_wolf_kitty = 0;     /* her stage is kitty pixels rather than braille */
static WolfShot g_wolf_now;      /* this frame's shot */

/* Does the locale say UTF-8? Braille needs it. */
static int locale_is_utf8(void) {
    static const char *const vars[] = { "LC_ALL", "LC_CTYPE", "LANG" };
    for (size_t i = 0; i < sizeof(vars) / sizeof(vars[0]); ++i) {
        const char *v = getenv(vars[i]);
        if (!v || !*v) continue;
        char low[64];
        size_t n = 0;
        for (; v[n] && n < sizeof(low) - 1; ++n) low[n] = (char)tolower((unsigned char)v[n]);
        low[n] = '\0';
        return strstr(low, "utf-8") != NULL || strstr(low, "utf8") != NULL;
    }
    return 0;
}

/* Raise her stage once the frame's height is known. */
static void wolf_begin(int rows) {
    if (!g_wolf_enabled || g_wolf.on) return;
    uint32_t seed = 0;
    get_random_bytes(&seed, sizeof(seed));
    wolf_stage_init(&g_wolf, g_wolf_kitty, rows, SHAPE_COLS + IMG_PAD, IMG_DRAW_WIDTH,
                    FRAME_TOP_ROW + IMG_ROW, seed);
}

/* Pick this frame's shot. Braille cells are worked out now, because they are
 * printed with the field; kitty places her after the text, in wolf_show(). */
static void wolf_take(int tick, int still) {
    g_wolf_cells_live = 0;
    if (!g_wolf.on) return;
    wolf_shot(tick, still, &g_wolf_now);
    if (!g_wolf.kitty) {
        wolf_stage_cells(&g_wolf, &g_wolf_now, g_wolf_cells);
        g_wolf_cells_live = 1;
    }
}

static void wolf_show(void) {
    if (g_wolf.on && g_wolf.kitty) wolf_stage_kitty(&g_wolf, &g_wolf_now);
}

static void on_stop_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

/* ---------- --help, and terminals without escape sequences ---------- */

static void print_usage(FILE *out) {
    fputs("glitch " GLITCH_VERSION " - animated vaporwave system information\n"
          "\n"
          "Usage: glitch [options]\n"
          "       glitch gen-pass [len] | gen-keyfile [bytes]\n"
          "       glitch entropy [bytes] | entropy-cache [bytes]\n"
          "\n"
          "Options:\n"
          "  --once            show one frame and exit\n"
          "  --speed MS        frame delay in milliseconds (default 50)\n"
          "  --duration MS     total runtime in milliseconds; 0 runs until Ctrl-C\n"
          "                    (default: until the wolf has howled)\n"
          "  --ca NAME         automaton for the glyph field: off, random, life, seeds,\n"
          "                    brain, cyclic, rule30, rule90, rule110, rule184\n"
          "  --no-wolf         leave out the white wolf\n"
          "  --char C          draw the glyph field with the character C\n"
          "  --noise NAME      lock the noise set\n"
          "  --image-url URL   show the image at URL in the image lane (kitty graphics)\n"
          "  --fast            make no network calls (variants, images, network stats)\n"
          "  --no-net-stats    skip network stats\n"
          "  --fetch           refresh the variant images, then run\n"
          "  --fetch-only      refresh the variant images and exit\n"
          "  -h, --help        show this help and exit\n"
          "\n"
          "With TERM unset, empty or \"dumb\", glitch prints one frame of plain text.\n"
          "Settings live in ~/.config/glitch/; environment variables: man glitch\n", out);
}

/* The options that take a value (--shape is read and ignored, for old scripts). */
static int option_takes_value(const char *opt) {
    static const char *const takes_value[] = {
        "--speed", "--duration", "--shape", "--noise", "--char", "--ca", "--image-url",
    };
    for (size_t k = 0; k < sizeof(takes_value) / sizeof(takes_value[0]); ++k) {
        if (strcmp(opt, takes_value[k]) == 0) return 1;
    }
    return 0;
}

/* --help or -h anywhere among the options (an option's own value aside). */
static int wants_help(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) return 1;
        if (option_takes_value(argv[i])) ++i;
    }
    return 0;
}

/* A bad command line: say what and where, point at --help, exit status 2. */
static int usage_error(const char *what, const char *arg) {
    fprintf(stderr, "glitch: %s '%s'\nTry 'glitch --help'.\n", what, arg);
    return 2;
}

/* A whole decimal number in [lo, hi], or -1 (lo is never negative). */
static long parse_count(const char *s, long lo, long hi) {
    if (!s || !*s) return -1;
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno != 0 || *end != '\0' || v < lo || v > hi) return -1;
    return v;
}

/* A terminal that takes no escape sequences: TERM unset, empty or "dumb", as git and less read
 * it. glitch then prints one frame of plain text and no colors, cursor moves or images. */
static int term_is_dumb(void) {
    const char *term = getenv("TERM");
    return !term || !*term || strcmp(term, "dumb") == 0;
}

static void format_uptime_mem(const struct sysinfo *info, char *uptime_buf, size_t uptime_sz,
                              char *mem_buf, size_t mem_sz) {
    long uptime = info->uptime;
    int days    = uptime / 86400;
    int hours   = (uptime % 86400) / 3600;
    int minutes = (uptime % 3600) / 60;

    if (days > 0) {
        snprintf(uptime_buf, uptime_sz, "%dd %dh %dm", days, hours, minutes);
    } else if (hours > 0) {
        snprintf(uptime_buf, uptime_sz, "%dh %dm", hours, minutes);
    } else if (minutes > 0) {
        snprintf(uptime_buf, uptime_sz, "%dm", minutes);
    } else {
        snprintf(uptime_buf, uptime_sz, "%lds", uptime);
    }

    unsigned long long total =
        (unsigned long long)info->totalram * info->mem_unit;
    unsigned long long free_mem =
        (unsigned long long)(info->freeram + info->bufferram + info->freeswap) * info->mem_unit;

    double used_gib  = (double)(total - free_mem) / 1073741824.0;
    double total_gib = (double)total / 1073741824.0;

    snprintf(mem_buf, mem_sz, "%.2f GiB / %.2f GiB", used_gib, total_gib);
}

/* The frame in plain text: the logo's shape in noise glyphs, the stats beside it, the entropy
 * bar under them. */
static void print_plain_frame(const StatEntry *stats, int stat_count) {
    static const char glyphs[] = "@#%*&";
    if (stat_count < 0) stat_count = 0;
    if (stat_count > MAX_STATS) stat_count = MAX_STATS;
    int own = user_char && isprint((unsigned char)user_char);
    int label_w = 6;
    for (int i = 0; i < stat_count; ++i) {
        int n = (int)strlen(stats[i].label);
        if (n > label_w) label_w = n;
    }

    for (int i = 0; i < stat_count; ++i) {
        for (int x = 0; x < SHAPE_COLS; ++x) {
            int inside = mask_inside(g_mask_shape, x, i, SHAPE_COLS, stat_count);
            putchar(!inside ? ' ' : own ? user_char : glyphs[rng_range((int)sizeof(glyphs) - 1)]);
        }
        printf("  %-*s  | %s\n", label_w, stats[i].label, stats[i].value);
    }

    double pct = (double)g_entropy_current / (double)ENTROPY_TARGET_BYTES;
    if (pct > 1.0) pct = 1.0;
    enum { CELLS = 16 };
    char bar[CELLS + 1];
    int filled = (int)(pct * CELLS + 0.5);
    for (int i = 0; i < CELLS; ++i) bar[i] = i < filled ? '#' : '-';
    bar[CELLS] = '\0';
    printf("%*s  ENTROPY:|_ [%s] %3d%%\n", SHAPE_COLS, "", bar, (int)(pct * 100.0 + 0.5));
}

int main(int argc, char **argv) {
	if (wants_help(argc, argv)) {
		print_usage(stdout);
		return 0;
	}

	int once = 0;
    useconds_t delay = 50000; /* default 50ms */
    int noise_locked = 0;
    unsigned long duration_ms = 1800; /* default run ~1.8 seconds, or the wolf's script */
    int duration_set = 0;             /* the user picked a duration: it wins over the wolf */
	const char *cli_image_url = NULL;
	const char *cli_ca = NULL;
	int cli_no_wolf = 0;
	int cli_fast = 0;
	int cli_no_net_stats = 0;
	AppConfig cfg;
	load_app_config(&cfg);

    uint64_t seed = ((uint64_t)time(NULL) << 32) ^ (uint64_t)getpid();
    get_random_bytes(&seed, sizeof(seed));
    rng_seed(seed);
    init_mask_shape();

    const char *env_noise = getenv("GLITCH_NOISE");
    if (env_noise && *env_noise) {
        noise_locked = 1;
    }

    /* env override for speed */
    char *env = getenv("GLITCH_SPEED");
    if (env) {
        int ms = atoi(env);
        if (ms > 0) {
            delay = (useconds_t)ms * 1000;
        }
    }

    char *env_duration = getenv("GLITCH_DURATION_MS");
    if (env_duration) {
        long ms = atol(env_duration);
        if (ms >= 0) {
            duration_ms = (unsigned long)ms;
            duration_set = 1;
        }
    }

    /* subcommands for entropy/passphrase/keyfile */
    if (argc >= 2) {
        if (strcmp(argv[1], "entropy") == 0) {
            long n = (argc >= 3) ? atol(argv[2]) : 32;
            if (n < 0) n = 0;
            if (n > 1048576) n = 1048576;
            return gen_entropy_bytes((size_t)n);
        } else if (strcmp(argv[1], "gen-pass") == 0) {
            int len = (argc >= 3) ? atoi(argv[2]) : 48;
            if (len < 12) len = 12;
            if (len > 96) len = 96;
            return gen_passphrase(len);
        } else if (strcmp(argv[1], "gen-keyfile") == 0) {
            long n = (argc >= 3) ? atol(argv[2]) : 64;
            if (n < 16) n = 16;
            if (n > 4096) n = 4096;
            return gen_entropy_bytes((size_t)n);
        } else if (strcmp(argv[1], "entropy-cache") == 0) {
            const char *home = getenv("HOME");
            if (!home || !*home) return 1;
            long n = (argc >= 3) ? atol(argv[2]) : 2048;
            if (n < 64) n = 64;
            if (n > 8192) n = 8192;
            return entropy_cache(home, (size_t)n);
        }
    }

    /* args: the subcommands have returned above, so everything here is an option. All of
     * them are read before any is acted on, so a bad one stops glitch before it fetches. */
    int cli_fetch = 0, cli_fetch_only = 0;
    for (int i = 1; i < argc; ++i) {
        const char *opt = argv[i];
        if (option_takes_value(opt) && i + 1 >= argc) {
            return usage_error("missing value for option", opt);
        }
        if (strcmp(opt, "--once") == 0) {
            once = 1;
        } else if (strcmp(opt, "--speed") == 0) {
            long ms = parse_count(argv[++i], 1, 4294967); /* ms * 1000 fits a useconds_t */
            if (ms < 0) return usage_error("--speed takes milliseconds, 1 or more, not", argv[i]);
            delay = (useconds_t)ms * 1000;
        } else if (strcmp(opt, "--duration") == 0) {
            long ms = parse_count(argv[++i], 0, LONG_MAX);
            if (ms < 0) return usage_error("--duration takes milliseconds, 0 or more, not", argv[i]);
            duration_ms = (unsigned long)ms;
            duration_set = 1;
        } else if (strcmp(opt, "--fetch") == 0) {
            cli_fetch = 1;
        } else if (strcmp(opt, "--fetch-only") == 0) {
            cli_fetch = cli_fetch_only = 1;
        } else if (strcmp(opt, "--shape") == 0) {
            ++i; /* read and ignored, for old scripts */
        } else if (strcmp(opt, "--noise") == 0) {
            setenv("GLITCH_NOISE", argv[++i], 1);
            unsetenv("GLITCH_VARIANT"); /* the option wins over the environment */
            noise_locked = 1;
        } else if (strcmp(opt, "--char") == 0) {
            setenv("GLITCH_CHAR", argv[++i], 1);
        } else if (strcmp(opt, "--ca") == 0) {
            cli_ca = argv[++i];
        } else if (strcmp(opt, "--image-url") == 0) {
            cli_image_url = argv[++i];
        } else if (strcmp(opt, "--no-wolf") == 0) {
            cli_no_wolf = 1;
        } else if (strcmp(opt, "--fast") == 0) {
            cli_fast = 1;
        } else if (strcmp(opt, "--no-net-stats") == 0) {
            cli_no_net_stats = 1;
        } else if (opt[0] == '-' && opt[1] != '\0') {
            return usage_error("unknown option", opt);
        } else {
            return usage_error("unexpected argument", opt);
        }
    }

    if (cli_fetch) {
        run_fetcher(&cfg, 1); /* asked for: even with --fast */
        if (cli_fetch_only) {
            printf("[+] fetched variants\n");
            return 0;
        }
    }

    /* Nothing asked for (--noise, GLITCH_NOISE, GLITCH_VARIANT): pick a variant image at
     * random, and the noise set of the same name with it. After the options, so a random
     * pick never overrides one the user made. */
    char chosen_variant_path[1024] = {0};
    const char *env_variant = getenv("GLITCH_VARIANT");
    if (!noise_locked && !(env_variant && *env_variant)) {
        char variant_name[256] = {0};
        if (choose_random_variant(variant_name, sizeof(variant_name), chosen_variant_path, sizeof(chosen_variant_path))) {
            /* strip .png for GLITCH_NOISE/VARIANT */
            char base[256] = {0};
            snprintf(base, sizeof(base), "%s", variant_name);
            char *dot = strrchr(base, '.');
            if (dot) *dot = '\0';
            if (*base) {
                setenv("GLITCH_NOISE", base, 1);
                setenv("GLITCH_VARIANT", base, 1);
                noise_locked = 1;
            }
        }
    }

	/* fast mode from env/config/cli */
	if (cfg.fast) g_fast_mode = 1;
    const char *env_fast = getenv("GLITCH_FAST");
	if (env_fast && *env_fast && atoi(env_fast) != 0) g_fast_mode = 1;
	if (cli_fast) g_fast_mode = 1;

	/* net stats toggle */
	g_net_stats_enabled = cfg.net_stats;
	const char *env_net_stats = getenv("GLITCH_NET_STATS");
	if (env_net_stats && *env_net_stats) {
		g_net_stats_enabled = atoi(env_net_stats) != 0;
	}
	if (cli_no_net_stats) {
		g_net_stats_enabled = 0;
	}

    /* a dumb terminal gets one frame of plain text: no images, so nothing to fetch */
    int plain = term_is_dumb();

    /* refresh variants if enabled */
    if (!g_fast_mode && !plain) {
        run_fetcher(&cfg, 0);
    }

    /* optional: download a specific image from URL (CLI/env/config) */
    char url_img_path[1024] = {0};
    const char *env_image_url = getenv("GLITCH_IMAGE_URL");
    const char *image_url = cli_image_url ? cli_image_url
                           : (env_image_url && *env_image_url) ? env_image_url
                           : (cfg.image_url[0] ? cfg.image_url : NULL);
    if (image_url && *image_url && !g_fast_mode && !plain) {
        if (!download_image_from_url(image_url, url_img_path, sizeof(url_img_path))) {
            if (getenv("GLITCH_DEBUG")) {
                fprintf(stderr, "[glitch] failed to fetch image from %s\n", image_url);
            }
        }
    }

    /* Resolve image path (optional) */
    char img_buf[1024];
    const char *img_path = NULL;
    int variant_has_image = select_variant_image(noise_locked, img_buf, sizeof(img_buf));

    if (url_img_path[0]) {
        img_path = url_img_path;
    } else if (variant_has_image) {
        img_path = img_buf;
        noise_locked = 1; /* variant sets GLITCH_NOISE */
    } else if (chosen_variant_path[0]) {
        img_path = chosen_variant_path;
    }

    if (!img_path) {
        img_path = getenv("GLITCH_IMAGE_PATH");
    }

    if (!img_path || !*img_path) {
        const char *home = getenv("HOME");
        if (home && *home) {
            snprintf(img_buf, sizeof(img_buf), "%s/.config/glitch/logo.png", home);
            img_path = img_buf;
        } else {
            img_path = NULL;
        }
    }

    init_noise_mode();
    init_symbol();

    /* automaton mode: CLI > env > config (defaults to a per-run pick) */
    const char *env_ca = getenv("GLITCH_CA");
    g_ca_instant = once;
    init_ca_mode(cli_ca ? cli_ca
                        : (env_ca && *env_ca) ? env_ca
                        : cfg.ca);

    const char *palette_img = (img_path && *img_path && access(img_path, R_OK) == 0) ? img_path : NULL;
    init_palette(palette_img);

    int have_image = 0;
    if (img_path && *img_path && term_supports_kitty_images() && access(img_path, R_OK) == 0 && readable_png(img_path)) {
        have_image = 1;
    }

    /* braille dots for the field: config/env, else by locale; a chosen glyph
     * (--char / GLITCH_CHAR) keeps the glyph field */
    int utf8 = locale_is_utf8();
    int dots = cfg.dots;
    const char *env_dots = getenv("GLITCH_DOTS");
    if (env_dots && *env_dots) {
        dots = (strcmp(env_dots, "auto") == 0) ? -1 : (atoi(env_dots) != 0);
    }
    g_ca_dots = (dots < 0 ? utf8 : dots) && !user_char;

    /* the wolf: kitty pixels where the terminal has them, braille dots
     * otherwise (UTF-8 only) */
    int want_wolf = cfg.wolf;
    const char *env_wolf = getenv("GLITCH_WOLF");
    if (env_wolf && *env_wolf) want_wolf = atoi(env_wolf) != 0;
    if (cli_no_wolf) want_wolf = 0;
    g_wolf_kitty = term_supports_kitty_images();
    g_wolf_enabled = want_wolf && (g_wolf_kitty || utf8);

    /* a dumb terminal: no wolf, no image, plain text (below) */
    if (plain) {
        g_wolf_enabled = 0;
        have_image = 0;
    }

    /* Gather system info once per frame loop */
    struct utsname un;
    if (uname(&un) != 0) {
        memset(&un, 0, sizeof(un));
        strcpy(un.sysname, "unknown");
        strcpy(un.release, "unknown");
    }
    char distro[128]    = {0};
    char kernel[128]    = {0};
    char cpu_name[128]  = {0};
    char uptime_buf[64] = {0};
    char mem_buf[64]    = {0};
    StatEntry stats[MAX_STATS];
    struct sysinfo info;
    int stats_count = 0;

    read_cpu_name(cpu_name, sizeof(cpu_name));
    /* distro (once) */
    FILE *osrelease = fopen("/etc/os-release", "r");
    if (!osrelease) {
        snprintf(distro, sizeof(distro), "%s", un.sysname);
    } else {
        char line[256];
        int set = 0;
        while (fgets(line, sizeof(line), osrelease)) {
            if (strncmp(line, "PRETTY_NAME=", 12) == 0) {
                char *v = strchr(line, '=');
                if (v) {
                    v++;
                    if (*v == '\"') v++;
                    char *end = strrchr(v, '\"');
                    if (end) *end = '\0';
                    char *nl = strchr(v, '\n');
                    if (nl) *nl = '\0';
                    snprintf(distro, sizeof(distro), "%s", v);
                    set = 1;
                }
                break;
            }
            if (strncmp(line, "ID=", 3) == 0 && !set) {
                char *v = strchr(line, '=');
                if (v) {
                    v++;
                    char *nl = strchr(v, '\n');
                    if (nl) *nl = '\0';
                    snprintf(distro, sizeof(distro), "%s", v);
                    set = 1;
                }
                break;
            }
        }
        fclose(osrelease);
        if (!set) {
            snprintf(distro, sizeof(distro), "%s", un.sysname);
        }
    }
    snprintf(kernel, sizeof(kernel), "%s", un.release);

    if (sysinfo(&info) != 0) {
        memset(&info, 0, sizeof(info));
    }

    if (plain) {
        format_uptime_mem(&info, uptime_buf, sizeof(uptime_buf), mem_buf, sizeof(mem_buf));
        build_stats(&cfg, distro, kernel, uptime_buf, mem_buf, cpu_name, &un, stats, &stats_count);
        print_plain_frame(stats, stats_count);
        fflush(stdout);
        return 0;
    }

    /* hide cursor */
    printf("\e[?25l");

    if (once) {
        format_uptime_mem(&info, uptime_buf, sizeof(uptime_buf), mem_buf, sizeof(mem_buf));

        build_stats(&cfg, distro, kernel, uptime_buf, mem_buf, cpu_name, &un, stats, &stats_count);
        int rows = frame_rows(stats_count);
        wolf_begin(rows);

        printf("\e[H\e[2J");
        if (have_image) {
            print_kitty_image_file(img_path, rows);
        }
        wolf_take(-1, 1); /* straight to her howl */
        print_frame(0, stats, stats_count, have_image);
        wolf_show();
        wolf_stage_finish(&g_wolf);
        printf("\e[?25h");
        fflush(stdout);
        return 0;
    }

    /* Ctrl-C: finish cleanly (cursor back, her images tidied) */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_stop_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    int frame = 0;
    int first = 1;
    int wolf_tick = 0;
    const int script_ticks = wolf_script_ticks();
    const int howl_tick = wolf_howl_tick();
    struct timespec start_ts;
    clock_gettime(CLOCK_MONOTONIC, &start_ts);

    while (1) {
        if (sysinfo(&info) != 0) {
            memset(&info, 0, sizeof(info));
        }

        format_uptime_mem(&info, uptime_buf, sizeof(uptime_buf), mem_buf, sizeof(mem_buf));

        build_stats(&cfg, distro, kernel, uptime_buf, mem_buf, cpu_name, &un, stats, &stats_count);
        int rows = frame_rows(stats_count);
        wolf_begin(rows);

        if (first) {
            /* clear once; later frames redraw in place so images stay */
            printf("\e[H\e[2J");
            if (have_image) {
                print_kitty_image_file(img_path, rows);
            }
            first = 0;
        } else {
            printf("\e[H");
        }
        wolf_take(wolf_tick, 0);
        if (g_wolf.on && wolf_tick == howl_tick) {
            ca_launch_gliders(4); /* her howl sends a fleet across the field */
        }
        print_frame(frame, stats, stats_count, have_image);
        wolf_show();

        fflush(stdout);
        frame = (frame + 1) % FRAMES;
        g_frame_counter++;
        wolf_tick++;
        usleep(delay);

        if (g_stop) {
            break;
        }
        if (duration_ms > 0) {
            struct timespec now_ts;
            clock_gettime(CLOCK_MONOTONIC, &now_ts);
            /* signed: the nanosecond difference is negative half the time */
            long long elapsed_ll = (long long)(now_ts.tv_sec - start_ts.tv_sec) * 1000LL +
                                   (long long)(now_ts.tv_nsec - start_ts.tv_nsec) / 1000000LL;
            unsigned long elapsed_ms = elapsed_ll > 0 ? (unsigned long)elapsed_ll : 0;
            /* with the default duration, let her finish her script */
            int wolf_waits = g_wolf.on && !duration_set && wolf_tick < script_ticks;
            if (elapsed_ms >= duration_ms && !wolf_waits) {
                break;
            }
        }
    }

    /* the last frame leaves her howling with the heart lit */
    if (g_wolf.on) {
        printf("\e[H");
        wolf_take(-1, 1);
        print_frame(frame, stats, stats_count, have_image);
        wolf_show();
        wolf_stage_finish(&g_wolf);
    }
    printf("\e[?25h");
    fflush(stdout);
    return 0;
}
