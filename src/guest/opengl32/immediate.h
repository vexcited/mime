/*
 * immediate mode vertex commands, inline since they are small and hot: a vertex copies the current color, normal and
 * texture coordinate next to its position.
 */
#ifndef MIME_OPENGL32_IMMEDIATE_H
#define MIME_OPENGL32_IMMEDIATE_H

#include "opengl32.h"
#include "dlist.h"

BOOL gl_ff_grow(GlContext *ctx);
void gl_ff_track_color(GlContext *ctx);
void gl_api_vertex_slow(GlContext *ctx, GLfloat x, GLfloat y, GLfloat z,
                        GLfloat w);
void gl_api_color_slow(GlContext *ctx, GLfloat r, GLfloat g, GLfloat b,
                       GLfloat a);
void gl_api_normal_slow(GlContext *ctx, GLfloat x, GLfloat y, GLfloat z);
BOOL gl_api_texcoord_slow(GlContext *ctx, GLuint unit, GLfloat s, GLfloat t,
                          GLfloat r, GLfloat q);

/* Stored whole, so the copy into a vertex does not wait for it. */
static inline void gl_ff_put(GLfloat to[4], GLfloat x, GLfloat y, GLfloat z,
                             GLfloat w)
{
  typedef GLfloat Whole __attribute__((vector_size(16), aligned(4)));
  *(Whole *)to = (Whole){x, y, z, w};
}

/* There is room for the vertex. */
static inline void gl_ff_append(GlFixed *f, GLfloat x, GLfloat y, GLfloat z,
                                GLfloat w)
{
  GlFfVertex *v = &f->vertices[f->vertex_count++];
  gl_ff_put(v->position, x, y, z, w);
  /* The color, normal and coordinate of unit 0 follow each other. */
  memcpy(v->color, f->current, sizeof(f->current));
}

static inline void gl_ff_vertex(GlContext *ctx, GLfloat x, GLfloat y,
                                GLfloat z, GLfloat w)
{
  GlFixed *f = &ctx->ff;
  if (f->in_begin && (f->vertex_count < f->vertex_cap || gl_ff_grow(ctx)))
    gl_ff_append(f, x, y, z, w);
}

static inline void gl_ff_color(GlContext *ctx, GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    GlFixed *f = &ctx->ff;
    gl_ff_put(f->current[0], r, g, b, a);
    f->varying |= f->vertex_count ? 1 : 0;
    if (f->color_material)
        gl_ff_track_color(ctx);
}

static inline void gl_ff_normal(GlContext *ctx, GLfloat x, GLfloat y, GLfloat z)
{
    GlFixed *f = &ctx->ff;
    gl_ff_put(f->current[1], x, y, z, 0);
    f->varying |= f->vertex_count ? 2 : 0;
}

/* FALSE when the unit does not exist. */
static inline BOOL gl_ff_texcoord(GlContext *ctx, GLuint unit, GLfloat s, GLfloat t, GLfloat r, GLfloat q)
{
    GlFixed *f = &ctx->ff;
    GLfloat *c;
    if (unit == 0) {
        c = f->current[2];
        f->varying |= f->vertex_count ? 4 : 0;
    } else if (unit < FF_UNITS) {
        if (f->closed)
            gl_ff_settle(ctx);
        c = f->texcoord[unit];
    } else {
        return unit < 32;
    }
    gl_ff_put(c, s, t, r, q);
    return TRUE;
}

/*
 * the entry points of the vertex commands: while a list is compiled they are recorded, and only run now when the list also
 * executes. the functions above are what runs, and what a list runs again.
 */
static inline void gl_api_vertex(GlContext *ctx, GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
  GlFixed *f = &ctx->ff;
  if (__builtin_expect(ctx->dl.mode || f->vertex_count >= f->vertex_cap, 0))
    gl_api_vertex_slow(ctx, x, y, z, w);
  else if (f->in_begin)
    gl_ff_append(f, x, y, z, w);
}

static inline void gl_api_color(GlContext *ctx, GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
  if (__builtin_expect(ctx->dl.mode != 0, 0))
    gl_api_color_slow(ctx, r, g, b, a);
  else
    gl_ff_color(ctx, r, g, b, a);
}

static inline void gl_api_normal(GlContext *ctx, GLfloat x, GLfloat y, GLfloat z)
{
  if (__builtin_expect(ctx->dl.mode != 0, 0))
    gl_api_normal_slow(ctx, x, y, z);
  else
    gl_ff_normal(ctx, x, y, z);
}

static inline BOOL gl_api_texcoord(GlContext *ctx, GLuint unit, GLfloat s, GLfloat t, GLfloat r, GLfloat q)
{
  if (__builtin_expect(ctx->dl.mode != 0, 0))
    return gl_api_texcoord_slow(ctx, unit, s, t, r, q);
  return gl_ff_texcoord(ctx, unit, s, t, r, q);
}

#endif
