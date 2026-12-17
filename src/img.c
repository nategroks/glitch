#include <limits.h>
#include <stdint.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "img.h"

struct mem_reader {
    const unsigned char *buf;
    size_t len;
    size_t pos;
};

static void
png_read_mem(png_structp png, png_bytep out, png_size_t len)
{
    struct mem_reader *r = png_get_io_ptr(png);

    if (!r || len > r->len - r->pos)
        png_error(png, "png mem underrun");

    memcpy(out, r->buf + r->pos, len);
    r->pos += len;
}

/* Bounds on what we will decode: images come from the network and from
 * folders the user points us at, so a hostile header must not turn into a
 * multi-gigabyte allocation or a wrapped size. */
#define IMG_MAX_SIDE   8192u
#define IMG_MAX_PIXELS (24u * 1024u * 1024u)
#define IMG_MAX_CHUNK  (8u * 1024u * 1024u)

static void
limit_png(png_structp png)
{
    png_set_user_limits(png, IMG_MAX_SIDE, IMG_MAX_SIDE);
    png_set_chunk_malloc_max(png, IMG_MAX_CHUNK);
}

/* Decodes into *slot (owned by the caller, so a libpng longjmp can't leak it). */
static int
decode_rgba(png_structp png, png_infop info, unsigned char **slot, int *w, int *h)
{
    png_uint_32 width, height;
    int bit_depth, color_type;
    png_size_t rowbytes;
    unsigned char *row;

    png_get_IHDR(png, info, &width, &height, &bit_depth, &color_type, NULL, NULL, NULL);
    if (!width || !height || width > IMG_MAX_SIDE || height > IMG_MAX_SIDE ||
        (size_t)width * height > IMG_MAX_PIXELS)
        return 0;

    if (bit_depth == 16)
        png_set_strip_16(png);
    if (color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
        png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS))
        png_set_tRNS_to_alpha(png);
    if (!(color_type & PNG_COLOR_MASK_ALPHA))
        png_set_add_alpha(png, 0xFF, PNG_FILLER_AFTER);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);

    png_set_interlace_handling(png);
    png_read_update_info(png, info);

    /* every transform above ends in 8-bit RGBA: anything else is a surprise */
    rowbytes = png_get_rowbytes(png, info);
    if (rowbytes != (png_size_t)width * 4 || png_get_channels(png, info) != 4 ||
        png_get_bit_depth(png, info) != 8)
        return 0;
    if (height > SIZE_MAX / rowbytes)
        return 0;
    *slot = malloc(rowbytes * height);
    if (!*slot)
        return 0;

    row = *slot;
    for (png_uint_32 y = 0; y < height; ++y) {
        png_read_row(png, row, NULL);
        row += rowbytes;
    }
    png_read_end(png, info);

    *w = (int)width;
    *h = (int)height;
    return 1;
}

int
img_load_rgba(const char *path, unsigned char **out_rgba, int *w, int *h)
{
    png_structp png;
    png_infop info;
    FILE *fp;
    unsigned char *volatile pixels = NULL;
    unsigned char *slot = NULL;
    volatile int ok = 0;

    if (!path || !out_rgba || !w || !h)
        return 0;

    fp = fopen(path, "rb");
    if (!fp)
        return 0;

    png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info)
        goto done;

    if (setjmp(png_jmpbuf(png))) {
        ok = 0;
        goto done;
    }

    limit_png(png);
    png_init_io(png, fp);
    png_read_info(png, info);
    ok = decode_rgba(png, info, &slot, w, h);
    pixels = slot;

done:
    if (!pixels)
        pixels = slot;
    if (png || info)
        png_destroy_read_struct(&png, &info, NULL);
    fclose(fp);
    if (ok) {
        *out_rgba = pixels;
    } else {
        free(pixels);
    }
    return ok;
}

int
img_load_rgba_mem(const unsigned char *buf, int len, unsigned char **out_rgba, int *w, int *h)
{
    png_structp png;
    png_infop info;
    struct mem_reader reader;
    unsigned char *slot = NULL;
    volatile int ok = 0;

    if (!buf || len <= 8 || !out_rgba || !w || !h)
        return 0;

    if (png_sig_cmp((png_bytep)buf, 0, 8) != 0)
        return 0;

    reader.buf = buf;
    reader.len = (size_t)len;
    reader.pos = 0;

    png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info) {
        png_destroy_read_struct(&png, &info, NULL);
        return 0;
    }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, NULL);
        free(slot);
        return 0;
    }

    limit_png(png);
    png_set_read_fn(png, &reader, png_read_mem);
    png_read_info(png, info);
    ok = decode_rgba(png, info, &slot, w, h);
    png_destroy_read_struct(&png, &info, NULL);

    if (ok)
        *out_rgba = slot;
    else
        free(slot);
    return ok;
}

void
img_free(unsigned char *p)
{
    free(p);
}

int
img_write_png(const char *path, int w, int h, const unsigned char *rgba)
{
    png_structp png;
    png_infop info;
    FILE *fp;
    volatile int ok = 0;

    if (!path || !rgba || w <= 0 || h <= 0)
        return 0;

    fp = fopen(path, "wb");
    if (!fp)
        return 0;

    png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info)
        goto done;

    if (setjmp(png_jmpbuf(png)))
        goto done;

    png_init_io(png, fp);
    png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8,
                 PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    for (int y = 0; y < h; ++y)
        png_write_row(png, (png_bytep)(rgba + (size_t)w * 4 * y));

    png_write_end(png, NULL);
    ok = 1;

done:
    if (png || info)
        png_destroy_write_struct(&png, &info);
    fclose(fp);
    return ok;
}
