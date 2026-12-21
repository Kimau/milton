// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#pragma once

#include "common.h"
#include "DArray.h"

struct Milton;

enum SvgOrder
{
    SvgOrder_DRAWING,
    SvgOrder_ISLANDS,
};

struct SvgExportOptions
{
    int order;
    b32 background;
    b32 text_as_outlines;
};

struct SvgExportStats
{
    i64 num_strokes;
    i64 num_elements;
    i64 num_texts;
};

b32 svg_build(Milton* milton, SvgExportOptions options, DArray<char>* out, SvgExportStats* out_stats);

b32 svg_export_to_file(Milton* milton, SvgExportOptions options, PATH_CHAR* fname);
