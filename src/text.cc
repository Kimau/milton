// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#include "text.h"

#include "canvas.h"
#include "memory.h"
#include "platform.h"
#include "utils.h"

#define TEXT_FLATNESS_PX        0.05
#define TEXT_MAX_SEGMENTS       1024
#define TEXT_WRAP_TOLERANCE     1e-6

static DArray<TextFont*> g_fonts;

u32
utf8_decode(const char** str)
{
    const u8* s = (const u8*)*str;
    int len = 1;
    u32 c = s[0];
    if ( c >= 0xF0 && c < 0xF8 ) { len = 4; c &= 0x07; }
    else if ( c >= 0xE0 && c < 0xF0 ) { len = 3; c &= 0x0F; }
    else if ( c >= 0xC0 && c < 0xE0 ) { len = 2; c &= 0x1F; }
    else if ( c >= 0x80 ) { c = 0xFFFD; }

    for ( int i = 1; i < len; ++i ) {
        if ( (s[i] & 0xC0) != 0x80 ) {
            c = 0xFFFD;
            len = i;
            break;
        }
        c = (c << 6) | (s[i] & 0x3F);
    }
    if ( c > 0x10FFFF || (c >= 0xD800 && c < 0xE000) ) {
        c = 0xFFFD;
    }
    *str += len;
    return c;
}

i32
utf8_encode(u32 c, char* out)
{
    i32 len = 0;
    if ( c < 0x80 ) {
        out[len++] = (char)c;
    }
    else if ( c < 0x800 ) {
        out[len++] = (char)(0xC0 | (c >> 6));
        out[len++] = (char)(0x80 | (c & 0x3F));
    }
    else if ( c < 0x10000 ) {
        out[len++] = (char)(0xE0 | (c >> 12));
        out[len++] = (char)(0x80 | ((c >> 6) & 0x3F));
        out[len++] = (char)(0x80 | (c & 0x3F));
    }
    else {
        out[len++] = (char)(0xF0 | (c >> 18));
        out[len++] = (char)(0x80 | ((c >> 12) & 0x3F));
        out[len++] = (char)(0x80 | ((c >> 6) & 0x3F));
        out[len++] = (char)(0x80 | (c & 0x3F));
    }
    return len;
}

char*
text_to_utf8(u32* chars, i64 count)
{
    char* str = (char*)mlt_calloc((size_t)count*4 + 1, 1, "Text");
    i64 len = 0;
    for ( i64 i = 0; str && i < count; ++i ) {
        len += utf8_encode(chars[i], str + len);
    }
    return str;
}

TextStyle
text_default_style()
{
    TextStyle style = {};
    b32 has_arial = false;
#if defined(_WIN32)
    has_arial = !text_get_font("Arial", 0)->is_missing;
#endif
    snprintf(style.font, TEXT_MAX_FONT_NAME, "%s", has_arial ? "Arial" : TEXT_BUNDLED_FONT);
    style.line_spacing = 1;
    style.color = { 0, 0, 0, 1 };
    style.size = 32;
    return style;
}

static b32
load_bundled_font(u8** out_data)
{
    PATH_CHAR fname[MAX_PATH] = TO_PATH_STR("Carlito.ttf");
    platform_fname_at_exe(fname, MAX_PATH);
    b32 ok = false;
    FILE* fd = platform_fopen(fname, TO_PATH_STR("rb"));
    if ( fd ) {
        fseek(fd, 0, SEEK_END);
        long size = ftell(fd);
        fseek(fd, 0, SEEK_SET);
        if ( size > 0 ) {
            u8* data = (u8*)mlt_calloc(1, (size_t)size, "Font");
            if ( data ) {
                ok = fread(data, 1, (size_t)size, fd) == (size_t)size;
                *out_data = data;
            }
        }
        fclose(fd);
    }
    return ok;
}

static int
read_u16(u8* p)
{
    return (p[0] << 8) | p[1];
}

static u8*
read_offset32(u8* table, u8* p)
{
    return table + (((u32)read_u16(p) << 16) | (u32)read_u16(p + 2));
}

// stb_truetype doesn't support extension lookups, which are used by Carlito.
static void
find_kerning_tables(TextFont* font)
{
    u8* gpos = font->info.data + font->info.gpos;
    u8* features = gpos + read_u16(gpos + 6);
    u8* lookups = gpos + read_u16(gpos + 8);
    const int num_lookups = read_u16(lookups);
    for ( int li = 0; li < num_lookups; ++li ) {
        b32 is_kerning = false;
        for ( int fi = 0; fi < read_u16(features) && !is_kerning; ++fi ) {
            u8* record = features + 2 + 6*fi;
            if ( memcmp(record, "kern", 4) == 0 ) {
                u8* feature = features + read_u16(record + 4);
                for ( int i = 0; i < read_u16(feature + 2); ++i ) {
                    is_kerning |= read_u16(feature + 4 + 2*i) == li;
                }
            }
        }
        u8* lookup = lookups + read_u16(lookups + 2 + 2*li);
        for ( int i = 0; i < read_u16(lookup + 4) && is_kerning; ++i ) {
            int type = read_u16(lookup);
            u8* table = lookup + read_u16(lookup + 6 + 2*i);
            if ( type == 9 ) {
                type = read_u16(table + 2);
                table = read_offset32(table, table + 4);
            }
            if ( type == 2 ) {
                push(&font->kerning, table);
            }
        }
    }
}

static int
find_in_ranges(u8* ranges, int num_ranges, int glyph)
{
    int first = 0;
    int last = num_ranges - 1;
    while ( first <= last ) {
        int i = (first + last)/2;
        if ( glyph < read_u16(ranges + 6*i) ) { last = i - 1; }
        else if ( glyph > read_u16(ranges + 6*i + 2) ) { first = i + 1; }
        else { return i; }
    }
    return -1;
}

static int
find_sorted(u8* values, int count, int stride, int glyph)
{
    int first = 0;
    int last = count - 1;
    while ( first <= last ) {
        int i = (first + last)/2;
        int value = read_u16(values + stride*i);
        if ( glyph < value ) { last = i - 1; }
        else if ( glyph > value ) { first = i + 1; }
        else { return i; }
    }
    return -1;
}

static int
coverage_index(u8* coverage, int glyph)
{
    int count = read_u16(coverage + 2);
    if ( read_u16(coverage) == 1 ) {
        return find_sorted(coverage + 4, count, 2, glyph);
    }
    int i = find_in_ranges(coverage + 4, count, glyph);
    u8* range = coverage + 4 + 6*i;
    return i < 0 ? -1 : read_u16(range + 4) + glyph - read_u16(range);
}

static int
glyph_class(u8* classes, int glyph)
{
    if ( read_u16(classes) == 1 ) {
        int i = glyph - read_u16(classes + 2);
        return i >= 0 && i < read_u16(classes + 4) ? read_u16(classes + 6 + 2*i) : 0;
    }
    int i = find_in_ranges(classes + 4, read_u16(classes + 2), glyph);
    return i < 0 ? 0 : read_u16(classes + 4 + 6*i + 4);
}

static int
value_size(int format)
{
    int size = 0;
    for ( ; format; format &= format - 1 ) {
        size += 2;
    }
    return size;
}

static int
glyph_kerning(TextFont* font, int left, int right)
{
    for ( i64 i = 0; i < font->kerning.count; ++i ) {
        u8* table = font->kerning.data[i];
        int index = coverage_index(table + read_u16(table + 2), left);
        if ( index < 0 ) {
            continue;
        }
        int format = read_u16(table + 4);
        int size = value_size(format) + value_size(read_u16(table + 6));
        u8* value = NULL;
        if ( read_u16(table) == 1 ) {
            u8* pairs = table + read_u16(table + 10 + 2*index);
            int pair = find_sorted(pairs + 2, read_u16(pairs), 2 + size, right);
            if ( pair >= 0 ) {
                value = pairs + 2 + (2 + size)*pair + 2;
            }
        }
        else {
            int left_class = glyph_class(table + read_u16(table + 8), left);
            int right_class = glyph_class(table + read_u16(table + 10), right);
            int num_right_classes = read_u16(table + 14);
            if ( left_class < read_u16(table + 12) && right_class < num_right_classes ) {
                value = table + 16 + size*(left_class*num_right_classes + right_class);
            }
        }
        if ( value && (format & 4) ) {
            int kerning = (i16)read_u16(value + value_size(format & 3));
            if ( kerning != 0 ) {
                return kerning;
            }
        }
    }
    return font->kerning.count > 0 ? 0 : stbtt_GetGlyphKernAdvance(&font->info, left, right);
}

static b32
init_font(TextFont* font, u8* data, i32 offset)
{
    b32 ok = stbtt_InitFont(&font->info, data, offset);
    if ( ok ) {
        if ( font->info.gpos ) {
            find_kerning_tables(font);
            font->info.gpos = 0;
        }
        int ascent = 0, descent = 0, line_gap = 0;
        stbtt_GetFontVMetrics(&font->info, &ascent, &descent, &line_gap);
        font->unit = stbtt_ScaleForMappingEmToPixels(&font->info, 1);
        font->ascent = ascent * font->unit;
        font->descent = -descent * font->unit;
        font->line_gap = max(line_gap, 0) * font->unit;
        ok = font->ascent + font->descent > 0;
    }
    return ok;
}

TextFont*
text_get_font(const char* name, i32 flags)
{
    for ( i64 i = 0; i < g_fonts.count; ++i ) {
        if ( g_fonts.data[i]->flags == flags && strcmp(g_fonts.data[i]->name, name) == 0 ) {
            return g_fonts.data[i];
        }
    }

    TextFont* font = (TextFont*)mlt_calloc(1, sizeof(TextFont), "Font");
    snprintf(font->name, TEXT_MAX_FONT_NAME, "%s", name);
    font->flags = flags;

    u8* data = NULL;
    i32 offset = 0;
    b32 ok = platform_load_font(name, (flags & TextFlags_BOLD) != 0, (flags & TextFlags_ITALIC) != 0, &data, &offset)
             && init_font(font, data, offset);
    if ( !ok ) {
        font->is_missing = strcmp(name, TEXT_BUNDLED_FONT) != 0;
        if ( data ) {
            mlt_free(data, "Font");
        }
        if ( !load_bundled_font(&data) || !init_font(font, data, 0) ) {
            milton_die_gracefully("Milton could not load Carlito.ttf");
        }
    }
    push(&g_fonts, font);
    return font;
}

static b32
is_cjk(u32 c)
{
    return (c >= 0x2E80 && c < 0xA4D0) || (c >= 0xAC00 && c < 0xD7B0) || (c >= 0xF900 && c < 0xFB00)
           || (c >= 0xFF00 && c < 0xFFF0) || (c >= 0x20000 && c < 0x40000);
}

static b32
can_break_after(u32 c, u32 next)
{
    return c == ' ' || c == '-' || c == 0x2013 || c == 0x2014 || is_cjk(c) || is_cjk(next);
}

void
text_layout(TextBlock* block, TextLayout* layout)
{
    TextFont* font = text_get_font(block->style.font, block->style.flags);
    const f64 size = block->style.size;
    const f64 unit = font->unit * size;
    const f64 max_width = block->width * (1 + TEXT_WRAP_TOLERANCE);
    const i32 n = block->num_chars;
    const u32* chars = block->chars;

    layout->font = font;
    layout->ascent = font->ascent * size;
    layout->descent = font->descent * size;
    layout->line_height = (font->ascent + font->descent + font->line_gap) * size * block->style.line_spacing;

    reset(&layout->lines);
    reset(&layout->char_x);
    reserve(&layout->char_x, n + 1);
    layout->char_x.count = n;

    f64* char_x = layout->char_x.data;

    i32 i = 0;
    b32 ends_with_newline = true;
    while ( i < n || ends_with_newline ) {
        TextLine line = {};
        line.first = i;
        ends_with_newline = false;

        f64 x = 0;
        i32 break_i = -1;
        i32 stop = -1;
        int previous = -1;
        while ( i < n && chars[i] != '\n' ) {
            int glyph = stbtt_FindGlyphIndex(&font->info, (int)chars[i]);
            int advance = 0;
            stbtt_GetGlyphHMetrics(&font->info, glyph, &advance, NULL);
            f64 kern = previous >= 0 ? glyph_kerning(font, previous, glyph) * unit : 0;

            if ( chars[i] != ' ' && i > line.first && x + kern + advance*unit > max_width ) {
                stop = i;
                break;
            }
            char_x[i] = x + kern;
            x += kern + advance*unit;
            previous = glyph;
            ++i;
            if ( i < n && can_break_after(chars[i-1], chars[i]) ) {
                break_i = i;
            }
        }
        if ( stop != -1 && break_i > line.first && break_i < stop ) {
            i = break_i;
            x = char_x[i];
        }
        line.next = i;
        line.caret_end = x;
        line.end = i;
        while ( line.end > line.first && chars[line.end-1] == ' ' ) {
            --line.end;
        }
        line.width = line.end < i ? char_x[line.end] : x;

        if ( i < n && chars[i] == '\n' ) {
            char_x[i] = x;
            line.next = ++i;
            ends_with_newline = true;
        }

        if ( block->style.align == TextAlign_CENTER ) {
            line.x = (block->width - line.width) / 2;
        }
        else if ( block->style.align == TextAlign_RIGHT ) {
            line.x = block->width - line.width;
        }
        for ( i32 k = line.first; k < line.next; ++k ) {
            char_x[k] += line.x;
        }
        line.caret_end += line.x;
        line.baseline = layout->ascent + layout->lines.count * layout->line_height;
        push(&layout->lines, line);
    }
    layout->height = layout->ascent + layout->descent + (layout->lines.count - 1) * layout->line_height;
}

void
text_layout_free(TextLayout* layout)
{
    release(&layout->lines);
    release(&layout->char_x);
    *layout = {};
}

i32
text_line_for_char(TextLayout* layout, i32 char_i)
{
    i32 line_i = (i32)layout->lines.count - 1;
    while ( line_i > 0 && layout->lines.data[line_i].first > char_i ) {
        --line_i;
    }
    return line_i;
}

f64
text_caret_x(TextLayout* layout, i32 char_i)
{
    TextLine* line = &layout->lines.data[text_line_for_char(layout, char_i)];
    return char_i < line->next ? layout->char_x.data[char_i] : line->caret_end;
}

i32
text_char_at_x(TextLayout* layout, i32 line_i, f64 x)
{
    TextLine* line = &layout->lines.data[line_i];
    b32 is_last = line_i == layout->lines.count - 1;
    i32 last = is_last ? line->next : line->next - 1;
    i32 result = line->first;
    while ( result < last ) {
        f64 left = layout->char_x.data[result];
        f64 right = result + 1 < line->next ? layout->char_x.data[result + 1] : line->caret_end;
        if ( x < (left + right)/2 ) {
            break;
        }
        ++result;
    }
    return result;
}

i32
text_char_at_point(TextLayout* layout, v2d p)
{
    f64 top = layout->lines.data[0].baseline - layout->ascent;
    f64 slack = (layout->line_height - layout->ascent - layout->descent) / 2;
    f64 row = floor((p.y - top + slack) / layout->line_height);
    i32 line_i = (i32)min(max(row, 0.0), (f64)(layout->lines.count - 1));
    return text_char_at_x(layout, line_i, p.x);
}

TextTransform
text_transform(TextBlock* block, CanvasView* view, f64 scale)
{
    f64 c = cos((f64)view->angle);
    f64 s = sin((f64)view->angle);
    f64 x = (f64)(block->position.x - view->pan_center.x) / scale;
    f64 y = (f64)(block->position.y - view->pan_center.y) / scale;

    TextTransform t = {};
    t.x = x*c + y*s + view->zoom_center.x;
    t.y = y*c - x*s + view->zoom_center.y;
    t.cos_angle = cos((f64)block->angle - view->angle);
    t.sin_angle = sin((f64)block->angle - view->angle);
    t.scale = scale;
    return t;
}

v2d
text_to_raster(TextTransform* t, v2d p)
{
    return v2d{
        t->x + (p.x*t->cos_angle - p.y*t->sin_angle) / t->scale,
        t->y + (p.y*t->cos_angle + p.x*t->sin_angle) / t->scale,
    };
}

v2d
raster_to_text(TextTransform* t, v2d p)
{
    f64 x = (p.x - t->x) * t->scale;
    f64 y = (p.y - t->y) * t->scale;
    return v2d{ x*t->cos_angle + y*t->sin_angle, y*t->cos_angle - x*t->sin_angle };
}

v2l
raster_to_canvas_exact(CanvasView* view, v2d p)
{
    f64 c = cos((f64)view->angle);
    f64 s = sin((f64)view->angle);
    f64 x = (p.x - view->zoom_center.x) * view->scale;
    f64 y = (p.y - view->zoom_center.y) * view->scale;
    return v2l{
        view->pan_center.x + (i64)llround(x*c - y*s),
        view->pan_center.y + (i64)llround(y*c + x*s),
    };
}

void
text_get_corners(TextBlock* block, f64 height, v2l* out_corners)
{
    f64 c = cos((f64)block->angle);
    f64 s = sin((f64)block->angle);
    v2d corners[4] = { {0, 0}, {block->width, 0}, {block->width, height}, {0, height} };
    for ( int i = 0; i < 4; ++i ) {
        out_corners[i] = block->position + v2l{
            (i64)llround(corners[i].x*c - corners[i].y*s),
            (i64)llround(corners[i].y*c + corners[i].x*s),
        };
    }
}

static void
add_edge(DArray<v2f>* out, v2d pivot, v2d a, v2d b)
{
    push(out, v2f{ (f32)pivot.x, (f32)pivot.y });
    push(out, v2f{ (f32)a.x, (f32)a.y });
    push(out, v2f{ (f32)b.x, (f32)b.y });
}

static int
num_curve_segments(f64 second_difference)
{
    return (int)min(max(ceil(sqrt(second_difference / TEXT_FLATNESS_PX)), 1.0), (f64)TEXT_MAX_SEGMENTS);
}

static void
glyph_mesh(TextFont* font, int glyph, TextTransform* t, v2d origin, f64 unit, DArray<v2f>* out)
{
    stbtt_vertex* vertices = NULL;
    int num_vertices = stbtt_GetGlyphShape(&font->info, glyph, &vertices);

    auto point = [&](int x, int y) {
        return text_to_raster(t, v2d{ origin.x + x*unit, origin.y - y*unit });
    };

    v2d pivot = {};
    v2d a = {};
    for ( int i = 0; i < num_vertices; ++i ) {
        stbtt_vertex* v = &vertices[i];
        v2d b = point(v->x, v->y);
        switch ( v->type ) {
            case STBTT_vmove: {
                pivot = b;
            } break;
            case STBTT_vline: {
                add_edge(out, pivot, a, b);
            } break;
            case STBTT_vcurve: {
                v2d c = point(v->cx, v->cy);
                int n = num_curve_segments(hypot(a.x - 2*c.x + b.x, a.y - 2*c.y + b.y) / 4);
                v2d p = a;
                for ( int k = 1; k <= n; ++k ) {
                    f64 u = (f64)k / n;
                    f64 w = 1 - u;
                    v2d q = { w*w*a.x + 2*u*w*c.x + u*u*b.x, w*w*a.y + 2*u*w*c.y + u*u*b.y };
                    add_edge(out, pivot, p, q);
                    p = q;
                }
            } break;
            case STBTT_vcubic: {
                v2d c = point(v->cx, v->cy);
                v2d d = point(v->cx1, v->cy1);
                f64 difference = max(hypot(a.x - 2*c.x + d.x, a.y - 2*c.y + d.y),
                                     hypot(c.x - 2*d.x + b.x, c.y - 2*d.y + b.y));
                int n = num_curve_segments(0.75 * difference);
                v2d p = a;
                for ( int k = 1; k <= n; ++k ) {
                    f64 u = (f64)k / n;
                    f64 w = 1 - u;
                    v2d q = {
                        w*w*w*a.x + 3*u*w*w*c.x + 3*u*u*w*d.x + u*u*u*b.x,
                        w*w*w*a.y + 3*u*w*w*c.y + 3*u*u*w*d.y + u*u*u*b.y,
                    };
                    add_edge(out, pivot, p, q);
                    p = q;
                }
            } break;
        }
        a = b;
    }
    if ( vertices ) {
        stbtt_FreeShape(&font->info, vertices);
    }
}

i64
text_mesh(TextBlock* block, TextTransform* t, i32 width, i32 height, DArray<v2f>* out, TextBounds* out_bounds)
{
    TextLayout layout = {};
    text_layout(block, &layout);

    const i64 first = out->count;
    const f64 unit = layout.font->unit * block->style.size;
    TextBounds bounds = { (f64)width, (f64)height, 0, 0 };

    for ( i64 li = 0; li < layout.lines.count; ++li ) {
        TextLine* line = &layout.lines.data[li];
        for ( i32 i = line->first; i < line->end; ++i ) {
            int glyph = stbtt_FindGlyphIndex(&layout.font->info, (int)block->chars[i]);
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            if ( !stbtt_GetGlyphBox(&layout.font->info, glyph, &x0, &y0, &x1, &y1) ) {
                continue;
            }
            v2d origin = { layout.char_x.data[i], line->baseline };
            TextBounds b = { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
            for ( int k = 0; k < 4; ++k ) {
                v2d p = text_to_raster(t, v2d{ origin.x + (k & 1 ? x1 : x0)*unit, origin.y - (k & 2 ? y1 : y0)*unit });
                b = { min(b.left, p.x), min(b.top, p.y), max(b.right, p.x), max(b.bottom, p.y) };
            }
            b = { b.left - 1, b.top - 1, b.right + 1, b.bottom + 1 };
            if ( b.right < 0 || b.bottom < 0 || b.left > width || b.top > height ) {
                continue;
            }
            bounds = {
                min(bounds.left, b.left), min(bounds.top, b.top),
                max(bounds.right, b.right), max(bounds.bottom, b.bottom),
            };
            glyph_mesh(layout.font, glyph, t, origin, unit, out);
        }
    }
    text_layout_free(&layout);

    *out_bounds = {
        max(bounds.left, 0.0), max(bounds.top, 0.0),
        min(bounds.right, (f64)width), min(bounds.bottom, (f64)height),
    };
    return out->count - first;
}

TextBlock*
text_copy(Arena* arena, TextBlock* block)
{
    TextBlock* copy = arena_alloc_elem(arena, TextBlock);
    *copy = *block;
    copy->chars = NULL;
    if ( block->num_chars > 0 ) {
        copy->chars = arena_alloc_array(arena, block->num_chars, u32);
        memcpy(copy->chars, block->chars, (size_t)block->num_chars*sizeof(u32));
    }
    return copy;
}

b32
text_is_equal(TextBlock* a, TextBlock* b)
{
    return a->position == b->position
           && a->angle == b->angle
           && a->width == b->width
           && strcmp(a->style.font, b->style.font) == 0
           && a->style.flags == b->style.flags
           && a->style.align == b->style.align
           && a->style.line_spacing == b->style.line_spacing
           && a->style.color == b->style.color
           && a->style.size == b->style.size
           && a->num_chars == b->num_chars
           && (a->num_chars == 0 || memcmp(a->chars, b->chars, (size_t)a->num_chars*sizeof(u32)) == 0);
}

b32
text_is_blank(TextBlock* block)
{
    for ( i32 i = 0; i < block->num_chars; ++i ) {
        if ( block->chars[i] != ' ' && block->chars[i] != '\n' ) {
            return false;
        }
    }
    return true;
}
