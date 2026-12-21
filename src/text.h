// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#pragma once

#include "common.h"
#include "vector.h"
#include "DArray.h"

#include "imstb_truetype.h"

#define TEXT_MAX_FONT_NAME  128
#define TEXT_MAX_CHARS      (1<<16)
#define TEXT_BUNDLED_FONT   "Carlito"

struct Arena;
struct CanvasView;

enum TextFlags
{
    TextFlags_BOLD   = 1<<0,
    TextFlags_ITALIC = 1<<1,
};

enum TextAlign
{
    TextAlign_LEFT,
    TextAlign_CENTER,
    TextAlign_RIGHT,

    TextAlign_COUNT,
};

struct TextStyle
{
    char font[TEXT_MAX_FONT_NAME];
    i32  flags;
    i32  align;
    f32  line_spacing;
    v4f  color;         // Not premultiplied
    f64  size;          // Em size in canvas units
};

struct TextBlock
{
    v2l  position;
    f32  angle;
    f64  width;         // Wrap width in canvas units
    TextStyle style;

    u32* chars;
    i32  num_chars;
};

struct TextFont
{
    char    name[TEXT_MAX_FONT_NAME];
    i32     flags;
    b32     is_missing;
    stbtt_fontinfo info;
    DArray<u8*> kerning;    // GPOS pair adjustment tables

    // In ems
    f64     unit;
    f64     ascent;
    f64     descent;
    f64     line_gap;
};

struct TextLine
{
    i32 first;
    i32 end;        // Excludes trailing spaces
    i32 next;
    f64 x;
    f64 width;
    f64 caret_end;  // Includes trailing spaces
    f64 baseline;
};

struct TextLayout
{
    TextFont*        font;
    DArray<TextLine> lines;
    DArray<f64>      char_x;
    f64 ascent;
    f64 descent;
    f64 line_height;
    f64 height;
};

struct TextTransform
{
    f64 x;
    f64 y;
    f64 cos_angle;
    f64 sin_angle;
    f64 scale;
};

struct TextBounds
{
    f64 left;
    f64 top;
    f64 right;
    f64 bottom;
};

TextStyle   text_default_style();
TextFont*   text_get_font(const char* name, i32 flags);

void        text_layout(TextBlock* block, TextLayout* layout);
void        text_layout_free(TextLayout* layout);
i32         text_line_for_char(TextLayout* layout, i32 char_i);
f64         text_caret_x(TextLayout* layout, i32 char_i);
i32         text_char_at_x(TextLayout* layout, i32 line_i, f64 x);
i32         text_char_at_point(TextLayout* layout, v2d p);

TextTransform text_transform(TextBlock* block, CanvasView* view, f64 scale);
v2d         text_to_raster(TextTransform* t, v2d p);
v2d         raster_to_text(TextTransform* t, v2d p);
v2l         raster_to_canvas_exact(CanvasView* view, v2d p);
void        text_get_corners(TextBlock* block, f64 height, v2l* out_corners);

// Triangles to be drawn into a stencil buffer with the nonzero winding rule. In pixels.
i64         text_mesh(TextBlock* block, TextTransform* t, i32 width, i32 height,
                      DArray<v2f>* out, TextBounds* out_bounds);

TextBlock*  text_copy(Arena* arena, TextBlock* block);
b32         text_is_equal(TextBlock* a, TextBlock* b);
b32         text_is_blank(TextBlock* block);

u32         utf8_decode(const char** str);
i32         utf8_encode(u32 codepoint, char* out);
char*       text_to_utf8(u32* chars, i64 count);
