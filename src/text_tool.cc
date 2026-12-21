// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#include "text_tool.h"

#include "canvas.h"
#include "gui.h"
#include "localization.h"
#include "milton.h"
#include "platform.h"

#define TEXT_DEFAULT_WIDTH_PX   400
#define TEXT_MIN_DRAG_PX        20
#define TEXT_MIN_SIZE_PX        2
#define TEXT_HANDLE_PX          8
#define TEXT_TAB                "    "
#define TEXT_BLINK_MS           530
#define TEXT_HINT_MS            3000
#define TEXT_DOUBLE_CLICK_MS    400

void
text_tool_init(TextTool* tool)
{
    tool->style = text_default_style();
}

static void
free_typing(DArray<TextTyping>* states)
{
    for ( i64 i = 0; i < states->count; ++i ) {
        if ( states->data[i].chars ) {
            mlt_free(states->data[i].chars, "Text");
        }
    }
    reset(states);
}

void
text_tool_reset(TextTool* tool)
{
    free_typing(&tool->undo);
    free_typing(&tool->redo);
    tool->layer = NULL;
    tool->before = NULL;
    tool->is_typing = false;
    tool->drag = TextDrag_NONE;
}

b32
text_tool_is_typing(Milton* milton)
{
    return milton->text_tool->is_typing;
}

b32
text_tool_needs_ticks(Milton* milton)
{
    return milton->text_tool->is_typing || SDL_GetTicks() < milton->text_tool->hint_until_ms;
}

Layer*
text_tool_selected_layer(Milton* milton)
{
    Layer* layer = milton->canvas->working_layer;
    b32 is_selected = milton->current_mode == MiltonMode::TEXT && layer && layer->text && (layer->flags & LayerFlags_VISIBLE);
    return is_selected ? layer : NULL;
}

static void
sync_chars(TextTool* tool)
{
    tool->block.chars = tool->chars.data;
    tool->block.num_chars = (i32)tool->chars.count;
}

static void
set_chars(TextTool* tool, u32* chars, i32 num_chars)
{
    reserve(&tool->chars, num_chars + 1);
    if ( num_chars > 0 ) {
        memmove(tool->chars.data, chars, (size_t)num_chars*sizeof(u32));
    }
    tool->chars.count = num_chars;
    sync_chars(tool);
}

void
text_tool_begin_change(Milton* milton, Layer* layer)
{
    TextTool* tool = milton->text_tool;
    if ( tool->layer != layer ) {
        text_tool_finish(milton);
        tool->layer = layer;
        tool->before = layer->text;
        tool->block = *layer->text;
        set_chars(tool, layer->text->chars, layer->text->num_chars);
        layer->text = &tool->block;
    }
}

TextStyle
text_tool_get_style(Milton* milton)
{
    Layer* selected = text_tool_selected_layer(milton);
    TextStyle style = milton->text_tool->style;
    if ( selected ) {
        style = selected->text->style;
        style.size /= milton->view->scale;
    }
    return style;
}

void
text_tool_set_style(Milton* milton, TextStyle* style)
{
    TextTool* tool = milton->text_tool;
    TextStyle old = text_tool_get_style(milton);
    if ( Layer* selected = text_tool_selected_layer(milton) ) {
        text_tool_begin_change(milton, selected);
        f64 size = tool->block.style.size;
        tool->block.style = *style;
        tool->block.style.size = style->size == old.size ? size : style->size*milton->view->scale;
        tool->has_changed = true;
    }
    tool->style = *style;
}

static b32
layer_exists(Milton* milton, Layer* layer)
{
    return layer::get_by_id(milton->canvas->root_layer, layer->id) == layer;
}

static void
remove_text(Milton* milton, Layer* layer)
{
    layer->text = NULL;
    if ( layer->next || layer->prev ) {
        milton_unlink_layer(milton, layer);
    }
}

b32
text_tool_restore(Milton* milton, DArray<TextChange>* from, DArray<TextChange>* to)
{
    mlt_assert( from->count > 0 );
    TextChange change = pop(from);
    Layer* layer = change.layer;
    b32 exists = layer_exists(milton, layer);
    if ( exists != change.exists_now ) {
        return false;
    }

    TextChange inverse = {};
    inverse.layer = layer;
    inverse.text = layer->text;
    inverse.should_exist = exists;
    inverse.below_id = exists && layer->prev ? layer->prev->id : -1;

    if ( change.should_exist ) {
        layer->text = change.text;
        if ( !exists ) {
            milton_link_layer(milton, layer, change.below_id);
        }
    }
    else {
        remove_text(milton, layer);
    }
    inverse.exists_now = layer_exists(milton, layer);
    push(to, inverse);
    milton->text_tool->has_changed = true;
    return true;
}

static void
commit_change(Milton* milton)
{
    TextTool* tool = milton->text_tool;
    CanvasState* canvas = milton->canvas;
    Layer* layer = tool->layer;
    TextBlock* before = tool->before;

    TextChange undo = {};
    undo.layer = layer;
    undo.text = before;
    undo.should_exist = before != NULL;
    undo.below_id = layer->prev ? layer->prev->id : -1;

    if ( text_is_blank(&tool->block) ) {
        remove_text(milton, layer);
    }
    else if ( before && text_is_equal(before, &tool->block) ) {
        layer->text = before;
    }
    else {
        layer->text = text_copy(&canvas->arena, &tool->block);
    }

    if ( layer->text != before ) {
        undo.exists_now = layer_exists(milton, layer);
        push(&canvas->text_undo, undo);
        push(&canvas->history, HistoryElement{ HistoryElement_TEXT, layer->id });
        milton_clear_redo(milton);
    }
    text_tool_reset(tool);
    tool->has_changed = true;
}

void
text_tool_finish(Milton* milton)
{
    TextTool* tool = milton->text_tool;
    if ( tool->layer ) {
        b32 should_return = tool->is_typing && milton->canvas->working_layer == tool->layer;
        commit_change(milton);
        Layer* layer = layer::get_by_id(milton->canvas->root_layer, tool->return_layer_id);
        if ( should_return && layer ) {
            milton_set_working_layer(milton, layer);
        }
    }
}

void
text_tool_finish_dragging(Milton* milton)
{
    TextTool* tool = milton->text_tool;
    if ( tool->layer && !tool->is_typing ) {
        b32 is_dragging = tool->drag != TextDrag_NONE;
        text_tool_finish(milton);
        tool->drag = is_dragging ? TextDrag_IGNORE : TextDrag_NONE;
    }
}

static void
start_typing(Milton* milton, Layer* layer)
{
    TextTool* tool = milton->text_tool;
    text_tool_begin_change(milton, layer);
    if ( !tool->is_typing ) {
        tool->is_typing = true;
        tool->joins_last_undo = false;
        tool->return_layer_id = milton->canvas->working_layer->id;
        tool->caret = tool->anchor = tool->block.num_chars;
    }
    milton_set_working_layer(milton, layer);
}

static void
create_text(Milton* milton, v2d position, f64 width)
{
    TextTool* tool = milton->text_tool;
    CanvasView* view = milton->view;
    i32 return_layer_id = milton->canvas->working_layer->id;

    text_tool_finish(milton);
    milton_new_layer(milton);
    Layer* layer = milton->canvas->working_layer;
    snprintf(layer->name, MAX_LAYER_NAME_LEN, "Text %d", layer->id);

    tool->block = {};
    tool->block.position = raster_to_canvas_exact(view, position);
    tool->block.angle = view->angle;
    tool->block.width = width * view->scale;
    tool->block.style = tool->style;
    tool->block.style.size *= view->scale;
    tool->block.style.color.rgb = gui_get_picker_rgb(milton->gui);
    set_chars(tool, NULL, 0);

    tool->layer = layer;
    tool->before = NULL;
    layer->text = &tool->block;
    start_typing(milton, layer);
    tool->return_layer_id = return_layer_id;
}

static void
touch(TextTool* tool)
{
    tool->blink_start_ms = SDL_GetTicks();
    tool->has_changed = true;
}

static void
save_typing(TextTool* tool, DArray<TextTyping>* states)
{
    TextTyping state = {};
    state.num_chars = tool->block.num_chars;
    state.caret = tool->caret;
    state.anchor = tool->anchor;
    if ( state.num_chars > 0 ) {
        state.chars = (u32*)mlt_calloc((size_t)state.num_chars, sizeof(u32), "Text");
        memcpy(state.chars, tool->block.chars, (size_t)state.num_chars*sizeof(u32));
    }
    push(states, state);
}

static void
restore_typing(TextTool* tool, DArray<TextTyping>* from, DArray<TextTyping>* to)
{
    if ( from->count > 0 ) {
        save_typing(tool, to);
        TextTyping state = pop(from);
        set_chars(tool, state.chars, state.num_chars);
        tool->caret = state.caret;
        tool->anchor = state.anchor;
        tool->joins_last_undo = false;
        tool->has_goal_x = false;
        if ( state.chars ) {
            mlt_free(state.chars, "Text");
        }
        touch(tool);
    }
}

void
text_tool_undo_typing(Milton* milton)
{
    restore_typing(milton->text_tool, &milton->text_tool->undo, &milton->text_tool->redo);
}

void
text_tool_redo_typing(Milton* milton)
{
    restore_typing(milton->text_tool, &milton->text_tool->redo, &milton->text_tool->undo);
}

static void
replace_range(TextTool* tool, i32 first, i32 last, const char* str, b32 can_join)
{
    DArray<u32> added = {};
    while ( str && *str ) {
        u32 c = utf8_decode(&str);
        if ( c == '\r' ) {
            c = '\n';
            if ( *str == '\n' ) { ++str; }
        }
        if ( c == '\t' ) {
            for ( const char* t = TEXT_TAB; *t; ++t ) {
                push(&added, (u32)*t);
            }
        }
        else if ( c == '\n' || (c >= ' ' && c != 0x7F) ) {
            push(&added, c);
        }
    }

    const i32 old_count = tool->block.num_chars;
    const i64 new_count = old_count - (last - first) + added.count;
    if ( (first != last || added.count > 0) && new_count <= TEXT_MAX_CHARS ) {
        if ( !can_join || !tool->joins_last_undo ) {
            save_typing(tool, &tool->undo);
        }
        free_typing(&tool->redo);
        tool->joins_last_undo = can_join;

        reserve(&tool->chars, new_count + 1);
        u32* chars = tool->chars.data;
        memmove(chars + first + added.count, chars + last, (size_t)(old_count - last)*sizeof(u32));
        if ( added.count > 0 ) {
            memcpy(chars + first, added.data, (size_t)added.count*sizeof(u32));
        }
        tool->chars.count = new_count;
        sync_chars(tool);

        tool->caret = tool->anchor = first + (i32)added.count;
        tool->has_goal_x = false;
        touch(tool);
    }
    release(&added);
}

static void
insert_text(TextTool* tool, const char* str, b32 can_join)
{
    i32 first = min(tool->caret, tool->anchor);
    i32 last = max(tool->caret, tool->anchor);
    replace_range(tool, first, last, str, can_join && first == last);
}

static void
move_caret(TextTool* tool, i32 to, b32 is_selecting)
{
    tool->caret = min(max(to, 0), tool->block.num_chars);
    if ( !is_selecting ) {
        tool->anchor = tool->caret;
    }
    tool->joins_last_undo = false;
    tool->has_goal_x = false;
    touch(tool);
}

static b32
is_word_char(u32 c)
{
    return c > 0x7F || c == '_' || c == '\'' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static i32
previous_word(TextBlock* b, i32 i)
{
    while ( i > 0 && !is_word_char(b->chars[i-1]) ) { --i; }
    while ( i > 0 && is_word_char(b->chars[i-1]) ) { --i; }
    return i;
}

static i32
next_word(TextBlock* b, i32 i)
{
    while ( i < b->num_chars && is_word_char(b->chars[i]) ) { ++i; }
    while ( i < b->num_chars && !is_word_char(b->chars[i]) ) { ++i; }
    return i;
}

static void
move_caret_by_lines(TextTool* tool, int lines, b32 is_selecting)
{
    TextLayout layout = {};
    text_layout(&tool->block, &layout);
    f64 x = tool->has_goal_x ? tool->goal_x : text_caret_x(&layout, tool->caret);
    i32 line_i = text_line_for_char(&layout, tool->caret) + lines;
    i32 to = 0;
    if ( line_i >= layout.lines.count ) {
        to = tool->block.num_chars;
    }
    else if ( line_i >= 0 ) {
        to = text_char_at_x(&layout, line_i, x);
    }
    move_caret(tool, to, is_selecting);
    tool->has_goal_x = true;
    tool->goal_x = x;
    text_layout_free(&layout);
}

static void
move_caret_in_line(TextTool* tool, b32 to_end, b32 is_selecting)
{
    TextLayout layout = {};
    text_layout(&tool->block, &layout);
    i32 line_i = text_line_for_char(&layout, tool->caret);
    TextLine* line = &layout.lines.data[line_i];
    i32 to = line->first;
    if ( to_end ) {
        b32 is_last = line_i == layout.lines.count - 1;
        to = is_last ? line->next : line->next - 1;
    }
    move_caret(tool, to, is_selecting);
    text_layout_free(&layout);
}

static void
copy_selection(TextTool* tool)
{
    i32 first = min(tool->caret, tool->anchor);
    i32 last = max(tool->caret, tool->anchor);
    if ( first != last ) {
        char* str = text_to_utf8(tool->block.chars + first, last - first);
        if ( str ) {
            SDL_SetClipboardText(str);
            mlt_free(str, "Text");
        }
    }
}

b32
text_tool_event(Milton* milton, SDL_Event* event)
{
    TextTool* tool = milton->text_tool;
    if ( !tool->is_typing ) {
        return false;
    }
    if ( event->type == SDL_TEXTINPUT ) {
        b32 is_space = strcmp(event->text.text, " ") == 0;
        insert_text(tool, event->text.text, /*can_join*/true);
        tool->joins_last_undo = tool->joins_last_undo && !is_space;
        return true;
    }
    if ( event->type != SDL_KEYDOWN ) {
        return false;
    }

    const u16 mod = event->key.keysym.mod;
    const b32 shift = (mod & KMOD_SHIFT) != 0;
    const b32 ctrl = (mod & (KMOD_CTRL | KMOD_GUI)) != 0 && !(mod & KMOD_ALT);
    TextBlock* b = &tool->block;
    const i32 first = min(tool->caret, tool->anchor);
    const i32 last = max(tool->caret, tool->anchor);
    const b32 has_selection = first != last;

    switch ( event->key.keysym.sym ) {
        case SDLK_ESCAPE: {
            text_tool_finish(milton);
        } break;
        case SDLK_LEFT: {
            i32 to = ctrl ? previous_word(b, tool->caret) : tool->caret - 1;
            move_caret(tool, has_selection && !shift && !ctrl ? first : to, shift);
        } break;
        case SDLK_RIGHT: {
            i32 to = ctrl ? next_word(b, tool->caret) : tool->caret + 1;
            move_caret(tool, has_selection && !shift && !ctrl ? last : to, shift);
        } break;
        case SDLK_UP: {
            move_caret_by_lines(tool, -1, shift);
        } break;
        case SDLK_DOWN: {
            move_caret_by_lines(tool, 1, shift);
        } break;
        case SDLK_HOME: {
            if ( ctrl ) { move_caret(tool, 0, shift); }
            else { move_caret_in_line(tool, false, shift); }
        } break;
        case SDLK_END: {
            if ( ctrl ) { move_caret(tool, b->num_chars, shift); }
            else { move_caret_in_line(tool, true, shift); }
        } break;
        case SDLK_BACKSPACE: {
            i32 from = ctrl ? previous_word(b, tool->caret) : max(tool->caret - 1, 0);
            replace_range(tool, has_selection ? first : from, last, NULL, false);
        } break;
        case SDLK_DELETE: {
            i32 to = ctrl ? next_word(b, tool->caret) : min(tool->caret + 1, b->num_chars);
            replace_range(tool, first, has_selection ? last : to, NULL, false);
        } break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER: {
            insert_text(tool, "\n", false);
        } break;
        case SDLK_TAB: {
            insert_text(tool, "\t", false);
        } break;
        case SDLK_a: {
            if ( ctrl ) {
                move_caret(tool, b->num_chars, false);
                tool->anchor = 0;
            }
        } break;
        case SDLK_c: {
            if ( ctrl ) { copy_selection(tool); }
        } break;
        case SDLK_x: {
            if ( ctrl && has_selection ) {
                copy_selection(tool);
                replace_range(tool, first, last, NULL, false);
            }
        } break;
        case SDLK_v: {
            if ( ctrl ) {
                char* str = SDL_GetClipboardText();
                if ( str ) {
                    insert_text(tool, str, false);
                    SDL_free(str);
                }
            }
        } break;
        case SDLK_z: {
            if ( ctrl && shift ) { text_tool_redo_typing(milton); }
            else if ( ctrl ) { text_tool_undo_typing(milton); }
        } break;
        case SDLK_y: {
            if ( ctrl ) { text_tool_redo_typing(milton); }
        } break;
        default: {
        } break;
    }
    return true;
}

static f64
handle_radius(Milton* milton)
{
    return TEXT_HANDLE_PX * milton->gui->scale;
}

static f64
text_height(TextBlock* block)
{
    TextLayout layout = {};
    text_layout(block, &layout);
    f64 height = layout.height;
    text_layout_free(&layout);
    return height;
}

struct TextHandle
{
    int drag;
    v2d position;
};

static void
get_handles(TextBlock* b, f64 height, TextHandle* out)
{
    out[0] = { TextDrag_TOP_LEFT, { 0, 0 } };
    out[1] = { TextDrag_TOP_RIGHT, { b->width, 0 } };
    out[2] = { TextDrag_BOTTOM_RIGHT, { b->width, height } };
    out[3] = { TextDrag_BOTTOM_LEFT, { 0, height } };
    out[4] = { TextDrag_LEFT, { 0, height/2 } };
    out[5] = { TextDrag_RIGHT, { b->width, height/2 } };
}

static int
hit_text_box(Milton* milton, TextBlock* b, v2d p, b32 with_frame)
{
    TextTransform t = text_transform(b, milton->view, milton->view->scale);
    f64 height = text_height(b);
    v2d local = raster_to_text(&t, p);
    f64 margin = 0;

    if ( with_frame ) {
        f64 radius = handle_radius(milton);
        TextHandle handles[6];
        get_handles(b, height, handles);
        for ( int i = 0; i < 6; ++i ) {
            v2d h = text_to_raster(&t, handles[i].position);
            if ( fabs(h.x - p.x) <= radius && fabs(h.y - p.y) <= radius ) {
                return handles[i].drag;
            }
        }
        margin = radius * milton->view->scale;
    }
    if ( local.x >= 0 && local.y >= 0 && local.x <= b->width && local.y <= height ) {
        return TextDrag_SELECT;
    }
    if ( local.x >= -margin && local.y >= -margin && local.x <= b->width + margin && local.y <= height + margin ) {
        return TextDrag_MOVE;
    }
    return TextDrag_NONE;
}

static Layer*
text_layer_at_point(Milton* milton, v2d p)
{
    Layer* result = NULL;
    for ( Layer* l = milton->canvas->root_layer; l != NULL; l = l->next ) {
        if ( l->text && (l->flags & LayerFlags_VISIBLE)
             && hit_text_box(milton, l->text, p, false) == TextDrag_SELECT ) {
            result = l;
        }
    }
    return result;
}

static i32
caret_at_point(Milton* milton, v2d p)
{
    TextTool* tool = milton->text_tool;
    TextTransform t = text_transform(&tool->block, milton->view, milton->view->scale);
    TextLayout layout = {};
    text_layout(&tool->block, &layout);
    i32 result = text_char_at_point(&layout, raster_to_text(&t, p));
    text_layout_free(&layout);
    return result;
}

static void
press_in_text(Milton* milton, v2d p)
{
    TextTool* tool = milton->text_tool;
    TextBlock* b = &tool->block;
    u32 now = SDL_GetTicks();
    b32 is_double_click = now - tool->last_click_ms < TEXT_DOUBLE_CLICK_MS
                          && hypot(p.x - tool->press.x, p.y - tool->press.y) < 5;
    i32 at = caret_at_point(milton, p);
    if ( is_double_click ) {
        i32 first = at;
        i32 last = at;
        while ( first > 0 && is_word_char(b->chars[first-1]) ) { --first; }
        while ( last < b->num_chars && is_word_char(b->chars[last]) ) { ++last; }
        move_caret(tool, last, false);
        tool->anchor = first;
        tool->drag = TextDrag_IGNORE;
        tool->last_click_ms = 0;
    }
    else {
        move_caret(tool, at, (SDL_GetModState() & KMOD_SHIFT) != 0);
        tool->drag = TextDrag_SELECT;
        tool->last_click_ms = now;
    }
}

static void
pointer_press(Milton* milton, v2d p)
{
    TextTool* tool = milton->text_tool;
    Layer* selected = text_tool_selected_layer(milton);
    int hit = selected ? hit_text_box(milton, selected->text, p, true) : TextDrag_NONE;

    if ( hit != TextDrag_NONE && hit != TextDrag_SELECT ) {
        text_tool_begin_change(milton, selected);
        TextTransform t = text_transform(&tool->block, milton->view, milton->view->scale);
        tool->drag = hit;
        tool->drag_start = tool->block;
        tool->drag_height = text_height(&tool->block);
        tool->press_in_text = raster_to_text(&t, p);
    }
    else {
        Layer* layer = hit == TextDrag_SELECT ? selected : text_layer_at_point(milton, p);
        if ( layer ) {
            if ( tool->layer != layer ) {
                text_tool_finish(milton);
            }
            start_typing(milton, layer);
            press_in_text(milton, p);
        }
        else if ( tool->is_typing ) {
            text_tool_finish(milton);
            tool->drag = TextDrag_IGNORE;
        }
        else {
            tool->drag = TextDrag_CREATE;
        }
    }
    tool->press = p;
}

static v2l
offset_in_canvas(TextBlock* b, v2d d)
{
    f64 c = cos((f64)b->angle);
    f64 s = sin((f64)b->angle);
    return b->position + v2l{ (i64)llround(d.x*c - d.y*s), (i64)llround(d.y*c + d.x*s) };
}

static void
pointer_drag(Milton* milton, v2d p)
{
    TextTool* tool = milton->text_tool;
    TextBlock* start = &tool->drag_start;
    TextBlock* b = &tool->block;

    if ( tool->drag == TextDrag_SELECT ) {
        i32 at = caret_at_point(milton, p);
        if ( at != tool->caret ) {
            move_caret(tool, at, true);
        }
    }
    if ( tool->drag < TextDrag_MOVE ) {
        return;
    }

    TextTransform t = text_transform(start, milton->view, milton->view->scale);
    v2d now = raster_to_text(&t, p);
    v2d d = { now.x - tool->press_in_text.x, now.y - tool->press_in_text.y };
    f64 min_width = start->style.size;

    switch ( tool->drag ) {
        case TextDrag_MOVE: {
            b->position = offset_in_canvas(start, d);
        } break;
        case TextDrag_RIGHT: {
            b->width = max(start->width + d.x, min_width);
        } break;
        case TextDrag_LEFT: {
            b->width = max(start->width - d.x, min_width);
            b->position = offset_in_canvas(start, v2d{ start->width - b->width, 0 });
        } break;
        default: {
            TextHandle handles[6];
            get_handles(start, tool->drag_height, handles);
            int i = tool->drag - TextDrag_TOP_LEFT;
            v2d corner = handles[i].position;
            v2d fixed = handles[(i + 2) % 4].position;
            v2d diagonal = { corner.x - fixed.x, corner.y - fixed.y };
            f64 factor = ((diagonal.x + d.x)*diagonal.x + (diagonal.y + d.y)*diagonal.y)
                         / (diagonal.x*diagonal.x + diagonal.y*diagonal.y);
            f64 min_size = min(start->style.size, (f64)TEXT_MIN_SIZE_PX*milton->view->scale);
            factor = max(factor, min_size/start->style.size);

            b->style.size = start->style.size * factor;
            b->width = start->width * factor;
            b->position = offset_in_canvas(start, v2d{ fixed.x*(1 - factor), fixed.y*(1 - factor) });
        } break;
    }
    touch(tool);
}

static void
pointer_release(Milton* milton, v2d p)
{
    TextTool* tool = milton->text_tool;
    int drag = tool->drag;
    tool->drag = TextDrag_NONE;

    if ( drag == TextDrag_CREATE ) {
        f64 ui_scale = milton->gui->scale;
        f64 left = min(p.x, tool->press.x);
        f64 top = min(p.y, tool->press.y);
        f64 width = fabs(p.x - tool->press.x);
        if ( width < TEXT_MIN_DRAG_PX*ui_scale ) {
            f64 size = tool->style.size;
            f64 room = milton->view->screen_size.w - tool->press.x - 2*handle_radius(milton);
            width = min(max(room, 4*size), TEXT_DEFAULT_WIDTH_PX*ui_scale);
            left = tool->press.x;
            top = tool->press.y - 0.6*size;
        }
        create_text(milton, v2d{ left, top }, width);
    }
}

void
text_tool_input(Milton* milton, MiltonInput const* input, b32 end_stroke)
{
    TextTool* tool = milton->text_tool;
    if ( input->input_count > 0 ) {
        v2l first = input->points[0];
        v2l last = input->points[input->input_count - 1];
        if ( tool->drag == TextDrag_NONE ) {
            pointer_press(milton, v2d{ (f64)first.x, (f64)first.y });
        }
        tool->pointer = v2d{ (f64)last.x, (f64)last.y };
        pointer_drag(milton, tool->pointer);
    }
    if ( end_stroke && tool->drag != TextDrag_NONE ) {
        pointer_release(milton, tool->pointer);
    }
}

void
text_tool_tick(Milton* milton)
{
    TextTool* tool = milton->text_tool;
    v3f rgb = gui_get_picker_rgb(milton->gui);

    if ( milton->current_mode == MiltonMode::TEXT ) {
        Layer* selected = text_tool_selected_layer(milton);
        if ( selected && !(rgb == tool->last_rgb) ) {
            text_tool_begin_change(milton, selected);
            tool->block.style.color.rgb = rgb;
            tool->has_changed = true;
        }
    }
    if ( milton->current_mode != MiltonMode::EYEDROPPER ) {
        tool->last_rgb = rgb;
    }

    if ( tool->layer ) {
        b32 is_working = milton->canvas->working_layer == tool->layer && (tool->layer->flags & LayerFlags_VISIBLE);
        b32 is_busy = tool->is_typing || tool->drag != TextDrag_NONE
                      || tool->panel_is_active || milton->gui->owns_user_input;
        if ( !is_working || !is_busy ) {
            text_tool_finish(milton);
        }
    }
}

void
text_tool_show_hint(Milton* milton)
{
    milton->text_tool->hint_until_ms = SDL_GetTicks() + TEXT_HINT_MS;
}

SDL_Cursor*
text_tool_cursor(Milton* milton, PlatformState* platform)
{
    TextTool* tool = milton->text_tool;
    v2d p = { (f64)platform->pointer.x, (f64)platform->pointer.y };
    int drag = tool->drag;
    if ( drag == TextDrag_NONE || drag == TextDrag_IGNORE ) {
        Layer* selected = text_tool_selected_layer(milton);
        drag = selected ? hit_text_box(milton, selected->text, p, true) : TextDrag_NONE;
        if ( drag == TextDrag_NONE && text_layer_at_point(milton, p) ) {
            drag = TextDrag_SELECT;
        }
    }
    switch ( drag ) {
        case TextDrag_NONE:
        case TextDrag_CREATE: { return platform->cursor_crosshair; }
        case TextDrag_SELECT: { return platform->cursor_ibeam; }
        case TextDrag_MOVE:   { return platform->cursor_sizeall; }
        default:              { return platform->cursor_hand; }
    }
}

static void
draw_text_box(Milton* milton, TextBlock* b, ImDrawList* list)
{
    TextTool* tool = milton->text_tool;
    const ImU32 color_line = IM_COL32(50, 120, 230, 255);
    const ImU32 color_selection = IM_COL32(50, 120, 230, 70);
    const f32 ui_scale = milton->gui->scale;

    TextLayout layout = {};
    text_layout(b, &layout);
    TextTransform t = text_transform(b, milton->view, milton->view->scale);

    auto point = [&](f64 x, f64 y) {
        v2d p = text_to_raster(&t, v2d{ x, y });
        return ImVec2((f32)p.x, (f32)p.y);
    };

    list->AddQuad(point(0, 0), point(b->width, 0), point(b->width, layout.height), point(0, layout.height), color_line, ui_scale);

    if ( tool->is_typing && b == &tool->block ) {
        i32 first = min(tool->caret, tool->anchor);
        i32 last = max(tool->caret, tool->anchor);
        for ( i64 li = 0; li < layout.lines.count && first != last; ++li ) {
            TextLine* line = &layout.lines.data[li];
            if ( line->first < last && line->next > first ) {
                f64 left = text_caret_x(&layout, max(first, line->first));
                f64 right = last < line->next ? text_caret_x(&layout, last) : line->caret_end;
                right = max(right, left + 0.2*b->style.size);
                f64 top = line->baseline - layout.ascent;
                f64 bottom = line->baseline + layout.descent;
                list->AddQuadFilled(point(left, top), point(right, top), point(right, bottom), point(left, bottom), color_selection);
            }
        }

        f64 x = text_caret_x(&layout, tool->caret);
        f64 baseline = layout.lines.data[text_line_for_char(&layout, tool->caret)].baseline;
        ImVec2 top = point(x, baseline - layout.ascent);
        ImVec2 bottom = point(x, baseline + layout.descent);
        if ( ((SDL_GetTicks() - tool->blink_start_ms) / TEXT_BLINK_MS) % 2 == 0 ) {
            list->AddLine(top, bottom, IM_COL32(255, 255, 255, 255), 3.0f*ui_scale);
            list->AddLine(top, bottom, IM_COL32(0, 0, 0, 255), 1.5f*ui_scale);
        }

        SDL_Rect area = { (int)bottom.x, (int)bottom.y, 1, 1 };
        SDL_SetTextInputRect(&area);
    }

    TextHandle handles[6];
    get_handles(b, layout.height, handles);
    for ( int i = 0; i < 6; ++i ) {
        ImVec2 p = point(handles[i].position.x, handles[i].position.y);
        f32 r = 4*ui_scale;
        list->AddRectFilled(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), IM_COL32(255, 255, 255, 255));
        list->AddRect(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), color_line, 0, 0, ui_scale);
    }
    text_layout_free(&layout);
}

void
text_tool_draw_overlay(Milton* milton)
{
    TextTool* tool = milton->text_tool;
    Layer* selected = text_tool_selected_layer(milton);
    b32 is_creating = milton->current_mode == MiltonMode::TEXT && tool->drag == TextDrag_CREATE;

    if ( selected || is_creating ) {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("##text_overlay", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs
                                             | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings
                                             | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoFocusOnAppearing);
        ImDrawList* list = ImGui::GetWindowDrawList();
        list->PushClipRectFullScreen();
        if ( is_creating ) {
            list->AddRect(ImVec2((f32)min(tool->press.x, tool->pointer.x), (f32)min(tool->press.y, tool->pointer.y)),
                          ImVec2((f32)max(tool->press.x, tool->pointer.x), (f32)max(tool->press.y, tool->pointer.y)),
                          IM_COL32(50, 120, 230, 255), 0, 0, milton->gui->scale);
        }
        else {
            draw_text_box(milton, selected->text, list);
        }
        list->PopClipRect();
        ImGui::End();
    }

    if ( SDL_GetTicks() < tool->hint_until_ms && current_mode_is_for_drawing(milton) ) {
        ImGui::SetTooltip("%s", loc(TXT_MSG_text_layer_cant_be_painted));
    }
}
