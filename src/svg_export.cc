// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#include "svg_export.h"

#include "canvas.h"
#include "milton.h"
#include "persist.h"
#include "platform.h"
#include "text.h"

#define SVG_OPACITY_STEPS   16
#define SVG_CELL_LEVELS     64

struct SvgPoint
{
    f64 x;
    f64 y;
    f64 r;
};

struct SvgBounds
{
    f64 left;
    f64 top;
    f64 right;
    f64 bottom;
};

struct SvgCurve
{
    b32 is_line;
    SvgPoint c1;
    SvgPoint c2;
    SvgPoint end;
};

typedef DArray<char> SvgText;

static void
text_append(SvgText* t, const char* str, i64 len)
{
    if ( t->data == NULL || t->count + len >= t->capacity ) {
        reserve(t, max(t->capacity*2, t->count + len + 64));
    }
    memcpy(t->data + t->count, str, (size_t)len);
    t->count += len;
    t->data[t->count] = '\0';
}

static void
text_append(SvgText* t, const char* str)
{
    text_append(t, str, (i64)strlen(str));
}

static void
text_append(SvgText* t, SvgText* other)
{
    if ( other->count > 0 ) {
        text_append(t, other->data, other->count);
    }
}

static void
text_format(SvgText* t, const char* format, ...)
{
    char buffer[1024];
    va_list args;
    va_start(args, format);
    int len = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    mlt_assert(len >= 0 && len < (int)sizeof(buffer));
    text_append(t, buffer, len);
}

static void
text_append_fixed(SvgText* t, i64 value, int decimals)
{
    char buffer[64];
    int i = sizeof(buffer);
    u64 v = value < 0 ? (u64)(-value) : (u64)value;

    while ( decimals > 0 && v % 10 == 0 ) {
        v /= 10;
        --decimals;
    }
    for ( int d = 0; d < decimals; ++d ) {
        buffer[--i] = (char)('0' + v % 10);
        v /= 10;
    }
    if ( decimals > 0 ) {
        buffer[--i] = '.';
    }
    if ( v > 0 || decimals <= 0 ) {
        do {
            buffer[--i] = (char)('0' + v % 10);
            v /= 10;
        } while ( v > 0 );
    }
    if ( value < 0 ) {
        buffer[--i] = '-';
    }
    text_append(t, buffer + i, (i64)sizeof(buffer) - i);
}

static void
text_append_number(SvgText* t, f64 value, int decimals)
{
    text_append_fixed(t, llround(value * pow(10.0, decimals)), decimals);
}

struct SvgString
{
    SvgText text;
    u64     hash;
    i32     next;
    i64     num_uses;
};

struct SvgStrings
{
    DArray<SvgString>   entries;
    DArray<i32>         buckets;
};

static i32
strings_add(SvgStrings* s, SvgText* text)
{
    const char* str = text->data ? text->data : "";
    i64 len = text->count;

    u64 hash = 14695981039346656037ull;
    for ( i64 i = 0; i < len; ++i ) {
        hash = (hash ^ (u8)str[i]) * 1099511628211ull;
    }

    if ( s->entries.count >= s->buckets.count ) {
        i64 num_buckets = max(s->buckets.count*2, (i64)256);
        reserve(&s->buckets, num_buckets + 1);
        s->buckets.count = num_buckets;
        for ( i64 i = 0; i < num_buckets; ++i ) {
            s->buckets.data[i] = -1;
        }
        for ( i64 i = 0; i < s->entries.count; ++i ) {
            SvgString* e = &s->entries.data[i];
            i32* bucket = &s->buckets.data[e->hash & (u64)(num_buckets-1)];
            e->next = *bucket;
            *bucket = (i32)i;
        }
    }

    i32* bucket = &s->buckets.data[hash & (u64)(s->buckets.count-1)];
    for ( i32 i = *bucket; i != -1; i = s->entries.data[i].next ) {
        SvgString* e = &s->entries.data[i];
        if ( e->hash == hash && e->text.count == len && memcmp(e->text.data, str, (size_t)len) == 0 ) {
            return i;
        }
    }

    SvgString e = {};
    text_append(&e.text, str, len);
    e.hash = hash;
    e.next = *bucket;
    *bucket = (i32)s->entries.count;
    push(&s->entries, e);
    return *bucket;
}

static const char*
strings_get(SvgStrings* s, i32 id)
{
    return s->entries.data[id].text.data;
}

static void
strings_free(SvgStrings* s)
{
    for ( i64 i = 0; i < s->entries.count; ++i ) {
        release(&s->entries.data[i].text);
    }
    release(&s->entries);
    release(&s->buckets);
}

static SvgBounds
bounds_empty()
{
    SvgBounds b = { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
    return b;
}

static b32
bounds_is_empty(SvgBounds b)
{
    return b.right < b.left || b.bottom < b.top;
}

static SvgBounds
bounds_union(SvgBounds a, SvgBounds b)
{
    SvgBounds r = { min(a.left, b.left), min(a.top, b.top), max(a.right, b.right), max(a.bottom, b.bottom) };
    return r;
}

static SvgBounds
bounds_grow(SvgBounds b, f64 by)
{
    SvgBounds r = { b.left - by, b.top - by, b.right + by, b.bottom + by };
    return r;
}

static SvgBounds
bounds_move(SvgBounds b, f64 x, f64 y)
{
    SvgBounds r = { b.left + x, b.top + y, b.right + x, b.bottom + y };
    return r;
}

static b32
bounds_touch(SvgBounds a, SvgBounds b)
{
    return a.left <= b.right && b.left <= a.right && a.top <= b.bottom && b.top <= a.bottom;
}

static SvgBounds
bounds_for_points(const SvgPoint* p, i64 n)
{
    SvgBounds b = bounds_empty();
    for ( i64 i = 0; i < n; ++i ) {
        SvgBounds disc = { p[i].x - p[i].r, p[i].y - p[i].r, p[i].x + p[i].r, p[i].y + p[i].r };
        b = bounds_union(b, disc);
    }
    return b;
}

static SvgPoint
point_sub(SvgPoint a, SvgPoint b)
{
    SvgPoint r = { a.x - b.x, a.y - b.y, a.r - b.r };
    return r;
}

static SvgPoint
point_scale(SvgPoint a, f64 s)
{
    SvgPoint r = { a.x*s, a.y*s, a.r*s };
    return r;
}

static SvgPoint
point_add_scaled(SvgPoint a, SvgPoint b, f64 s)
{
    SvgPoint r = { a.x + b.x*s, a.y + b.y*s, a.r + b.r*s };
    return r;
}

static SvgPoint
point_lerp(SvgPoint a, SvgPoint b, f64 t)
{
    return point_add_scaled(a, point_sub(b, a), t);
}

static f64
point_dot(SvgPoint a, SvgPoint b)
{
    return a.x*b.x + a.y*b.y + a.r*b.r;
}

static f64
point_length(SvgPoint a)
{
    return sqrt(point_dot(a, a));
}

static f64
distance_xy(SvgPoint a, SvgPoint b)
{
    f64 dx = b.x - a.x;
    f64 dy = b.y - a.y;
    return sqrt(dx*dx + dy*dy);
}

static f64
outline_error(SvgPoint a, SvgPoint b)
{
    return distance_xy(a, b) + fabs(b.r - a.r);
}

static f64
outline_error_to_segment(SvgPoint p, SvgPoint a, SvgPoint b)
{
    f64 abx = b.x - a.x;
    f64 aby = b.y - a.y;
    f64 len_sq = abx*abx + aby*aby;
    f64 t = 0;
    if ( len_sq > 0 ) {
        t = ((p.x - a.x)*abx + (p.y - a.y)*aby) / len_sq;
        t = min(max(t, 0.0), 1.0);
    }
    return outline_error(p, point_lerp(a, b, t));
}

static f64
distance_to_segment(SvgPoint p, SvgPoint a, SvgPoint b)
{
    p.r = a.r = b.r = 0;
    return outline_error_to_segment(p, a, b);
}

static f64
distance_between_segments(SvgPoint a, SvgPoint b, SvgPoint c, SvgPoint d)
{
    f64 abc = (b.x - a.x)*(c.y - a.y) - (b.y - a.y)*(c.x - a.x);
    f64 abd = (b.x - a.x)*(d.y - a.y) - (b.y - a.y)*(d.x - a.x);
    f64 cda = (d.x - c.x)*(a.y - c.y) - (d.y - c.y)*(a.x - c.x);
    f64 cdb = (d.x - c.x)*(b.y - c.y) - (d.y - c.y)*(b.x - c.x);
    if ( ((abc < 0) != (abd < 0)) && ((cda < 0) != (cdb < 0)) ) {
        return 0;
    }
    f64 ab_cd = min(distance_to_segment(a, c, d), distance_to_segment(b, c, d));
    f64 cd_ab = min(distance_to_segment(c, a, b), distance_to_segment(d, a, b));
    return min(ab_cd, cd_ab);
}

static void
simplify_indices(const SvgPoint* p, i32 n, f64 tolerance, DArray<i32>* out)
{
    DArray<v2i> pending = {};
    push(out, 0);
    if ( n > 1 ) {
        push(&pending, v2i{0, n-1});
    }
    while ( pending.count > 0 ) {
        v2i range = pop(&pending);
        f64 worst = tolerance;
        i32 worst_i = -1;
        for ( i32 i = range.x+1; i < range.y; ++i ) {
            f64 error = outline_error_to_segment(p[i], p[range.x], p[range.y]);
            if ( error > worst ) {
                worst = error;
                worst_i = i;
            }
        }
        if ( worst_i == -1 ) {
            push(out, range.y);
        }
        else {
            push(&pending, v2i{worst_i, range.y});
            push(&pending, v2i{range.x, worst_i});
        }
    }
    release(&pending);
}

static SvgPoint
bezier_at(const SvgPoint* b, f64 t)
{
    SvgPoint ab = point_lerp(b[0], b[1], t);
    SvgPoint bc = point_lerp(b[1], b[2], t);
    SvgPoint cd = point_lerp(b[2], b[3], t);
    return point_lerp(point_lerp(ab, bc, t), point_lerp(bc, cd, t), t);
}

static SvgPoint
curve_tangent(const SvgPoint* p, i32 n, i32 step, f64 window)
{
    SvgPoint sum = {};
    for ( i32 i = 1; i < n; ++i ) {
        sum = point_add_scaled(sum, point_sub(p[i*step], p[0]), 1);
        if ( distance_xy(p[i*step], p[0]) > window && point_length(sum) > 0 ) {
            break;
        }
    }
    if ( point_length(sum) == 0 ) {
        sum = point_sub(p[step], p[0]);
    }
    f64 len = point_length(sum);
    return len > 0 ? point_scale(sum, 1/len) : sum;
}

static void
fit_beziers(const SvgPoint* p, f64* u, i32 n, SvgPoint tan0, SvgPoint tan1, f64 tolerance, DArray<SvgCurve>* out)
{
    SvgPoint b[4] = { p[0], p[0], p[n-1], p[n-1] };
    f64 chord = point_length(point_sub(p[n-1], p[0]));

    if ( n == 2 ) {
        SvgCurve c = {};
        c.c1 = point_add_scaled(p[0], tan0, chord/3);
        c.c2 = point_add_scaled(p[1], tan1, chord/3);
        c.end = p[1];
        push(out, c);
        return;
    }

    u[0] = 0;
    for ( i32 i = 1; i < n; ++i ) {
        u[i] = u[i-1] + point_length(point_sub(p[i], p[i-1]));
    }
    f64 length = u[n-1];
    for ( i32 i = 1; i < n; ++i ) {
        u[i] /= length;
    }

    i32 worst_i = n/2;

    for ( int iteration = 0; iteration < 5; ++iteration ) {
        f64 c00 = 0, c01 = 0, c11 = 0, x0 = 0, x1 = 0;
        f64 tt = point_dot(tan0, tan1);
        for ( i32 i = 0; i < n; ++i ) {
            f64 t = u[i];
            f64 s = 1 - t;
            f64 b0 = s*s*s;
            f64 b1 = 3*s*s*t;
            f64 b2 = 3*s*t*t;
            f64 b3 = t*t*t;
            SvgPoint d = p[i];
            d = point_add_scaled(d, p[0], -(b0 + b1));
            d = point_add_scaled(d, p[n-1], -(b2 + b3));
            c00 += b1*b1;
            c01 += b1*b2*tt;
            c11 += b2*b2;
            x0 += b1*point_dot(tan0, d);
            x1 += b2*point_dot(tan1, d);
        }
        f64 det = c00*c11 - c01*c01;
        f64 h0 = 0;
        f64 h1 = 0;
        if ( fabs(det) > 1e-12 ) {
            h0 = (x0*c11 - x1*c01) / det;
            h1 = (c00*x1 - c01*x0) / det;
        }
        if ( h0 < 1e-3*length || h1 < 1e-3*length || h0 > 2*length || h1 > 2*length ) {
            h0 = h1 = chord/3;
        }
        b[1] = point_add_scaled(p[0], tan0, h0);
        b[2] = point_add_scaled(p[n-1], tan1, h1);

        f64 worst = 0;
        for ( i32 i = 1; i < n-1; ++i ) {
            f64 error = outline_error(p[i], bezier_at(b, u[i]));
            if ( error > worst ) {
                worst = error;
                worst_i = i;
            }
        }
        if ( worst <= tolerance ) {
            SvgCurve c = {};
            c.c1 = b[1];
            c.c2 = b[2];
            c.end = b[3];
            push(out, c);
            return;
        }
        if ( worst > 5*tolerance ) {
            break;
        }

        SvgPoint d1[3];
        SvgPoint d2[2];
        for ( int i = 0; i < 3; ++i ) {
            d1[i] = point_scale(point_sub(b[i+1], b[i]), 3);
        }
        for ( int i = 0; i < 2; ++i ) {
            d2[i] = point_scale(point_sub(d1[i+1], d1[i]), 2);
        }
        for ( i32 i = 1; i < n-1; ++i ) {
            f64 t = u[i];
            SvgPoint d = point_sub(bezier_at(b, t), p[i]);
            SvgPoint q1 = point_lerp(point_lerp(d1[0], d1[1], t), point_lerp(d1[1], d1[2], t), t);
            SvgPoint q2 = point_lerp(d2[0], d2[1], t);
            f64 denominator = point_dot(q1, q1) + point_dot(d, q2);
            if ( denominator != 0 ) {
                t -= point_dot(d, q1) / denominator;
            }
            u[i] = min(max(t, 0.0), 1.0);
        }
    }

    SvgPoint before = curve_tangent(p + worst_i, worst_i+1, -1, 8*tolerance);
    SvgPoint after = curve_tangent(p + worst_i, n-worst_i, 1, 8*tolerance);
    SvgPoint middle = point_sub(before, after);
    f64 len = point_length(middle);
    middle = len > 1e-6 ? point_scale(middle, 1/len) : before;

    fit_beziers(p, u, worst_i+1, tan0, middle, tolerance, out);
    fit_beziers(p + worst_i, u + worst_i, n-worst_i, point_scale(middle, -1), tan1, tolerance, out);
}

static void
smooth_samples(SvgPoint* p, const SvgPoint* original, i32 n, f64 max_distance)
{
    for ( int pass = 0; pass < 10; ++pass ) {
        SvgPoint prev = p[0];
        for ( i32 i = 1; i < n-1; ++i ) {
            SvgPoint average = point_lerp(p[i], point_lerp(prev, p[i+1], 0.5), 0.5);
            prev = p[i];

            f64 distance = outline_error(average, original[i]);
            if ( distance > max_distance ) {
                average = point_lerp(original[i], average, max_distance/distance);
            }
            p[i] = average;
        }
    }
}

static void
fit_curves(const SvgPoint* p, i32 n, f64 tolerance, DArray<SvgCurve>* out)
{
    if ( n < 2 ) {
        return;
    }

    DArray<i32> vertices = {};
    simplify_indices(p, n, tolerance, &vertices);

    DArray<SvgPoint> samples = {};
    DArray<SvgPoint> smooth = {};
    DArray<f64> scratch = {};
    DArray<SvgCurve> curves = {};

    i64 first = 0;
    while ( first < vertices.count-1 ) {
        i64 last = first+1;
        for ( ; last < vertices.count-1; ++last ) {
            SvgPoint a = point_sub(p[vertices.data[last]], p[vertices.data[last-1]]);
            SvgPoint b = point_sub(p[vertices.data[last+1]], p[vertices.data[last]]);
            f64 len_a = sqrt(a.x*a.x + a.y*a.y);
            f64 len_b = sqrt(b.x*b.x + b.y*b.y);
            if ( a.x*b.x + a.y*b.y < 0.7*len_a*len_b ) {
                break;
            }
        }

        i64 num_lines = last - first;
        reset(&curves);

        if ( num_lines > 1 ) {
            i32 i0 = vertices.data[first];
            i32 i1 = vertices.data[last];

            f64 length = 0;
            for ( i32 i = i0; i < i1; ++i ) {
                length += point_length(point_sub(p[i+1], p[i]));
            }
            f64 spacing = max(2*tolerance, length/2000);

            reset(&samples);
            push(&samples, p[i0]);
            for ( i32 i = i0; i < i1; ++i ) {
                f64 len = point_length(point_sub(p[i+1], p[i]));
                if ( len > 0 ) {
                    i32 steps = (i32)ceil(len / spacing);
                    for ( i32 s = 1; s <= steps; ++s ) {
                        push(&samples, point_lerp(p[i], p[i+1], (f64)s/steps));
                    }
                }
            }
            i32 count = (i32)samples.count;
            if ( count > 1 ) {
                reset(&smooth);
                for ( i32 i = 0; i < count; ++i ) {
                    push(&smooth, samples.data[i]);
                }
                smooth_samples(smooth.data, samples.data, count, 0.6*tolerance);

                reserve(&scratch, count+1);
                f64 window = min(8*tolerance, length/4);
                fit_beziers(smooth.data, scratch.data, count,
                            curve_tangent(smooth.data, count, 1, window),
                            curve_tangent(smooth.data + count-1, count, -1, window),
                            0.6*tolerance, &curves);
            }
        }

        if ( num_lines == 1 || curves.count == 0 || 2*num_lines <= 3*curves.count ) {
            for ( i64 v = first+1; v <= last; ++v ) {
                SvgCurve c = {};
                c.is_line = true;
                c.end = p[vertices.data[v]];
                push(out, c);
            }
        }
        else {
            for ( i64 i = 0; i < curves.count; ++i ) {
                push(out, curves.data[i]);
            }
        }
        first = last;
    }

    release(&curves);
    release(&scratch);
    release(&smooth);
    release(&samples);
    release(&vertices);
}

struct SvgPath
{
    SvgText*    text;
    int         decimals;
    f64         unit;
    i64         x;
    i64         y;
    char        command;
};

static SvgPath
path_begin(SvgText* text, int decimals)
{
    SvgPath path = {};
    path.text = text;
    path.decimals = decimals;
    path.unit = pow(10.0, decimals);
    return path;
}

static void
path_command(SvgPath* path, char command)
{
    text_append(path->text, path->command != command ? &command : " ", 1);
    path->command = command;
}

static void
path_number(SvgPath* path, i64 value)
{
    char last = path->text->data[path->text->count-1];
    if ( value < 0 && last == ' ' ) {
        path->text->count--;
    }
    else if ( value >= 0 && last >= '0' && last <= '9' ) {
        text_append(path->text, ",", 1);
    }
    text_append_fixed(path->text, value, path->decimals);
}

static void
path_move(SvgPath* path, f64 x, f64 y)
{
    path->command = 0;
    path_command(path, 'M');
    path->x = llround(x * path->unit);
    path->y = llround(y * path->unit);
    path_number(path, path->x);
    path_number(path, path->y);
}

static void
path_line(SvgPath* path, f64 x, f64 y)
{
    i64 dx = llround(x * path->unit) - path->x;
    i64 dy = llround(y * path->unit) - path->y;
    if ( dx == 0 && dy == 0 ) {
        return;
    }
    if ( dy == 0 ) {
        path_command(path, 'h');
        path_number(path, dx);
    }
    else if ( dx == 0 ) {
        path_command(path, 'v');
        path_number(path, dy);
    }
    else {
        path_command(path, 'l');
        path_number(path, dx);
        path_number(path, dy);
    }
    path->x += dx;
    path->y += dy;
}

static void
path_bezier(SvgPath* path, SvgPoint c1, SvgPoint c2, SvgPoint end)
{
    path_command(path, 'c');
    path_number(path, llround(c1.x * path->unit) - path->x);
    path_number(path, llround(c1.y * path->unit) - path->y);
    path_number(path, llround(c2.x * path->unit) - path->x);
    path_number(path, llround(c2.y * path->unit) - path->y);
    i64 x = llround(end.x * path->unit);
    i64 y = llround(end.y * path->unit);
    path_number(path, x - path->x);
    path_number(path, y - path->y);
    path->x = x;
    path->y = y;
}

static void
path_arc(SvgPath* path, f64 radius, b32 is_large, f64 x, f64 y)
{
    i64 dx = llround(x * path->unit) - path->x;
    i64 dy = llround(y * path->unit) - path->y;
    i64 r = llround(radius * path->unit);
    if ( (dx == 0 && dy == 0) || r == 0 ) {
        path_line(path, x, y);
        return;
    }
    path_command(path, 'a');
    path_number(path, r);
    path_number(path, r);
    text_append(path->text, is_large ? " 0 1 1" : " 0 0 1");
    path_number(path, dx);
    path_number(path, dy);
    path->x += dx;
    path->y += dy;
}

static void
path_close(SvgPath* path)
{
    text_append(path->text, "z", 1);
    path->command = 0;
}

static void
path_curves(SvgPath* path, DArray<SvgCurve>* curves)
{
    for ( i64 i = 0; i < curves->count; ++i ) {
        SvgCurve* c = &curves->data[i];
        if ( c->is_line ) {
            path_line(path, c->end.x, c->end.y);
        }
        else {
            path_bezier(path, c->c1, c->c2, c->end);
        }
    }
}

static void
path_circle(SvgPath* path, SvgPoint p)
{
    path_move(path, p.x - p.r, p.y);
    path_arc(path, p.r, false, p.x + p.r, p.y);
    path_arc(path, p.r, false, p.x - p.r, p.y);
    path_close(path);
}

static void
brush_tangents(SvgPoint p, SvgPoint q, SvgPoint* out_left, SvgPoint* out_right)
{
    f64 d = distance_xy(p, q);
    f64 tx = (q.x - p.x) / d;
    f64 ty = (q.y - p.y) / d;
    f64 slope = min(max((q.r - p.r) / d, -1.0), 1.0);
    f64 h = sqrt(1 - slope*slope);
    SvgPoint left = { -slope*tx + h*ty, -slope*ty - h*tx, 0 };
    SvgPoint right = { -slope*tx - h*ty, -slope*ty + h*tx, 0 };
    *out_left = left;
    *out_right = right;
}

static void
path_side(SvgPath* path, DArray<SvgPoint>* side, f64 tolerance)
{
    DArray<SvgCurve> curves = {};
    for ( i64 i = 0; i < side->count; ++i ) {
        side->data[i].r = 0;
    }
    fit_curves(side->data, (i32)side->count, tolerance, &curves);
    path_curves(path, &curves);
    release(&curves);
}

static void
path_outline(SvgPath* path, const SvgPoint* points, i32 num_points, b32 flat_start, b32 flat_end, f64 tolerance)
{
    DArray<SvgPoint> brush = {};
    for ( i32 i = 0; i < num_points; ++i ) {
        SvgPoint p = points[i];
        while ( brush.count > 0
                && distance_xy(brush.data[brush.count-1], p) + brush.data[brush.count-1].r <= p.r + 1e-9 ) {
            --brush.count;
        }
        if ( brush.count == 0
             || distance_xy(brush.data[brush.count-1], p) + p.r > brush.data[brush.count-1].r + 1e-9 ) {
            push(&brush, p);
        }
    }

    SvgPoint* b = brush.data;
    i32 n = (i32)brush.count;

    if ( n == 1 ) {
        path_circle(path, b[0]);
        release(&brush);
        return;
    }

    DArray<SvgPoint> left = {};
    DArray<SvgPoint> right = {};

    i32 start = 0;
    while ( start < n-1 ) {
        reset(&left);
        reset(&right);

        SvgPoint ul, ur;
        brush_tangents(b[start], b[start+1], &ul, &ur);
        push(&left, point_add_scaled(b[start], ul, b[start].r));
        push(&right, point_add_scaled(b[start], ur, b[start].r));

        i32 end = start;
        b32 stop = false;
        for ( i32 i = start; i < n-1 && !stop; ++i ) {
            SvgPoint p = b[i];
            SvgPoint q = b[i+1];
            f64 tx = q.x - p.x;
            f64 ty = q.y - p.y;

            SvgPoint end_ul = ul;
            SvgPoint end_ur = ur;
            if ( i+2 < n ) {
                f64 nx = b[i+2].x - q.x;
                f64 ny = b[i+2].y - q.y;
                stop = tx*nx + ty*ny < 0.5*sqrt((tx*tx + ty*ty)*(nx*nx + ny*ny));

                SvgPoint next_ul, next_ur;
                brush_tangents(q, b[i+2], &next_ul, &next_ur);
                if ( !stop ) {
                    SvgPoint l = point_add_scaled(ul, next_ul, 1);
                    SvgPoint r = point_add_scaled(ur, next_ur, 1);
                    end_ul = point_scale(l, 1/max(point_length(l), 1e-9));
                    end_ur = point_scale(r, 1/max(point_length(r), 1e-9));
                }
                ul = next_ul;
                ur = next_ur;
            }
            SvgPoint pl = point_add_scaled(q, end_ul, q.r);
            SvgPoint pr = point_add_scaled(q, end_ur, q.r);
            SvgPoint dl = point_sub(pl, left.data[left.count-1]);
            SvgPoint dr = point_sub(pr, right.data[right.count-1]);

            if ( dl.x*tx + dl.y*ty < 0 || dr.x*tx + dr.y*ty < 0 ) {
                break;
            }
            push(&left, pl);
            push(&right, pr);
            end = i+1;
        }

        i32 straight_end = start+1;
        for ( i32 i = start+2; i < n && i < start+64; ++i ) {
            b32 is_close = true;
            for ( i32 j = start+1; j < i && is_close; ++j ) {
                is_close = outline_error_to_segment(b[j], b[start], b[i]) <= tolerance;
            }
            if ( !is_close ) {
                break;
            }
            if ( distance_xy(b[start], b[i]) > fabs(b[start].r - b[i].r) ) {
                straight_end = i;
            }
        }

        i32 before_end = end-1;
        i32 after_start = start+1;
        if ( straight_end >= end ) {
            end = straight_end;
            before_end = start;
            after_start = end;
            brush_tangents(b[start], b[end], &ul, &ur);
            reset(&left);
            reset(&right);
            push(&left, point_add_scaled(b[start], ul, b[start].r));
            push(&left, point_add_scaled(b[end], ul, b[end].r));
            push(&right, point_add_scaled(b[start], ur, b[start].r));
            push(&right, point_add_scaled(b[end], ur, b[end].r));
        }

        for ( i64 i = 0; i < right.count/2; ++i ) {
            swap(right.data[i], right.data[right.count-1-i]);
        }

        path_move(path, left.data[0].x, left.data[0].y);
        path_side(path, &left, tolerance);
        if ( flat_end && end == n-1 ) {
            path_line(path, right.data[0].x, right.data[0].y);
        }
        else {
            path_arc(path, b[end].r, b[end].r > b[before_end].r, right.data[0].x, right.data[0].y);
        }
        path_side(path, &right, tolerance);
        if ( !flat_start || start != 0 ) {
            path_arc(path, b[start].r, b[start].r > b[after_start].r, left.data[0].x, left.data[0].y);
        }
        path_close(path);

        start = end;
    }

    release(&left);
    release(&right);
    release(&brush);
}

static void
sample_curves(SvgPoint start, DArray<SvgCurve>* curves, b32 sample_lines, f64 tolerance, DArray<SvgPoint>* out)
{
    push(out, start);
    SvgPoint prev = start;
    for ( i64 ci = 0; ci < curves->count; ++ci ) {
        SvgCurve* c = &curves->data[ci];
        if ( c->is_line ) {
            i32 steps = 1;
            if ( sample_lines ) {
                steps = (i32)min(max(ceil(point_length(point_sub(c->end, prev)) / (6*tolerance)), 1.0), 32.0);
            }
            for ( i32 s = 1; s <= steps; ++s ) {
                push(out, point_lerp(prev, c->end, (f64)s/steps));
            }
        }
        else {
            SvgPoint b[4] = { prev, c->c1, c->c2, c->end };
            f64 length = 0;
            f64 turn = 0;
            f64 radius = max(max(b[0].r, b[1].r), max(b[2].r, b[3].r));
            for ( int i = 0; i < 3; ++i ) {
                length += point_length(point_sub(b[i+1], b[i]));
            }
            for ( int i = 0; i < 2; ++i ) {
                SvgPoint d0 = point_sub(b[i+1], b[i]);
                SvgPoint d1 = point_sub(b[i+2], b[i+1]);
                turn += fabs(atan2(d0.x*d1.y - d0.y*d1.x, d0.x*d1.x + d0.y*d1.y));
            }
            f64 wanted = max(length / (6*tolerance), turn / sqrt(tolerance / max(radius, tolerance)));
            i32 steps = (i32)min(max(ceil(wanted), 4.0), 64.0);
            for ( i32 s = 1; s <= steps; ++s ) {
                push(out, bezier_at(b, (f64)s/steps));
            }
        }
        prev = c->end;
    }
}

struct SvgIndexEntry
{
    u64 key;
    i32 stroke;
    i32 next;
    i32 next_in_level;
};

struct SvgIndex
{
    DArray<SvgIndexEntry> entries;
    DArray<i32> buckets;

    i32 level_first[SVG_CELL_LEVELS];
    i64 level_count[SVG_CELL_LEVELS];

    DArray<i32> last_query;
    i32 num_queries;
};

static f64
index_cell_size(int level)
{
    return ldexp(1.0, level - 16);
}

static u64
index_key(int level, i64 x, i64 y)
{
    u64 key = (u64)x * 0x9E3779B97F4A7C15ull;
    key = (key ^ (key >> 29)) + (u64)y * 0xBF58476D1CE4E5B9ull;
    key = (key ^ (key >> 32)) * 0x94D049BB133111EBull + (u64)level;
    return key ^ (key >> 31);
}

static void
index_init(SvgIndex* index, i64 num_strokes)
{
    memset(index, 0, sizeof(*index));
    i64 num_buckets = 1024;
    while ( num_buckets < num_strokes*4 ) {
        num_buckets *= 2;
    }
    reserve(&index->buckets, num_buckets + 1);
    index->buckets.count = num_buckets;
    for ( i64 i = 0; i < num_buckets; ++i ) {
        index->buckets.data[i] = -1;
    }
    reserve(&index->last_query, num_strokes + 1);
    index->last_query.count = num_strokes;
    for ( i64 i = 0; i < num_strokes; ++i ) {
        index->last_query.data[i] = -1;
    }
    for ( int i = 0; i < SVG_CELL_LEVELS; ++i ) {
        index->level_first[i] = -1;
    }
}

static void
index_free(SvgIndex* index)
{
    release(&index->entries);
    release(&index->buckets);
    release(&index->last_query);
}

static void
index_add(SvgIndex* index, i32 stroke, SvgBounds bounds)
{
    f64 size = max(bounds.right - bounds.left, bounds.bottom - bounds.top);
    int level = 0;
    while ( level < SVG_CELL_LEVELS-1 && index_cell_size(level) < size ) {
        ++level;
    }
    f64 cell = index_cell_size(level);

    b32 is_first = true;
    for ( i64 y = (i64)floor(bounds.top/cell); y <= (i64)floor(bounds.bottom/cell); ++y ) {
        for ( i64 x = (i64)floor(bounds.left/cell); x <= (i64)floor(bounds.right/cell); ++x ) {
            u64 key = index_key(level, x, y);
            i32* bucket = &index->buckets.data[key & (u64)(index->buckets.count-1)];
            SvgIndexEntry e = { key, stroke, *bucket, -1 };
            i32 entry_i = (i32)index->entries.count;
            if ( is_first ) {
                e.next_in_level = index->level_first[level];
                index->level_first[level] = entry_i;
                is_first = false;
            }
            *bucket = entry_i;
            push(&index->entries, e);
        }
    }
    index->level_count[level]++;
}

static void
index_query(SvgIndex* index, SvgBounds bounds, DArray<i32>* out)
{
    reset(out);
    i32 query = index->num_queries++;

    for ( int level = 0; level < SVG_CELL_LEVELS; ++level ) {
        if ( index->level_count[level] == 0 ) {
            continue;
        }
        f64 cell = index_cell_size(level);
        f64 num_cells = ((bounds.right - bounds.left)/cell + 1) * ((bounds.bottom - bounds.top)/cell + 1);

        if ( num_cells > (f64)index->level_count[level] ) {
            for ( i32 i = index->level_first[level]; i != -1; i = index->entries.data[i].next_in_level ) {
                push(out, index->entries.data[i].stroke);
            }
            continue;
        }
        for ( i64 y = (i64)floor(bounds.top/cell); y <= (i64)floor(bounds.bottom/cell); ++y ) {
            for ( i64 x = (i64)floor(bounds.left/cell); x <= (i64)floor(bounds.right/cell); ++x ) {
                u64 key = index_key(level, x, y);
                i32 i = index->buckets.data[key & (u64)(index->buckets.count-1)];
                for ( ; i != -1; i = index->entries.data[i].next ) {
                    SvgIndexEntry* e = &index->entries.data[i];
                    if ( e->key == key && index->last_query.data[e->stroke] != query ) {
                        index->last_query.data[e->stroke] = query;
                        push(out, e->stroke);
                    }
                }
            }
        }
    }
}

struct SvgStroke
{
    Stroke*     source;
    SvgBounds   bounds;
    i64         first_point;
    i32         num_points;
    f64         tolerance;
    b32         is_eraser;

    i32         erasers_after;
    i32         erasers_before;
};

struct SvgShape
{
    i32     paint;
    i32     width;
    SvgText path;
};

struct SvgItem
{
    DArray<SvgShape> shapes;
    SvgText     path;
    b32         is_solid;
    SvgBounds   bounds;
    i32         erasers_after;
    i32         erasers_before;
    i32         mask;
};

struct SvgMask
{
    i32         erasers;
    SvgBounds   bounds;
};

struct SvgLayer
{
    Layer*          source;
    SvgBounds       bounds;
    f64             blurs[16];
    int             num_blurs;
    i64             first_stroke;
    i64             last_stroke;
    DArray<SvgItem> items;
};

struct SvgExporter
{
    f64 scale;
    f64 cos_angle;
    f64 sin_angle;
    v2l origin;
    b32 has_origin;

    DArray<SvgPoint>    points;
    DArray<SvgStroke>   strokes;
    DArray<SvgLayer>    layers;
    DArray<SvgMask>     masks;

    SvgStrings  styles;
    DArray<i64> class_for_style;

    SvgStrings  lists;
    SvgText     scratch;

    i32 num_shared_paths;
    i64 num_elements;
    i64 num_texts;
};

static i64
greatest_common_divisor(i64 a, i64 b)
{
    a = MLT_ABS(a);
    b = MLT_ABS(b);
    while ( b != 0 ) {
        i64 t = a % b;
        a = b;
        b = t;
    }
    return a;
}

static int
decimals_for_tolerance(f64 tolerance)
{
    int decimals = 0;
    f64 unit = 1;
    while ( unit > tolerance/2 && decimals < 8 ) {
        unit /= 10;
        ++decimals;
    }
    return decimals;
}

static void
stroke_points(SvgExporter* ex, Stroke* s, DArray<SvgPoint>* out)
{
    reset(out);
    for ( i32 i = 0; i < s->num_points; ++i ) {
        f64 dx = (f64)(s->points[i].x - ex->origin.x) / ex->scale;
        f64 dy = (f64)(s->points[i].y - ex->origin.y) / ex->scale;
        SvgPoint p = {
            dx*ex->cos_angle + dy*ex->sin_angle,
            dy*ex->cos_angle - dx*ex->sin_angle,
            (f64)s->brush.radius * s->pressures[i] / ex->scale,
        };
        if ( out->count > 0 && distance_xy(out->data[out->count-1], p) == 0 ) {
            SvgPoint* last = &out->data[out->count-1];
            last->r = max(last->r, p.r);
        }
        else {
            push(out, p);
        }
    }
}

static f64
stroke_export_tolerance(SvgExporter* ex, Stroke* s)
{
    i64 pixel = 0;
    f32 max_pressure = 0;
    for ( i32 i = 0; i < s->num_points; ++i ) {
        pixel = greatest_common_divisor(pixel, s->points[i].x - s->points[0].x);
        pixel = greatest_common_divisor(pixel, s->points[i].y - s->points[0].y);
        max_pressure = max(max_pressure, s->pressures[i]);
    }
    f64 radius = (f64)s->brush.radius * max_pressure;
    f64 tolerance = min(max(0.75*pixel, 0.002*radius), 0.5*radius);
    return max(tolerance / ex->scale, 1e-7);
}

static b32
strokes_touch(SvgExporter* ex, SvgStroke* a, SvgStroke* b)
{
    f64 margin = a->tolerance + b->tolerance;
    if ( !bounds_touch(bounds_grow(a->bounds, margin), b->bounds) ) {
        return false;
    }
    SvgPoint* pa = &ex->points.data[a->first_point];
    SvgPoint* pb = &ex->points.data[b->first_point];

    for ( i32 i = 0; i < max(a->num_points-1, 1); ++i ) {
        SvgPoint a0 = pa[i];
        SvgPoint a1 = pa[min(i+1, a->num_points-1)];
        f64 radius_a = max(a0.r, a1.r) + margin;
        SvgBounds box = {
            min(a0.x, a1.x) - radius_a, min(a0.y, a1.y) - radius_a,
            max(a0.x, a1.x) + radius_a, max(a0.y, a1.y) + radius_a,
        };
        if ( !bounds_touch(box, b->bounds) ) {
            continue;
        }
        for ( i32 j = 0; j < max(b->num_points-1, 1); ++j ) {
            SvgPoint b0 = pb[j];
            SvgPoint b1 = pb[min(j+1, b->num_points-1)];
            f64 radius_b = max(b0.r, b1.r);
            SvgBounds other = {
                min(b0.x, b1.x) - radius_b, min(b0.y, b1.y) - radius_b,
                max(b0.x, b1.x) + radius_b, max(b0.y, b1.y) + radius_b,
            };
            if ( bounds_touch(box, other) && distance_between_segments(a0, a1, b0, b1) <= radius_a + radius_b ) {
                return true;
            }
        }
    }
    return false;
}

static i32
add_paint(SvgExporter* ex, v3f color, f64 opacity, b32 is_line)
{
    int rgb[3];
    for ( int i = 0; i < 3; ++i ) {
        rgb[i] = (int)(clamp(color.d[i], 0.0f, 1.0f) * 255.0f + 0.5f);
    }
    char hex[16];
    if ( rgb[0] % 17 == 0 && rgb[1] % 17 == 0 && rgb[2] % 17 == 0 ) {
        snprintf(hex, sizeof(hex), "#%x%x%x", rgb[0]/17, rgb[1]/17, rgb[2]/17);
    }
    else {
        snprintf(hex, sizeof(hex), "#%02x%02x%02x", rgb[0], rgb[1], rgb[2]);
    }

    SvgText* t = &ex->scratch;
    reset(t);
    const char* property = is_line ? "stroke" : "fill";
    if ( is_line ) {
        text_append(t, "fill:none;");
    }
    if ( is_line || strcmp(hex, "#000") != 0 ) {
        text_format(t, "%s:%s;", property, hex);
    }
    if ( opacity < 0.9995 ) {
        text_format(t, "%s-opacity:", property);
        text_append_number(t, opacity, 3);
        text_append(t, ";");
    }
    if ( t->count == 0 ) {
        return -1;
    }
    t->count--;
    return strings_add(&ex->styles, t);
}

static i32
add_width(SvgExporter* ex, f64 width, int decimals)
{
    SvgText* t = &ex->scratch;
    reset(t);
    text_append(t, "stroke-width:");
    text_append_number(t, max(width, pow(10.0, -decimals)), decimals);
    return strings_add(&ex->styles, t);
}

struct SvgOpacityStep
{
    f64 threshold;
    f64 value;
};

struct SvgOpacity
{
    f64 offset;
    f64 slope;

    b32 is_soft;
    f64 hardness;

    SvgOpacityStep steps[SVG_OPACITY_STEPS];
    int num_steps;
};

static f64
soft_brush_edge(SvgOpacity* o, f64 threshold, f64 opacity_at_center)
{
    return 1 - pow(threshold/opacity_at_center, o->hardness);
}

static SvgOpacity
stroke_opacity(SvgExporter* ex, SvgStroke* stroke, f64 min_r, f64 max_r)
{
    SvgOpacity o = {};
    Stroke* s = stroke->source;

    f64 full_radius = (f64)s->brush.radius / ex->scale;
    o.offset = 1;
    if ( !stroke->is_eraser && (s->flags & StrokeFlag_PRESSURE_TO_OPACITY) && full_radius > 0 ) {
        o.offset = s->brush.pressure_opacity_min;
        o.slope = (1 - o.offset) / full_radius;
    }
    o.is_soft = !stroke->is_eraser && (s->flags & StrokeFlag_DISTANCE_TO_OPACITY);
    o.hardness = max((f64)s->brush.hardness, 0.01);

    f64 lowest = o.offset + o.slope*min_r;
    f64 highest = o.offset + o.slope*max_r;

    if ( o.is_soft && highest > 0 ) {
        f64 size = highest / SVG_OPACITY_STEPS;
        f64 prev_edge = 0;
        for ( int i = 0; i < SVG_OPACITY_STEPS; ++i ) {
            SvgOpacityStep step = { size*(i + 0.5), size*(i + 1) };
            f64 edge = max_r * soft_brush_edge(&o, step.threshold, highest);
            if ( o.num_steps > 0 && prev_edge - edge < 0.7*stroke->tolerance ) {
                o.steps[o.num_steps-1].value = step.value;
            }
            else {
                o.steps[o.num_steps++] = step;
                prev_edge = edge;
            }
        }
    }
    else {
        f64 range = max(highest - lowest, 0.0);
        o.num_steps = (int)min(max(ceil(range*SVG_OPACITY_STEPS - 0.1), 1.0), (f64)SVG_OPACITY_STEPS);
        for ( int i = 0; i < o.num_steps; ++i ) {
            f64 size = range / o.num_steps;
            SvgOpacityStep step = { lowest + size*i, lowest + size*(i + 0.5) };
            o.steps[i] = step;
        }
    }
    return o;
}

static void
path_opacity_step(SvgPath* path, DArray<SvgPoint>* samples, SvgOpacity* o, int step_i, f64 tolerance)
{
    f64 threshold = o->steps[step_i].threshold;
    DArray<SvgPoint> run = {};
    b32 flat_start = false;

    for ( i64 i = 0; i <= samples->count; ++i ) {
        b32 is_inside = false;
        b32 flat_end = false;

        if ( i < samples->count ) {
            SvgPoint p = samples->data[i];
            f64 opacity = o->offset + o->slope*p.r;

            if ( o->num_steps == 1 ) {
                is_inside = true;
            }
            else if ( o->is_soft ) {
                is_inside = opacity > threshold;
                if ( is_inside ) {
                    p.r *= soft_brush_edge(o, threshold, opacity);
                }
            }
            else if ( step_i == 0 ) {
                is_inside = true;
            }
            else {
                is_inside = opacity >= threshold;

                if ( i > 0 ) {
                    SvgPoint prev = samples->data[i-1];
                    f64 prev_opacity = o->offset + o->slope*prev.r;
                    b32 was_inside = prev_opacity >= threshold;
                    if ( was_inside != is_inside ) {
                        push(&run, point_lerp(prev, p, (threshold - prev_opacity)/(opacity - prev_opacity)));
                        flat_start = flat_start || is_inside;
                        flat_end = !is_inside;
                    }
                }
            }
            if ( is_inside ) {
                push(&run, p);
            }
        }

        if ( !is_inside && run.count > 0 ) {
            path_outline(path, run.data, (i32)run.count, flat_start, flat_end, tolerance);
            reset(&run);
            flat_start = false;
        }
    }
    release(&run);
}

static SvgItem
make_item(SvgExporter* ex, SvgStroke* stroke)
{
    SvgItem item = {};
    item.bounds = stroke->bounds;
    item.erasers_after = stroke->erasers_after;
    item.erasers_before = stroke->erasers_before;
    item.mask = -1;

    Stroke* s = stroke->source;
    f64 tolerance = stroke->tolerance;
    int decimals = decimals_for_tolerance(tolerance);

    DArray<SvgPoint> points = {};
    stroke_points(ex, s, &points);

    f64 min_r = points.data[0].r;
    f64 max_r = points.data[0].r;
    for ( i64 i = 0; i < points.count; ++i ) {
        min_r = min(min_r, points.data[i].r);
        max_r = max(max_r, points.data[i].r);
    }

    b32 is_line = points.count > 1 && max_r - min_r <= tolerance;
    if ( is_line ) {
        min_r = max_r = (min_r + max_r)/2;
        for ( i64 i = 0; i < points.count; ++i ) {
            points.data[i].r = max_r;
        }
    }

    v3f color = {};
    f64 alpha = 1;
    if ( !stroke->is_eraser ) {
        alpha = s->brush.color.a;
        for ( int i = 0; i < 3; ++i ) {
            color.d[i] = (f32)(s->brush.color.d[i] / alpha);
        }
    }

    SvgOpacity opacity = stroke_opacity(ex, stroke, min_r, max_r);

    f64 step_opacity[SVG_OPACITY_STEPS] = {};
    f64 below = 0;
    for ( int i = 0; i < opacity.num_steps; ++i ) {
        f64 total = min(alpha*opacity.steps[i].value, 1.0);
        step_opacity[i] = below < 1 ? (total - below) / (1 - below) : 0;
        below = total;
    }
    item.is_solid = opacity.num_steps == 1 && step_opacity[0] >= 0.9995;

    DArray<SvgCurve> curves = {};
    fit_curves(points.data, (i32)points.count, tolerance, &curves);

    if ( is_line ) {
        SvgPath path = path_begin(&item.path, decimals);
        path_move(&path, points.data[0].x, points.data[0].y);
        path_curves(&path, &curves);

        for ( int i = 0; i < opacity.num_steps; ++i ) {
            f64 r = max_r;
            if ( opacity.is_soft && opacity.num_steps > 1 ) {
                r *= soft_brush_edge(&opacity, opacity.steps[i].threshold, opacity.offset + opacity.slope*max_r);
            }
            SvgShape shape = {};
            shape.paint = add_paint(ex, color, step_opacity[i], true);
            shape.width = add_width(ex, 2*r, decimals);
            push(&item.shapes, shape);
        }
    }
    else {
        DArray<SvgPoint> samples = {};
        sample_curves(points.data[0], &curves, opacity.num_steps > 1, tolerance, &samples);

        for ( int i = 0; i < opacity.num_steps; ++i ) {
            SvgShape shape = {};
            SvgPath path = path_begin(opacity.num_steps == 1 ? &item.path : &shape.path, decimals);
            path_opacity_step(&path, &samples, &opacity, i, i == 0 ? tolerance : 2*tolerance);

            if ( path.text->count > 0 ) {
                shape.paint = add_paint(ex, color, step_opacity[i], false);
                shape.width = -1;
                push(&item.shapes, shape);
            }
        }
        release(&samples);
    }

    release(&curves);
    release(&points);
    return item;
}

static void
free_item(SvgItem* item)
{
    for ( i64 i = 0; i < item->shapes.count; ++i ) {
        release(&item->shapes.data[i].path);
    }
    release(&item->shapes);
    release(&item->path);
}

static i32
list_add(SvgExporter* ex, DArray<i32>* list)
{
    SvgText* t = &ex->scratch;
    reset(t);
    for ( i64 i = 0; i < list->count; ++i ) {
        text_format(t, " %d", list->data[i]);
    }
    return strings_add(&ex->lists, t);
}

static void
list_get(SvgExporter* ex, i32 id, DArray<i32>* out)
{
    reset(out);
    const char* c = strings_get(&ex->lists, id);
    while ( *c ) {
        char* next = NULL;
        push(out, (i32)strtol(c, &next, 10));
        c = next;
    }
}

static int
compare_i32(const void* a, const void* b)
{
    i32 x = *(const i32*)a;
    i32 y = *(const i32*)b;
    return (x > y) - (x < y);
}

static void
list_sort(DArray<i32>* list)
{
    if ( list->count > 1 ) {
        qsort(list->data, (size_t)list->count, sizeof(i32), compare_i32);
    }
}

static b32
list_contains(DArray<i32>* list, i32 value)
{
    return list->count > 0
           && bsearch(&value, list->data, (size_t)list->count, sizeof(i32), compare_i32) != NULL;
}

static b32
lists_share_something(DArray<i32>* a, DArray<i32>* b)
{
    if ( a->count > b->count ) {
        swap(a, b);
    }
    for ( i64 i = 0; i < a->count; ++i ) {
        if ( list_contains(b, a->data[i]) ) {
            return true;
        }
    }
    return false;
}

static void
list_merge(DArray<i32>* list, DArray<i32>* other)
{
    DArray<i32> added = {};
    for ( i64 i = 0; i < other->count; ++i ) {
        if ( !list_contains(list, other->data[i]) ) {
            push(&added, other->data[i]);
        }
    }
    for ( i64 i = 0; i < added.count; ++i ) {
        push(list, added.data[i]);
    }
    if ( added.count > 0 ) {
        list_sort(list);
    }
    release(&added);
}

static void
find_erasers(SvgExporter* ex, i64 first, i64 last)
{
    SvgIndex index;
    index_init(&index, last - first);
    for ( i64 i = first; i < last; ++i ) {
        if ( ex->strokes.data[i].is_eraser ) {
            index_add(&index, (i32)(i - first), ex->strokes.data[i].bounds);
        }
    }

    DArray<i32> found = {};
    DArray<i32> before = {};
    DArray<i32> after = {};
    for ( i64 i = first; i < last; ++i ) {
        SvgStroke* s = &ex->strokes.data[i];
        if ( s->is_eraser ) {
            continue;
        }
        reset(&before);
        reset(&after);
        index_query(&index, bounds_grow(s->bounds, 2*s->tolerance), &found);
        for ( i64 f = 0; f < found.count; ++f ) {
            i64 eraser_i = first + found.data[f];
            if ( strokes_touch(ex, &ex->strokes.data[eraser_i], s) ) {
                push(eraser_i < i ? &before : &after, (i32)eraser_i);
            }
        }
        list_sort(&before);
        list_sort(&after);
        s->erasers_before = list_add(ex, &before);
        s->erasers_after = list_add(ex, &after);
    }
    release(&found);
    release(&before);
    release(&after);
    index_free(&index);
}

static void
merge_items(SvgExporter* ex, SvgLayer* layer)
{
    i64 first = layer->first_stroke;
    i64 last = layer->last_stroke;

    SvgIndex index;
    index_init(&index, last - first);

    SvgStrings keys = {};
    DArray<i32> item_for_key = {};
    DArray<i32> item_for_stroke = {};
    DArray<SvgItem> merged = {};
    DArray<i32> found = {};
    DArray<i32> before = {};
    DArray<i32> after = {};
    DArray<i32> other = {};
    SvgText key = {};
    i64 item_i = 0;

    for ( i64 i = first; i < last; ++i ) {
        SvgStroke* s = &ex->strokes.data[i];
        push(&item_for_stroke, -1);
        if ( s->is_eraser ) {
            continue;
        }
        SvgItem item = layer->items.data[item_i++];

        i32 lowest = 0;
        index_query(&index, bounds_grow(s->bounds, 2*s->tolerance), &found);
        for ( i64 f = 0; f < found.count; ++f ) {
            i32 below = item_for_stroke.data[found.data[f]];
            if ( below >= lowest && strokes_touch(ex, &ex->strokes.data[first + found.data[f]], s) ) {
                lowest = below+1;
            }
        }

        b32 can_merge = item.path.count > 0;
        i32 target = -1;
        i32 key_id = -1;
        if ( can_merge ) {
            reset(&key);
            for ( i64 k = 0; k < item.shapes.count; ++k ) {
                text_format(&key, " %d %d", item.shapes.data[k].paint, item.shapes.data[k].width);
            }
            key_id = strings_add(&keys, &key);
            if ( key_id == item_for_key.count ) {
                push(&item_for_key, -1);
            }
            target = item_for_key.data[key_id];
            if ( target < lowest - (item.is_solid ? 1 : 0) ) {
                target = -1;
            }
        }
        if ( target != -1 ) {
            SvgItem* m = &merged.data[target];
            if ( m->erasers_after != item.erasers_after || m->erasers_before != item.erasers_before ) {
                list_get(ex, m->erasers_before, &before);
                list_get(ex, item.erasers_before, &other);
                list_merge(&before, &other);
                list_get(ex, m->erasers_after, &after);
                list_get(ex, item.erasers_after, &other);
                list_merge(&after, &other);
                if ( lists_share_something(&before, &after) ) {
                    target = -1;
                }
                else {
                    m->erasers_before = list_add(ex, &before);
                    m->erasers_after = list_add(ex, &after);
                }
            }
        }

        if ( target == -1 ) {
            target = (i32)merged.count;
            push(&merged, item);
            if ( can_merge ) {
                item_for_key.data[key_id] = target;
            }
        }
        else {
            SvgItem* m = &merged.data[target];
            text_append(&m->path, &item.path);
            m->bounds = bounds_union(m->bounds, item.bounds);
            free_item(&item);
        }
        item_for_stroke.data[i - first] = target;
        index_add(&index, (i32)(i - first), s->bounds);
    }

    release(&layer->items);
    layer->items = merged;

    index_free(&index);
    strings_free(&keys);
    release(&key);
    release(&found);
    release(&before);
    release(&after);
    release(&other);
    release(&item_for_key);
    release(&item_for_stroke);
}

static void
assign_masks(SvgExporter* ex, DArray<SvgItem>* items)
{
    DArray<i32> before = {};
    DArray<i32> after = {};
    DArray<i32> group_before = {};
    DArray<i32> group_after = {};

    i64 start = 0;
    while ( start < items->count ) {
        list_get(ex, items->data[start].erasers_after, &group_after);
        if ( group_after.count == 0 ) {
            ++start;
            continue;
        }
        list_get(ex, items->data[start].erasers_before, &group_before);

        i64 end = start+1;
        for ( i64 i = start+1; i < items->count; ++i ) {
            list_get(ex, items->data[i].erasers_before, &before);
            list_get(ex, items->data[i].erasers_after, &after);
            list_merge(&group_before, &before);
            if ( lists_share_something(&group_after, &group_before) || lists_share_something(&after, &group_before) ) {
                break;
            }
            if ( after.count > 0 ) {
                list_merge(&group_after, &after);
                end = i+1;
            }
        }

        SvgMask mask = {};
        mask.erasers = list_add(ex, &group_after);
        mask.bounds = bounds_empty();
        for ( i64 i = start; i < end; ++i ) {
            items->data[i].mask = (i32)ex->masks.count;
            mask.bounds = bounds_union(mask.bounds, items->data[i].bounds);
        }
        push(&ex->masks, mask);
        start = end;
    }
    release(&before);
    release(&after);
    release(&group_before);
    release(&group_after);
}

struct SvgClassUse
{
    i32 style;
    i64 num_uses;
};

static int
compare_class_uses(const void* a, const void* b)
{
    const SvgClassUse* x = (const SvgClassUse*)a;
    const SvgClassUse* y = (const SvgClassUse*)b;
    if ( x->num_uses != y->num_uses ) {
        return x->num_uses > y->num_uses ? -1 : 1;
    }
    return x->style - y->style;
}

static void
write_class_name(SvgText* out, i64 class_i)
{
    char name[16];
    int i = sizeof(name);
    do {
        name[--i] = (char)('a' + class_i % 26);
        class_i = class_i/26 - 1;
    } while ( class_i >= 0 && i > 0 );
    text_append(out, name + i, (i64)sizeof(name) - i);
}

static void
count_style_uses(SvgExporter* ex, SvgItem* item)
{
    for ( i64 i = 0; i < item->shapes.count; ++i ) {
        i32 ids[] = { item->shapes.data[i].paint, item->shapes.data[i].width };
        for ( size_t k = 0; k < array_count(ids); ++k ) {
            if ( ids[k] != -1 ) {
                ex->styles.entries.data[ids[k]].num_uses++;
            }
        }
    }
}

static void
write_classes(SvgExporter* ex, SvgText* out)
{
    DArray<SvgClassUse> uses = {};
    for ( i64 i = 0; i < ex->styles.entries.count; ++i ) {
        push(&ex->class_for_style, (i64)-1);
        SvgClassUse use = { (i32)i, ex->styles.entries.data[i].num_uses };
        if ( use.num_uses > 1 ) {
            push(&uses, use);
        }
    }
    if ( uses.count > 0 ) {
        qsort(uses.data, (size_t)uses.count, sizeof(SvgClassUse), compare_class_uses);

        text_append(out, "<style>\n");
        for ( i64 i = 0; i < uses.count; ++i ) {
            ex->class_for_style.data[uses.data[i].style] = i;
            text_append(out, ".");
            write_class_name(out, i);
            text_append(out, "{");
            text_append(out, strings_get(&ex->styles, uses.data[i].style));
            text_append(out, "}\n");
        }
        text_append(out, "</style>\n");
    }
    release(&uses);
}

static void
write_style(SvgExporter* ex, SvgText* out, SvgShape* shape)
{
    i32 ids[] = { shape->paint, shape->width };
    int num_classes = 0;
    for ( size_t k = 0; k < array_count(ids); ++k ) {
        if ( ids[k] != -1 && ex->class_for_style.data[ids[k]] != -1 ) {
            text_append(out, num_classes++ == 0 ? " class=\"" : " ");
            write_class_name(out, ex->class_for_style.data[ids[k]]);
        }
    }
    if ( num_classes > 0 ) {
        text_append(out, "\"");
    }
    for ( size_t k = 0; k < array_count(ids); ++k ) {
        if ( ids[k] != -1 && ex->class_for_style.data[ids[k]] == -1 ) {
            text_append(out, " ");
            for ( const char* c = strings_get(&ex->styles, ids[k]); *c; ++c ) {
                if ( *c == ':' ) {
                    text_append(out, "=\"");
                }
                else if ( *c == ';' ) {
                    text_append(out, "\" ");
                }
                else {
                    text_append(out, c, 1);
                }
            }
            text_append(out, "\"");
        }
    }
}

static void
write_path(SvgExporter* ex, SvgText* out, SvgShape* shape, SvgText* path)
{
    text_append(out, "<path");
    write_style(ex, out, shape);
    text_append(out, " d=\"");
    text_append(out, path);
    text_append(out, "\"/>");
}

static void
write_escaped(SvgText* out, const char* str)
{
    for ( const u8* c = (const u8*)str; *c; ) {
        int len = 1;
        if ( *c >= 0xF0 ) { len = 4; }
        else if ( *c >= 0xE0 ) { len = 3; }
        else if ( *c >= 0xC0 ) { len = 2; }

        b32 is_valid = *c >= 0x20 && !(*c >= 0x80 && *c < 0xC0) && *c < 0xF8;
        for ( int i = 1; i < len && is_valid; ++i ) {
            is_valid = (c[i] & 0xC0) == 0x80;
        }
        if ( !is_valid ) {
            text_append(out, "?");
            ++c;
            continue;
        }
        switch ( *c ) {
            case '&': { text_append(out, "&amp;"); } break;
            case '<': { text_append(out, "&lt;"); } break;
            case '>': { text_append(out, "&gt;"); } break;
            case '"': { text_append(out, "&quot;"); } break;
            default: { text_append(out, (const char*)c, len); } break;
        }
        c += len;
    }
}

static void
write_region(SvgText* out, SvgBounds b)
{
    text_format(out, " x=\"%.0f\" y=\"%.0f\" width=\"%.0f\" height=\"%.0f\"",
                floor(b.left), floor(b.top), ceil(b.right) - floor(b.left), ceil(b.bottom) - floor(b.top));
}

static void
write_masks(SvgExporter* ex, SvgText* defs, DArray<SvgItem>* eraser_items, DArray<i32>* eraser_uses)
{
    for ( i64 i = 0; i < eraser_items->count; ++i ) {
        SvgItem* item = &eraser_items->data[i];
        if ( eraser_uses->data[i] > 1 ) {
            text_format(defs, "<g id=\"e%d\">", (int)i);
            write_path(ex, defs, &item->shapes.data[0], &item->path);
            text_append(defs, "</g>\n");
        }
    }

    DArray<i32> erasers = {};
    for ( i64 i = 0; i < ex->masks.count; ++i ) {
        SvgBounds b = bounds_grow(ex->masks.data[i].bounds, 1);
        text_format(defs, "<mask id=\"m%d\" maskUnits=\"userSpaceOnUse\"", (int)i);
        write_region(defs, b);
        text_append(defs, "><rect");
        write_region(defs, b);
        text_append(defs, " fill=\"#fff\"/>");

        list_get(ex, ex->masks.data[i].erasers, &erasers);
        for ( i64 e = 0; e < erasers.count; ++e ) {
            i32 eraser_i = erasers.data[e];
            if ( eraser_uses->data[eraser_i] > 1 ) {
                text_format(defs, "<use xlink:href=\"#e%d\"/>", eraser_i);
            }
            else {
                SvgItem* item = &eraser_items->data[eraser_i];
                write_path(ex, defs, &item->shapes.data[0], &item->path);
            }
        }
        text_append(defs, "</mask>\n");
    }
    release(&erasers);
}

static void
write_blur(SvgText* defs, SvgLayer* layer, int layer_i)
{
    text_format(defs, "<filter id=\"b%d\" filterUnits=\"userSpaceOnUse\" color-interpolation-filters=\"sRGB\"", layer_i);
    write_region(defs, layer->bounds);
    text_append(defs, ">");
    for ( int pass = 0; pass < 2; ++pass ) {
        text_append(defs, "<feComponentTransfer>");
        for ( const char* channel = pass == 0 ? "RGBA" : "RGB"; *channel; ++channel ) {
            text_format(defs, "<feFunc%c type=\"gamma\" exponent=\"%s\"/>", *channel, pass == 0 ? "2" : ".5");
        }
        if ( pass == 1 ) {
            text_append(defs, "<feFuncA type=\"table\" tableValues=\"");
            for ( int i = 0; i <= 25; ++i ) {
                text_append(defs, i == 0 ? "" : " ");
                text_append_number(defs, sqrt(i/25.0), 3);
            }
            text_append(defs, "\"/>");
        }
        text_append(defs, "</feComponentTransfer>");

        for ( int b = 0; b < layer->num_blurs && pass == 0; ++b ) {
            text_append(defs, "<feGaussianBlur stdDeviation=\"");
            text_append_number(defs, layer->blurs[b], 2);
            text_append(defs, "\"/>");
        }
    }
    text_append(defs, "</filter>\n");
}

static void
write_item(SvgExporter* ex, SvgText* out, SvgText* defs, SvgItem* item)
{
    b32 shares_path = item->shapes.count > 1 && item->path.count > 0;
    i32 shared_i = 0;
    if ( shares_path ) {
        shared_i = ex->num_shared_paths++;
        text_format(defs, "<path id=\"p%d\" d=\"", shared_i);
        text_append(defs, &item->path);
        text_append(defs, "\"/>\n");
    }
    for ( i64 i = 0; i < item->shapes.count; ++i ) {
        SvgShape* shape = &item->shapes.data[i];
        if ( shares_path ) {
            text_format(out, "<use xlink:href=\"#p%d\"", shared_i);
            write_style(ex, out, shape);
            text_append(out, "/>");
        }
        else {
            write_path(ex, out, shape, shape->path.count > 0 ? &shape->path : &item->path);
        }
        ex->num_elements++;
    }
    text_append(out, "\n");
}

static SvgPoint
canvas_to_svg(SvgExporter* ex, v2l p)
{
    f64 dx = (f64)(p.x - ex->origin.x) / ex->scale;
    f64 dy = (f64)(p.y - ex->origin.y) / ex->scale;
    return { dx*ex->cos_angle + dy*ex->sin_angle, dy*ex->cos_angle - dx*ex->sin_angle };
}

static SvgBounds
text_svg_bounds(SvgExporter* ex, TextBlock* text)
{
    SvgBounds bounds = bounds_empty();
    SvgPoint position = canvas_to_svg(ex, text->position);
    const f64 angle = (f64)text->angle - atan2(ex->sin_angle, ex->cos_angle);
    const f64 c = cos(angle);
    const f64 s = sin(angle);

    auto add_box = [&](f64 left, f64 top, f64 right, f64 bottom) {
        SvgPoint corners[4];
        for ( int i = 0; i < 4; ++i ) {
            f64 x = ((i & 1) ? right : left) / ex->scale;
            f64 y = ((i & 2) ? bottom : top) / ex->scale;
            corners[i] = { position.x + x*c - y*s, position.y + x*s + y*c };
        }
        bounds = bounds_union(bounds, bounds_for_points(corners, 4));
    };

    TextLayout layout = {};
    text_layout(text, &layout);
    const f64 unit = layout.font->unit * text->style.size;
    for ( i64 li = 0; li < layout.lines.count; ++li ) {
        TextLine* line = &layout.lines.data[li];
        if ( line->first == line->end ) {
            continue;
        }
        add_box(line->x, line->baseline - layout.ascent, line->x + line->width, line->baseline + layout.descent);
        for ( i32 i = line->first; i < line->end; ++i ) {
            int x0, y0, x1, y1;
            int glyph = stbtt_FindGlyphIndex(&layout.font->info, (int)text->chars[i]);
            if ( stbtt_GetGlyphBox(&layout.font->info, glyph, &x0, &y0, &x1, &y1) ) {
                f64 x = layout.char_x.data[i];
                add_box(x + x0*unit, line->baseline - y1*unit, x + x1*unit, line->baseline - y0*unit);
            }
        }
    }
    text_layout_free(&layout);
    return bounds;
}

static void
write_font_family(SvgText* out, const char* font)
{
    text_append(out, " font-family=\"");
    if ( strcmp(font, TEXT_BUNDLED_FONT) == 0 ) {
        text_append(out, "Carlito, Calibri, sans-serif");
    }
    else {
        char quoted[2*TEXT_MAX_FONT_NAME + 1] = {};
        int n = 0;
        for ( const char* c = font; *c; ++c ) {
            if ( *c == '\'' || *c == '\\' ) {
                quoted[n++] = '\\';
            }
            quoted[n++] = *c;
        }
        text_append(out, "'");
        write_escaped(out, quoted);
        text_append(out, "', sans-serif");
    }
    text_append(out, "\"");
}

static void
write_text_outlines(SvgExporter* ex, SvgText* out, TextBlock* text, TextLayout* layout, int decimals)
{
    const f64 unit = layout->font->unit * text->style.size / ex->scale;

    text_append(out, " d=\"");
    for ( i64 li = 0; li < layout->lines.count; ++li ) {
        TextLine* line = &layout->lines.data[li];
        for ( i32 i = line->first; i < line->end; ++i ) {
            const f64 left = layout->char_x.data[i] / ex->scale;
            const f64 baseline = line->baseline / ex->scale;
            auto add_point = [&](const char* command, int x, int y) {
                text_append(out, command);
                text_append_number(out, left + x*unit, decimals);
                text_append(out, " ");
                text_append_number(out, baseline - y*unit, decimals);
            };

            stbtt_vertex* vertices = NULL;
            int glyph = stbtt_FindGlyphIndex(&layout->font->info, (int)text->chars[i]);
            int num_vertices = stbtt_GetGlyphShape(&layout->font->info, glyph, &vertices);
            for ( int k = 0; k < num_vertices; ++k ) {
                stbtt_vertex* v = &vertices[k];
                switch ( v->type ) {
                    case STBTT_vmove: {
                        add_point(k > 0 ? "ZM" : "M", v->x, v->y);
                    } break;
                    case STBTT_vline: {
                        add_point("L", v->x, v->y);
                    } break;
                    case STBTT_vcurve: {
                        add_point("Q", v->cx, v->cy);
                        add_point(" ", v->x, v->y);
                    } break;
                    case STBTT_vcubic: {
                        add_point("C", v->cx, v->cy);
                        add_point(" ", v->cx1, v->cy1);
                        add_point(" ", v->x, v->y);
                    } break;
                }
            }
            if ( num_vertices > 0 ) {
                text_append(out, "Z");
            }
            if ( vertices ) {
                stbtt_FreeShape(&layout->font->info, vertices);
            }
        }
    }
    text_append(out, "\"/>\n");
}

static void
write_text(SvgExporter* ex, SvgText* out, TextBlock* text, b32 as_outlines)
{
    TextStyle* style = &text->style;
    TextLayout layout = {};
    text_layout(text, &layout);

    const f64 size = style->size / ex->scale;
    const int decimals = decimals_for_tolerance(size/2000);
    SvgPoint position = canvas_to_svg(ex, text->position);
    f64 angle = ((f64)text->angle - atan2(ex->sin_angle, ex->cos_angle)) * 180/3.14159265358979323846;
    angle -= 360*round(angle/360);

    text_append(out, as_outlines ? "<path" : "<text");
    text_append(out, " transform=\"translate(");
    text_append_number(out, position.x, decimals);
    text_append(out, " ");
    text_append_number(out, position.y, decimals);
    text_append(out, ")");
    if ( fabs(angle) > 0.0005 ) {
        text_append(out, " rotate(");
        text_append_number(out, angle, 4);
        text_append(out, ")");
    }
    text_format(out, "\" fill=\"#%02x%02x%02x\"", (int)(style->color.r*255 + 0.5f),
                (int)(style->color.g*255 + 0.5f), (int)(style->color.b*255 + 0.5f));
    if ( style->color.a < 0.9995f ) {
        text_append(out, " fill-opacity=\"");
        text_append_number(out, style->color.a, 3);
        text_append(out, "\"");
    }

    if ( as_outlines ) {
        write_text_outlines(ex, out, text, &layout, decimals);
    }
    else {
        const char* anchors[TextAlign_COUNT] = { "start", "middle", "end" };
        write_font_family(out, style->font);
        text_append(out, " font-size=\"");
        text_append_number(out, size, decimals);
        text_append(out, "\"");
        if ( style->flags & TextFlags_BOLD ) {
            text_append(out, " font-weight=\"bold\"");
        }
        if ( style->flags & TextFlags_ITALIC ) {
            text_append(out, " font-style=\"italic\"");
        }
        if ( style->align != TextAlign_LEFT ) {
            text_format(out, " text-anchor=\"%s\"", anchors[style->align]);
        }
        text_append(out, " xml:space=\"preserve\" style=\"line-height:");
        text_append_number(out, layout.line_height/style->size, 4);
        text_append(out, ";font-variant-ligatures:none\">");

        for ( i64 li = 0; li < layout.lines.count; ++li ) {
            TextLine* line = &layout.lines.data[li];
            text_append(out, "<tspan sodipodi:role=\"line\" x=\"");
            text_append_number(out, text->width*style->align/2/ex->scale, decimals);
            text_append(out, "\" y=\"");
            text_append_number(out, line->baseline/ex->scale, decimals);
            text_append(out, "\">");
            char* str = text_to_utf8(text->chars + line->first, line->end - line->first);
            if ( str ) {
                write_escaped(out, str);
                mlt_free(str, "Text");
            }
            text_append(out, "</tspan>");
        }
        text_append(out, "</text>\n");
    }
    text_layout_free(&layout);
    ex->num_elements++;
    ex->num_texts++;
}

static void
write_layer(SvgExporter* ex, SvgText* out, SvgText* defs, int layer_i, b32 text_as_outlines)
{
    SvgLayer* layer = &ex->layers.data[layer_i];

    text_format(out, "<g id=\"layer%d\" inkscape:groupmode=\"layer\" inkscape:label=\"", layer_i+1);
    write_escaped(out, layer->source->name);
    text_append(out, "\"");
    if ( layer->source->alpha < 0.9995f ) {
        text_append(out, " opacity=\"");
        text_append_number(out, layer->source->alpha, 3);
        text_append(out, "\"");
    }
    if ( layer->num_blurs > 0 ) {
        write_blur(defs, layer, layer_i);
        text_format(out, " filter=\"url(#b%d)\"", layer_i);
    }
    text_append(out, ">\n");

    if ( layer->source->text ) {
        write_text(ex, out, layer->source->text, text_as_outlines);
    }

    i32 mask = -1;
    for ( i64 i = 0; i < layer->items.count; ++i ) {
        SvgItem* item = &layer->items.data[i];
        if ( item->mask != mask ) {
            if ( mask != -1 ) {
                text_append(out, "</g>\n");
            }
            if ( item->mask != -1 ) {
                text_format(out, "<g mask=\"url(#m%d)\">\n", item->mask);
            }
            mask = item->mask;
        }
        write_item(ex, out, defs, item);
    }
    if ( mask != -1 ) {
        text_append(out, "</g>\n");
    }
    text_append(out, "</g>\n");
}

static SvgBounds
gather_strokes(SvgExporter* ex, Layer* root_layer, i64* out_num_strokes)
{
    SvgBounds image_bounds = bounds_empty();
    DArray<SvgPoint> points = {};
    DArray<i32> kept = {};

    for ( Layer* l = root_layer; l != NULL; l = l->next ) {
        if ( !(l->flags & LayerFlags_VISIBLE) || (l->strokes.count == 0 && !l->text) || l->alpha <= 0 ) {
            continue;
        }
        SvgLayer layer = {};
        layer.source = l;
        layer.bounds = bounds_empty();
        layer.first_stroke = ex->strokes.count;

        if ( l->text && l->text->style.color.a > 0 && !text_is_blank(l->text) ) {
            if ( !ex->has_origin ) {
                ex->origin = l->text->position;
                ex->has_origin = true;
            }
            layer.bounds = text_svg_bounds(ex, l->text);
        }

        StrokeIterator iter = {};
        for ( Stroke* s = stroke_iter_init(&l->strokes, &iter); s != NULL; s = stroke_iter_next(&iter) ) {
            SvgStroke stroke = {};
            stroke.source = s;
            stroke.is_eraser = (s->flags & StrokeFlag_ERASER) != 0;
            if ( s->num_points <= 0 || (!stroke.is_eraser && s->brush.color.a <= 0) ) {
                continue;
            }
            if ( !ex->has_origin ) {
                ex->origin = s->points[0];
                ex->has_origin = true;
            }
            stroke_points(ex, s, &points);
            stroke.bounds = bounds_for_points(points.data, points.count);
            stroke.tolerance = stroke_export_tolerance(ex, s);

            reset(&kept);
            simplify_indices(points.data, (i32)points.count, stroke.tolerance, &kept);
            stroke.first_point = ex->points.count;
            stroke.num_points = (i32)kept.count;
            for ( i64 i = 0; i < kept.count; ++i ) {
                push(&ex->points, points.data[kept.data[i]]);
            }
            push(&ex->strokes, stroke);

            if ( !stroke.is_eraser ) {
                layer.bounds = bounds_union(layer.bounds, stroke.bounds);
                ++*out_num_strokes;
            }
        }
        layer.last_stroke = ex->strokes.count;

        if ( !bounds_is_empty(layer.bounds) ) {
            for ( LayerEffect* e = l->effects; e != NULL; e = e->next ) {
                if ( e->enabled && e->type == LayerEffectType_BLUR && layer.num_blurs < (int)array_count(layer.blurs) ) {
                    f64 deviation = (f64)e->blur.kernel_size * e->blur.original_scale / ex->scale;
                    if ( deviation > 0.5 ) {
                        layer.blurs[layer.num_blurs++] = deviation;
                        layer.bounds = bounds_grow(layer.bounds, 3*deviation);
                    }
                }
            }
            image_bounds = bounds_union(image_bounds, layer.bounds);
            push(&ex->layers, layer);
        }
    }
    release(&points);
    release(&kept);
    return image_bounds;
}

b32
svg_build(Milton* milton, SvgExportOptions options, DArray<char>* out, SvgExportStats* out_stats)
{
    SvgExporter exporter = {};
    SvgExporter* ex = &exporter;
    ex->scale = (f64)milton->view->scale;
    ex->cos_angle = cos((f64)milton->view->angle);
    ex->sin_angle = sin((f64)milton->view->angle);

    i64 num_strokes = 0;
    SvgBounds image_bounds = gather_strokes(ex, milton->canvas->root_layer, &num_strokes);
    b32 ok = !bounds_is_empty(image_bounds);

    if ( ok ) {
        f64 left = floor(image_bounds.left);
        f64 top = floor(image_bounds.top);
        f64 width = max(ceil(image_bounds.right) - left, 1.0);
        f64 height = max(ceil(image_bounds.bottom) - top, 1.0);

        ex->origin.x += llround((left*ex->cos_angle - top*ex->sin_angle) * ex->scale);
        ex->origin.y += llround((top*ex->cos_angle + left*ex->sin_angle) * ex->scale);

        for ( i64 i = 0; i < ex->points.count; ++i ) {
            ex->points.data[i].x -= left;
            ex->points.data[i].y -= top;
        }
        for ( i64 i = 0; i < ex->strokes.count; ++i ) {
            ex->strokes.data[i].bounds = bounds_move(ex->strokes.data[i].bounds, -left, -top);
        }

        for ( i64 li = 0; li < ex->layers.count; ++li ) {
            SvgLayer* layer = &ex->layers.data[li];
            layer->bounds = bounds_move(layer->bounds, -left, -top);

            find_erasers(ex, layer->first_stroke, layer->last_stroke);
            for ( i64 i = layer->first_stroke; i < layer->last_stroke; ++i ) {
                if ( !ex->strokes.data[i].is_eraser ) {
                    push(&layer->items, make_item(ex, &ex->strokes.data[i]));
                }
            }
            if ( options.order == SvgOrder_ISLANDS ) {
                merge_items(ex, layer);
            }
            assign_masks(ex, &layer->items);
            for ( i64 i = 0; i < layer->items.count; ++i ) {
                count_style_uses(ex, &layer->items.data[i]);
            }
        }

        DArray<i32> mask_erasers = {};
        DArray<i32> eraser_uses = {};
        DArray<SvgItem> eraser_items = {};
        for ( i64 i = 0; i < ex->strokes.count; ++i ) {
            push(&eraser_uses, 0);
            push(&eraser_items, SvgItem{});
        }
        for ( i64 i = 0; i < ex->masks.count; ++i ) {
            list_get(ex, ex->masks.data[i].erasers, &mask_erasers);
            for ( i64 e = 0; e < mask_erasers.count; ++e ) {
                i32 eraser_i = mask_erasers.data[e];
                if ( eraser_uses.data[eraser_i]++ == 0 ) {
                    eraser_items.data[eraser_i] = make_item(ex, &ex->strokes.data[eraser_i]);
                    count_style_uses(ex, &eraser_items.data[eraser_i]);
                }
            }
        }

        SvgText classes = {};
        SvgText defs = {};
        SvgText body = {};

        write_classes(ex, &classes);
        write_masks(ex, &defs, &eraser_items, &eraser_uses);
        for ( i64 li = 0; li < ex->layers.count; ++li ) {
            write_layer(ex, &body, &defs, (int)li, options.text_as_outlines);
        }

        text_append(out, "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\""
                         " xmlns:inkscape=\"http://www.inkscape.org/namespaces/inkscape\"");
        if ( ex->num_texts > 0 && !options.text_as_outlines ) {
            text_append(out, " xmlns:sodipodi=\"http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd\"");
        }
        text_format(out, " width=\"%.0f\" height=\"%.0f\" viewBox=\"0 0 %.0f %.0f\"", width, height, width, height);
        text_append(out, " stroke-linecap=\"round\" stroke-linejoin=\"round\">\n");
        text_append(out, &classes);
        if ( defs.count > 0 ) {
            text_append(out, "<defs>\n");
            text_append(out, &defs);
            text_append(out, "</defs>\n");
        }
        if ( options.background ) {
            v3f c = milton->view->background_color;
            text_format(out, "<rect width=\"%.0f\" height=\"%.0f\" fill=\"#%02x%02x%02x\"/>\n", width, height,
                        (int)(c.r*255 + 0.5f), (int)(c.g*255 + 0.5f), (int)(c.b*255 + 0.5f));
        }
        text_append(out, &body);
        text_append(out, "</svg>\n");

        for ( i64 i = 0; i < eraser_items.count; ++i ) {
            free_item(&eraser_items.data[i]);
        }
        release(&eraser_items);
        release(&eraser_uses);
        release(&mask_erasers);
        release(&classes);
        release(&defs);
        release(&body);
    }

    if ( out_stats ) {
        out_stats->num_strokes = num_strokes;
        out_stats->num_elements = ex->num_elements;
        out_stats->num_texts = ex->num_texts;
    }

    for ( i64 li = 0; li < ex->layers.count; ++li ) {
        DArray<SvgItem>* items = &ex->layers.data[li].items;
        for ( i64 i = 0; i < items->count; ++i ) {
            free_item(&items->data[i]);
        }
        release(items);
    }
    release(&ex->layers);
    release(&ex->masks);
    release(&ex->points);
    release(&ex->strokes);
    release(&ex->scratch);
    release(&ex->class_for_style);
    strings_free(&ex->styles);
    strings_free(&ex->lists);

    return ok;
}

b32
svg_export_to_file(Milton* milton, SvgExportOptions options, PATH_CHAR* fname)
{
    SvgText svg = {};
    SvgExportStats stats = {};

    b32 ok = svg_build(milton, options, &svg, &stats);
    if ( !ok ) {
        platform_dialog("There is nothing to export. Hidden layers are not exported.", "Info");
    }
    else {
        FILE* fd = platform_fopen(fname, TO_PATH_STR("wb"));
        if ( !fd ) {
            platform_dialog("Could not open file", "Error");
            ok = false;
        }
        else {
            ok = fwrite(svg.data, 1, (size_t)svg.count, fd) == (size_t)svg.count;
            ok = fclose(fd) == 0 && ok;
            if ( ok ) {
                char msg[256];
                snprintf(msg, sizeof(msg), "Exported %d strokes as %d shapes, and %d text layers. The file size is %.1f KB.",
                         (int)stats.num_strokes, (int)(stats.num_elements - stats.num_texts),
                         (int)stats.num_texts, svg.count/1024.0);
                platform_dialog(msg, "Success");
            }
            else {
                platform_dialog("The image could not be saved. The file is incomplete.", "Error");
            }
        }
    }
    release(&svg);
    return ok;
}
