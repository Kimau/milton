// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#pragma once

#include "common.h"
#include "text.h"
#include "vector.h"

struct Layer;
struct Milton;
struct MiltonInput;
struct TextChange;

enum TextDrag
{
    TextDrag_NONE,
    TextDrag_IGNORE,  // Until the button is released.
    TextDrag_CREATE,
    TextDrag_SELECT,
    TextDrag_MOVE,
    TextDrag_LEFT,
    TextDrag_RIGHT,
    TextDrag_TOP_LEFT,
    TextDrag_TOP_RIGHT,
    TextDrag_BOTTOM_RIGHT,
    TextDrag_BOTTOM_LEFT,
};

struct TextTyping
{
    u32* chars;
    i32  num_chars;
    i32  caret;
    i32  anchor;
};

struct TextTool
{
    TextStyle   style;      // For new text. The size is in pixels.

    Layer*      layer;
    TextBlock*  before;     // NULL if the layer is new.
    TextBlock   block;
    DArray<u32> chars;
    i32         return_layer_id;

    b32         is_typing;
    i32         caret;
    i32         anchor;
    b32         has_goal_x;
    f64         goal_x;
    DArray<TextTyping> undo;
    DArray<TextTyping> redo;
    b32         joins_last_undo;

    int         drag;
    v2d         press;
    v2d         pointer;
    v2d         press_in_text;
    TextBlock   drag_start;
    f64         drag_height;

    b32         panel_is_active;
    b32         has_changed;
    v3f         last_rgb;
    u32         blink_start_ms;
    u32         last_click_ms;
    u32         hint_until_ms;
};

struct SDL_Cursor;
struct PlatformState;
union SDL_Event;

void    text_tool_init(TextTool* tool);
void    text_tool_reset(TextTool* tool);

b32     text_tool_is_typing(Milton* milton);
b32     text_tool_needs_ticks(Milton* milton);
Layer*  text_tool_selected_layer(Milton* milton);

b32     text_tool_event(Milton* milton, SDL_Event* event);
void    text_tool_input(Milton* milton, MiltonInput const* input, b32 end_stroke);
void    text_tool_tick(Milton* milton);

// The size is in pixels.
TextStyle text_tool_get_style(Milton* milton);
void    text_tool_set_style(Milton* milton, TextStyle* style);

void    text_tool_begin_change(Milton* milton, Layer* layer);
void    text_tool_finish(Milton* milton);
void    text_tool_finish_dragging(Milton* milton);

// Returns false if the layer was deleted since.
b32     text_tool_restore(Milton* milton, DArray<TextChange>* from, DArray<TextChange>* to);

void    text_tool_undo_typing(Milton* milton);
void    text_tool_redo_typing(Milton* milton);

void    text_tool_show_hint(Milton* milton);
SDL_Cursor* text_tool_cursor(Milton* milton, PlatformState* platform);
void    text_tool_draw_overlay(Milton* milton);
