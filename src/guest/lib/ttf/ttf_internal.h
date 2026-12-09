/* outline walker shared by the parser and the rasterizer. */
#ifndef MIME_LIB_TTF_INTERNAL_H
#define MIME_LIB_TTF_INTERNAL_H

#include "ttf.h"

/*
 * gets each contour's points in order, in font units with composite transforms applied, then end. off curve points are
 * the controls of quadratic curves. a postscript outline has cubic curves: a sink with cubic gets each one whole, from
 * the last point to x3, y3, and a sink without it gets quadratic curves close to it.
 */
typedef struct MimeTtfSink {
    void (*point)(void *ctx, float x, float y, bool on_curve);
    void (*end)(void *ctx);
    void *ctx;
    void (*cubic)(void *ctx, float x1, float y1, float x2, float y2, float x3, float y3);
} MimeTtfSink;

/* false on malformed data. */
bool mime_ttf_walk_outline(const MimeTtfFont *font, uint16_t glyph, const MimeTtfSink *sink);

/* cff.c: reads the CFF table of the font, and walks the charstring of a glyph. */
bool mime_cff_open(MimeTtfFont *font);
bool mime_cff_walk(const MimeTtfFont *font, uint16_t glyph, const MimeTtfSink *sink);

/* the glyf data of a glyph, empty for a blank glyph. false when out of range. */
bool mime_ttf_glyph_data(const MimeTtfFont *font, uint16_t glyph, MimeTtfTable *out);

/* advance and left bearing as hmtx has them, before any variation. */
void mime_ttf_hmtx(const MimeTtfFont *font, uint16_t glyph, int *advance, int *left_bearing);

/*
 * the deltas of the instance for a glyph, in font units: total points, the last four of them the phantom points, as
 * x and y pairs. ends are the last points of the contours of a simple glyph, a composite gives none and its points
 * are its components. false and zeros when the glyph does not vary.
 */
bool mime_ttf_var_deltas(const MimeTtfFont *font, uint16_t glyph, uint32_t total, const int32_t *xy, const uint16_t *ends,
                         uint32_t contours, int32_t *dxy);
int mime_ttf_var_advance(const MimeTtfFont *font, uint16_t glyph);
/*
 * the deltas of a composite: a pair for each of the count components, moving its offset, then four for the phantom
 * points. null when the glyph does not vary, else freed with the allocator of the font.
 */
int32_t *mime_ttf_var_composite(const MimeTtfFont *font, uint16_t glyph, MimeTtfTable g, uint32_t *count);

/*
 * walks the hinted outline: points in pixels, y up, relative to the glyph origin. false when hinting failed. bold_x and
 * bold_y embolden it as mime_ttf_embolden does, 0 for neither.
 */
bool mime_ttf_hint_walk(const MimeTtfHinter *hinter, uint16_t glyph, int bold_x, int bold_y, const MimeTtfSink *sink);

/*
 * the simulated bold of windows on an outline in 26.6 pixels, y up: xy holds x then y of each point, ends the last
 * point of each contour. the strengths are in pixels across and up, an unhinted outline grows half of them each way
 * and a hinted one keeps its left and bottom edges. flags has a byte for each contour.
 */
void mime_ttf_embolden(int32_t *xy, const uint16_t *ends, uint32_t contours, int bold_x, int bold_y, bool hinted,
                       uint8_t *flags);

/* walks the outline scaled to 26.6 pixels and emboldened unhinted, giving the points back divided by the units. */
bool mime_ttf_walk_bold(const MimeTtfFont *font, const MimeAllocator *alloc, uint16_t glyph, float scale_x,
                        float scale_y, float unit_x, float unit_y, int bold_x, int bold_y, const MimeTtfSink *sink);

/* a crossing of a row, in samples: x is where the run starts or ends, dir -1 for an edge going up and 1 down. */
typedef struct MimeTtfRowCross {
    int row, dir;
    double x;
} MimeTtfRowCross;

/*
 * the crossings of the rows as the scan converter of windows finds them, for points in 26.6 samples with y up and the
 * rows y down from 0 to rows. false when windows would give up on the outline. the list goes through the allocator.
 */
bool mime_ttf_win_rows(const MimeAllocator *alloc, const int32_t *xy, const uint8_t *on, const uint32_t *ends,
                       uint32_t contours, int rows, MimeTtfRowCross **out, size_t *count);

#endif
