// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#pragma once

#include "platform.h"

// Canvases without text layers are saved with this version, so that older Miltons can open them.
#define MILTON_FILE_VERSION_WITHOUT_TEXT 10

struct Milton;
struct CanvasSnapshot;
struct MiltonSettings;

struct MiltonPersist
{
    // Persistence
    PATH_CHAR*  mlt_file_path;
    u32         mlt_binary_version;
    WallTime    last_save_time;
    i64         last_save_stroke_count; // This is a workaround to MoveFileEx failing occasionally, particularly
                                        // when the mlt file gets large.
                                        // Check that all the strokes are saved at quit time in case
                                        // the last MoveFileEx failed.
    b32         last_save_failed;
    b32         move_file_failed;
    SDL_mutex*  file_mutex;  // Lock canvas_mutex first.
    float target_MB_per_sec;

    sz bytes_to_last_block;
};

PATH_CHAR* milton_get_last_canvas_fname();

void milton_load(Milton* milton);
u64 milton_save(Milton* milton);

CanvasSnapshot* milton_take_snapshot(Milton* milton);
u64 milton_write_snapshot(MiltonPersist* persist, CanvasSnapshot* snapshot);
void milton_free_snapshot(CanvasSnapshot* snapshot);

b32 milton_save_buffer_to_file(PATH_CHAR* fname, u8* buffer, i32 w, i32 h, v3f background_color);

b32  platform_settings_load(PlatformSettings* prefs);
void platform_settings_save(PlatformSettings* prefs);

b32 milton_settings_load(MiltonSettings* settings);
void milton_settings_save(MiltonSettings* settings);


