#undef main // SDL does things we don't want

#include <stb_image.h>

#define INVALIDATE_COUNT(ptr, count) memset((u8*)(ptr), -1, sizeof(*(ptr)) * (count))

#define INVALIDATE(ptr) INVALIDATE_COUNT(ptr, 1)


#define COMPARE_BYTES_COUNT(ptrA, ptrB, count) \
    assert(sizeof(*(ptrA)) == sizeof(*(ptrB))), \
    compare_bytes((u8*)(ptrA), (u8*)(ptrB), sizeof(*(ptrA)) * (count) )

#define COMPARE_BYTES(ptrA, ptrB) \
    COMPARE_BYTES_COUNT(ptrA, ptrB, 1)

#define EXPECT_TRUE(expr) \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: ", __FUNCTION__, __LINE__); \
        failed_test(#expr); \
    }

#define RUN_TEST(call) \
    printf("---- %s\n", #call); \
    call;

static int g_num_failed_tests = 0;

void
failed_test(char* expr)
{
    fprintf(stderr, "Failed expression: [ %s ]\n", expr);
    ++g_num_failed_tests;
}

b32
compare_bytes(u8* bufA, u8* bufB, sz size)
{
    b32 equal = true;

    for (sz i = 0; i < size; ++i) {
        if (bufA[i] != bufB[i]) {
            equal = false;
            break;
        }
    }

    return equal;
}

void
test_save_load()
{
    Milton milton = {};

    PATH_CHAR* path = TO_PATH_STR("TEST_loading.mlt");

    milton_init(&milton, 0, 0, 1, path, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    milton.persist->mlt_file_path = path;
    milton_save(&milton);

    Milton loaded_milton = {};

    milton_init(&loaded_milton, 0, 0, 1, TO_PATH_STR("TEST_loading.mlt"), MiltonInit_FOR_TEST);

    INVALIDATE(loaded_milton.view);
    loaded_milton.view->screen_size = milton.view->screen_size;

    INVALIDATE_COUNT(loaded_milton.brushes, 3);
    INVALIDATE_COUNT(loaded_milton.brush_sizes, 3); // We only save PEN, ERASER and PRIMITIVE

    milton_load(&loaded_milton);

    EXPECT_TRUE( COMPARE_BYTES(milton.view, loaded_milton.view) );

    EXPECT_TRUE( milton.canvas->layer_guid == loaded_milton.canvas->layer_guid );

    EXPECT_TRUE( COMPARE_BYTES_COUNT(milton.brushes, loaded_milton.brushes, 3) );
    EXPECT_TRUE( COMPARE_BYTES_COUNT(milton.brush_sizes, loaded_milton.brush_sizes, 3) );

    milton_kill_save_thread(&milton);
    milton_kill_save_thread(&loaded_milton);
}

#define TEST_WIDTH  800
#define TEST_HEIGHT 600

#define TEST_POINT(x, y) v2l{ (i64)((x)*1024.0), (i64)((y)*1024.0) }

static const v3f k_red = { 1, 0, 0 };
static const v3f k_green = { 0, 1, 0 };
static const v3f k_blue = { 0, 0, 1 };

struct TestImage
{
    int w;
    int h;
    u8* pixels;
};

static v4i
test_pixel(TestImage* image, int x, int y)
{
    u8* p = image->pixels + 4*((i64)y*image->w + x);
    return v4i{ p[0], p[1], p[2], p[3] };
}

static b32
is_color(v4i p, int r, int g, int b, int a)
{
    int tolerance = 2;
    b32 ok = MLT_ABS(p.x - r) <= tolerance && MLT_ABS(p.y - g) <= tolerance
             && MLT_ABS(p.z - b) <= tolerance && MLT_ABS(p.w - a) <= tolerance;
    if ( !ok ) {
        fprintf(stderr, "Got (%d, %d, %d, %d), expected (%d, %d, %d, %d)\n", p.x, p.y, p.z, p.w, r, g, b, a);
    }
    return ok;
}

static Stroke*
test_add_stroke(Milton* milton, Layer* layer, const v2l* points, const f32* pressures, int num_points,
                f64 radius, v3f color, f32 alpha, int flags)
{
    Stroke s = {};
    s.brush = default_brush();
    s.brush.radius = (i32)(radius*1024);
    s.brush.alpha = alpha;
    s.brush.color = to_premultiplied(color, alpha);
    s.brush.hardness = 1;
    s.num_points = num_points;
    s.flags = flags;
    s.layer_id = layer->id;
    s.points = arena_alloc_array(&milton->canvas->arena, num_points, v2l);
    s.pressures = arena_alloc_array(&milton->canvas->arena, num_points, f32);
    for ( int i = 0; i < num_points; ++i ) {
        s.points[i] = points[i];
        s.pressures[i] = pressures ? pressures[i] : 1.0f;
    }
    s.bounding_rect = bounding_box_for_stroke(&s);
    s.id = milton->canvas->stroke_id_count++;
    HistoryElement h = { HistoryElement_STROKE_ADD, layer->id };
    push(&milton->canvas->history, h);
    return layer::layer_push_stroke(layer, s);
}

static Stroke*
test_add_line(Milton* milton, Layer* layer, f64 x0, f64 y0, f64 x1, f64 y1, f64 radius, v3f color,
              f32 alpha = 1.0f, int flags = 0)
{
    v2l points[2] = { TEST_POINT(x0, y0), TEST_POINT(x1, y1) };
    return test_add_stroke(milton, layer, points, NULL, 2, radius, color, alpha, flags);
}

static void
test_add_blur(Milton* milton, Layer* layer, i32 kernel_size)
{
    LayerEffect* e = arena_alloc_elem(&milton->canvas->arena, LayerEffect);
    e->type = LayerEffectType_BLUR;
    e->enabled = true;
    e->blur.original_scale = 1024;
    e->blur.kernel_size = kernel_size;
    layer->effects = e;
}

static void
test_set_view(Milton* milton, i32 scale, f32 angle)
{
    milton->view->scale = scale;
    milton->view->angle = angle;
    gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
}

static Layer*
test_new_canvas(Milton* milton)
{
    gpu_free_strokes(milton->renderer, milton->canvas);
    milton_reset_canvas(milton);
    init_view(milton->view, v3f{1, 1, 1}, TEST_WIDTH, TEST_HEIGHT);
    milton_new_layer(milton);
    gpu_update_background(milton->renderer, milton->view->background_color);
    gpu_resize(milton->renderer, milton->view);
    gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
    milton_update_brushes(milton);
    return milton->canvas->root_layer;
}

static b32
test_render(Milton* milton, TestImage* image, int scale, int x, int y, int w, int h, f32 background_alpha)
{
    if ( image->pixels ) {
        mlt_free(image->pixels, "Bitmap");
    }
    image->w = w*scale;
    image->h = h*scale;
    image->pixels = (u8*)mlt_calloc(1, (size_t)image->w*image->h*4, "Bitmap");
    return gpu_render_to_buffer(milton, image->pixels, scale, x, y, w, h, background_alpha);
}

static b32
test_render_all(Milton* milton, TestImage* image, f32 background_alpha)
{
    return test_render(milton, image, 1, 0, 0, TEST_WIDTH, TEST_HEIGHT, background_alpha);
}

void
test_eraser_and_transparency(Milton* milton)
{
    TestImage image = {};
    int cx = TEST_WIDTH/2;
    int cy = TEST_HEIGHT/2;

    Layer* layer = test_new_canvas(milton);
    test_add_line(milton, layer, -80, 0, 80, 0, 20, k_red);
    test_add_line(milton, layer, 0, -80, 0, 80, 20, k_blue, 1, StrokeFlag_ERASER);

    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx, cy), 255, 255, 255, 255) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx + 50, cy), 255, 0, 0, 255) );

    EXPECT_TRUE( test_render_all(milton, &image, 0) );
    EXPECT_TRUE( test_pixel(&image, cx, cy).w == 0 );
    EXPECT_TRUE( is_color(test_pixel(&image, cx + 50, cy), 255, 0, 0, 255) );

    milton_new_layer(milton);
    Layer* top = layer->next;
    test_add_line(milton, top, -80, 0, 80, 0, 5, k_green);
    test_add_line(milton, top, -50, -80, -50, 80, 10, k_blue, 1, StrokeFlag_ERASER);
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx, cy), 0, 255, 0, 255) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx - 50, cy), 255, 0, 0, 255) );

    layer = test_new_canvas(milton);
    test_add_line(milton, layer, -80, 0, 80, 0, 20, k_red, 0.5f);
    EXPECT_TRUE( test_render_all(milton, &image, 0) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx, cy), 255, 0, 0, 127) );

    mlt_free(image.pixels, "Bitmap");
}

void
test_render_framing(Milton* milton)
{
    TestImage image = {};
    int zoom_and_scale[][2] = { {1024, 3}, {16, 3}, {16, 5}, {100, 8}, {1000, 7} };
    for ( size_t i = 0; i < array_count(zoom_and_scale); ++i ) {
        i32 zoom = zoom_and_scale[i][0];
        i32 scale = zoom_and_scale[i][1];
        Layer* layer = test_new_canvas(milton);
        test_set_view(milton, zoom, 0);

        f64 px = zoom/1024.0;
        test_add_line(milton, layer, 80*px, -40*px, 80*px, 40*px, 4*px, k_red);
        EXPECT_TRUE( test_render(milton, &image, scale, 100, 200, 600, 200, 1) );

        int first = -1;
        int last = -1;
        for ( int x = 0; x < image.w; ++x ) {
            if ( test_pixel(&image, x, image.h/2).y < 128 ) {
                first = first == -1 ? x : first;
                last = x;
            }
        }
        f64 center = (first + last + 1)/2.0 - image.w/2.0;
        EXPECT_TRUE( fabs(center - 80*scale) <= 1.0 );
        EXPECT_TRUE( abs(last - first + 1 - 8*scale) <= 2 );
    }
    mlt_free(image.pixels, "Bitmap");
}

void
test_many_strokes(Milton* milton)
{
    TestImage image = {};
    Layer* layer = test_new_canvas(milton);
    for ( int i = 0; i < 30000; ++i ) {
        f64 x = i % 300 - 150;
        f64 y = i / 300 - 50;
        test_add_line(milton, layer, x, y, x+1, y, 1, k_red);
    }
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    EXPECT_TRUE( is_color(test_pixel(&image, TEST_WIDTH/2, TEST_HEIGHT/2), 255, 0, 0, 255) );
    mlt_free(image.pixels, "Bitmap");
}

void
test_depth_wrap(Milton* milton)
{
    TestImage image = {};
    int cx = TEST_WIDTH/2;
    int cy = TEST_HEIGHT/2;
    Layer* layer = test_new_canvas(milton);

    test_add_line(milton, layer, -80, 0, 80, 0, 10, k_red);
    EXPECT_TRUE( test_render_all(milton, &image, 1) );

    milton->renderer->stroke_z = MAX_DEPTH_VALUE - 4;
    for ( int i = 0; i < 6; ++i ) {
        test_add_line(milton, layer, 0, -80, 0, 80, 10, i%2 ? k_red : k_blue);
        EXPECT_TRUE( test_render_all(milton, &image, 1) );
        EXPECT_TRUE( is_color(test_pixel(&image, cx, cy), i%2 ? 255 : 0, 0, i%2 ? 0 : 255, 255) );
        EXPECT_TRUE( is_color(test_pixel(&image, cx + 50, cy), 255, 0, 0, 255) );
    }
    EXPECT_TRUE( milton->renderer->stroke_z < 100 );
    mlt_free(image.pixels, "Bitmap");
}

void
test_blur(Milton* milton)
{
    TestImage image = {};
    int cx = TEST_WIDTH/2;
    int cy = TEST_HEIGHT/2;
    Layer* layer = test_new_canvas(milton);
    test_add_line(milton, layer, -80, 0, 80, 0, 20, k_red);
    test_add_blur(milton, layer, 10);

    EXPECT_TRUE( test_render_all(milton, &image, 0) );
    v4i center = test_pixel(&image, cx, cy);
    v4i outside = test_pixel(&image, cx, cy + 28);
    EXPECT_TRUE( center.w > 200 );
    EXPECT_TRUE( outside.w > 20 && outside.w < center.w );
    EXPECT_TRUE( outside.x > 250 && outside.y < 5 );

    milton_new_layer(milton);
    test_add_line(milton, layer->next, -80, 0, 80, 0, 5, k_green);
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx, cy), 0, 255, 0, 255) );
    mlt_free(image.pixels, "Bitmap");
}

void
test_image_files()
{
    v3f background = { 0, 1, 0 };
    u8 pixels[] = { 255, 0, 0, 0,   0, 0, 255, 255 };

    remove("TEST_image.bmp");
    EXPECT_TRUE( !milton_save_buffer_to_file(TO_PATH_STR("TEST_image.bmp"), pixels, 2, 1, background) );
    FILE* fd = fopen("TEST_image.bmp", "rb");
    EXPECT_TRUE( fd == NULL );
    if ( fd ) {
        fclose(fd);
    }
    EXPECT_TRUE( !milton_save_buffer_to_file(TO_PATH_STR("no_such_folder/TEST_image.png"), pixels, 2, 1, background) );

    int w = 0;
    int h = 0;
    int num_components = 0;

    EXPECT_TRUE( milton_save_buffer_to_file(TO_PATH_STR("TEST_image.png"), pixels, 2, 1, background) );
    u8* loaded = stbi_load("TEST_image.png", &w, &h, &num_components, 4);
    EXPECT_TRUE( loaded && w == 2 && h == 1 && loaded[3] == 0 && loaded[6] == 255 && loaded[7] == 255 );
    if ( loaded ) {
        stbi_image_free(loaded);
    }

    u8 transparent[16*16*4] = {};
    EXPECT_TRUE( milton_save_buffer_to_file(TO_PATH_STR("TEST_image.jpg"), transparent, 16, 16, background) );
    loaded = stbi_load("TEST_image.jpg", &w, &h, &num_components, 4);
    EXPECT_TRUE( loaded && loaded[0] < 10 && loaded[1] > 245 && loaded[2] < 10 );
    if ( loaded ) {
        stbi_image_free(loaded);
    }
}

void
test_simplify()
{
    static v2l original[1000];
    static v2l points[1000];
    static f32 pressures[1000];

    for ( int i = 0; i < 1000; ++i ) {
        points[i] = v2l{ i*1024, 0 };
        pressures[i] = 1;
    }
    EXPECT_TRUE( simplify_points(points, pressures, 1000, 10240, false, 256) == 2 );
    EXPECT_TRUE( (points[1] == v2l{ 999*1024, 0 }) );

    f64 radius = 200*1024;
    for ( int i = 0; i < 1000; ++i ) {
        f64 angle = i*2*3.14159265358979/999;
        points[i] = original[i] = v2l{ llround(cos(angle)*radius), llround(sin(angle)*radius) };
        pressures[i] = 1;
    }
    i32 n = simplify_points(points, pressures, 1000, 10240, false, 256);
    EXPECT_TRUE( n > 20 && n < 120 );
    f64 worst = 0;
    for ( int i = 0; i < 1000; ++i ) {
        f64 closest = DBL_MAX;
        for ( int k = 0; k < n-1; ++k ) {
            SvgPoint p = { (f64)original[i].x, (f64)original[i].y, 0 };
            SvgPoint a = { (f64)points[k].x, (f64)points[k].y, 0 };
            SvgPoint b = { (f64)points[k+1].x, (f64)points[k+1].y, 0 };
            closest = min(closest, distance_to_segment(p, a, b));
        }
        worst = max(worst, closest);
    }
    EXPECT_TRUE( worst <= 257 );

    for ( int i = 0; i < 1000; ++i ) {
        points[i] = v2l{ i*1024, 0 };
        pressures[i] = i < 500 ? i/500.0f : (1000-i)/500.0f;
    }
    n = simplify_points(points, pressures, 1000, 10240, false, 256);
    EXPECT_TRUE( n >= 3 && n < 20 );
}

static void
test_frame(Milton* milton, int flags, int num_points = 0, int x = 0, int y = 0, int dx = 0, int dy = 0)
{
    static MiltonInput input;
    input = {};
    input.flags = flags;
    input.mode_to_set = MiltonMode::MODE_COUNT;
    input.input_count = num_points;
    for ( int i = 0; i < num_points; ++i ) {
        input.points[i] = v2l{ x + i*dx, y + i*dy };
        input.pressures[i] = NO_PRESSURE_INFO;
        milton->platform->pointer = v2i{ x + i*dx, y + i*dy };
    }
    milton_update_and_render(milton, &input);
}

void
test_drawing(Milton* milton)
{
    const int end_flags = MiltonInputFlags_END_STROKE | MiltonInputFlags_CLICKUP;

    Layer* layer = test_new_canvas(milton);
    EXPECT_TRUE( milton_brush_smoothing_enabled(milton) );

    test_frame(milton, 0, 10, 400, 300, 10, 0);
    test_frame(milton, 0, 10, 500, 300, 10, 0);
    test_frame(milton, end_flags, 1, 600, 300);
    EXPECT_TRUE( layer->strokes.count == 1 );
    if ( layer->strokes.count == 1 ) {
        Stroke* s = get(&layer->strokes, 0);
        EXPECT_TRUE( s->points[0].x == 0 );
        EXPECT_TRUE( s->points[s->num_points-1].x == 200*1024 );
        EXPECT_TRUE( s->num_points < 10 );
    }

    for ( int frame = 0; frame < 200; ++frame ) {
        static MiltonInput input;
        input = {};
        input.mode_to_set = MiltonMode::MODE_COUNT;
        input.input_count = MAX_INPUT_BUFFER_ELEMS;
        for ( int i = 0; i < MAX_INPUT_BUFFER_ELEMS; ++i ) {
            f64 t = (frame + (f64)i/MAX_INPUT_BUFFER_ELEMS)/200.0;
            f64 angle = t*2*3.14159265358979*20;
            input.points[i] = v2l{ (i64)(550 + (50 + 100*t)*cos(angle)), (i64)(300 + (50 + 100*t)*sin(angle)) };
            input.pressures[i] = NO_PRESSURE_INFO;
        }
        milton_update_and_render(milton, &input);
    }
    test_frame(milton, end_flags, 1, 700, 300);
    EXPECT_TRUE( layer->strokes.count == 2 );
    if ( layer->strokes.count == 2 ) {
        Stroke* s = get(&layer->strokes, 1);
        EXPECT_TRUE( s->num_points > 100 && s->num_points <= STROKE_MAX_POINTS );
        EXPECT_TRUE( s->points[s->num_points-1].x == 300*1024 );
    }

    test_frame(milton, MiltonInputFlags_UNDO);
    EXPECT_TRUE( layer->strokes.count == 1 );
    test_frame(milton, MiltonInputFlags_REDO);
    EXPECT_TRUE( layer->strokes.count == 2 );

    milton_enter_mode(milton, MiltonMode::PRIMITIVE_LINE);
    test_frame(milton, 0, 1, 400, 400);
    test_frame(milton, 0, 1, 450, 400);
    test_frame(milton, end_flags, 1, 500, 400);
    EXPECT_TRUE( layer->strokes.count == 3 );
    if ( layer->strokes.count == 3 ) {
        Stroke* s = get(&layer->strokes, 2);
        EXPECT_TRUE( s->num_points == 2 && s->points[0].x == 0 && s->points[1].x == 100*1024 );
    }
    test_frame(milton, end_flags, 2, 400, 450, 60, 0);
    EXPECT_TRUE( layer->strokes.count == 4 );
    EXPECT_TRUE( milton->primitive_fsm == Primitive_WAITING );
    test_frame(milton, 0, 1, 400, 500);
    test_frame(milton, end_flags, 1, 500, 500);
    EXPECT_TRUE( layer->strokes.count == 5 );
    milton_leave_mode(milton);
}

void
test_async_save(Milton* milton)
{
#if MILTON_SAVE_ASYNC
    const int num_strokes = 300;
    PATH_CHAR* path = TO_PATH_STR("TEST_async.mlt");
    remove("TEST_async.mlt");

    Layer* layer = test_new_canvas(milton);
    milton->persist->mlt_file_path = path;
    milton->persist->mlt_binary_version = MILTON_MINOR_VERSION;
    milton->persist->target_MB_per_sec = 1000;

    for ( int i = 0; i < num_strokes; ++i ) {
        test_frame(milton, 0, 5, 400 + i % 200, 200 + i, 5, 3);
        test_frame(milton, MiltonInputFlags_END_STROKE | MiltonInputFlags_CLICKUP, 1, 450, 300);
        SDL_UnlockMutex(milton->canvas_mutex);
        SDL_Delay(1);
        SDL_LockMutex(milton->canvas_mutex);
    }
    EXPECT_TRUE( layer->strokes.count == num_strokes );

    SDL_UnlockMutex(milton->canvas_mutex);
    b32 saved = false;
    for ( int i = 0; i < 300 && !saved; ++i ) {
        SDL_Delay(10);
        SDL_LockMutex(milton->persist->file_mutex);
        saved = milton->persist->last_save_stroke_count == num_strokes;
        SDL_UnlockMutex(milton->persist->file_mutex);
    }
    SDL_LockMutex(milton->canvas_mutex);
    EXPECT_TRUE( saved );

    Milton* loaded = arena_bootstrap(Milton, root_arena, 1024*1024);
    milton_init(loaded, TEST_WIDTH, TEST_HEIGHT, 1, path, MiltonInit_FOR_TEST);
    milton_load(loaded);
    Layer* loaded_layer = loaded->canvas->root_layer;
    b32 equal = loaded_layer && loaded_layer->strokes.count == num_strokes && layer->strokes.count == num_strokes;
    for ( int i = 0; i < num_strokes && equal; ++i ) {
        Stroke* a = get(&layer->strokes, i);
        Stroke* b = get(&loaded_layer->strokes, i);
        equal = a->num_points == b->num_points
                && compare_bytes((u8*)a->points, (u8*)b->points, a->num_points*sizeof(v2l))
                && compare_bytes((u8*)a->pressures, (u8*)b->pressures, a->num_points*sizeof(f32));
    }
    EXPECT_TRUE( equal );
    milton_kill_save_thread(loaded);
#endif
}

static int
count_matches(DArray<char>* text, const char* pattern)
{
    int count = 0;
    for ( const char* c = strstr(text->data, pattern); c; c = strstr(c+1, pattern) ) {
        ++count;
    }
    return count;
}

static b32
test_svg(Milton* milton, int order, DArray<char>* svg, SvgExportStats* stats)
{
    reset(svg);
    SvgExportOptions options = {};
    options.order = order;
    return svg_build(milton, options, svg, stats);
}

void
test_svg_fitting()
{
    static SvgPoint points[400];
    for ( int i = 0; i < 400; ++i ) {
        f64 t = i/399.0;
        points[i].x = 600*t;
        points[i].y = 100*sin(t*12);
        points[i].r = 10 + 5*sin(t*7);
    }
    f64 tolerance = 0.5;
    DArray<SvgCurve> curves = {};
    fit_curves(points, 400, tolerance, &curves);
    EXPECT_TRUE( curves.count > 3 && curves.count < 20 );

    DArray<SvgPoint> samples = {};
    sample_curves(points[0], &curves, true, 0.1, &samples);
    f64 worst = 0;
    for ( i64 i = 0; i < samples.count; ++i ) {
        f64 closest = DBL_MAX;
        for ( int k = 0; k < 399; ++k ) {
            closest = min(closest, outline_error_to_segment(samples.data[i], points[k], points[k+1]));
        }
        worst = max(worst, closest);
    }
    EXPECT_TRUE( worst < 2.5*tolerance );
    release(&samples);
    release(&curves);

    SvgText text = {};
    text_append_fixed(&text, -50, 2);
    text_append(&text, " ");
    text_append_fixed(&text, 1200, 2);
    text_append(&text, " ");
    text_append_fixed(&text, 0, 3);
    text_append(&text, " ");
    text_append_fixed(&text, 1005, 3);
    EXPECT_TRUE( strcmp(text.data, "-.5 12 0 1.005") == 0 );
    release(&text);
}

void
test_svg_export(Milton* milton)
{
    DArray<char> svg = {};
    SvgExportStats stats = {};

    Layer* layer = test_new_canvas(milton);
    EXPECT_TRUE( !test_svg(milton, SvgOrder_DRAWING, &svg, &stats) );
    test_add_line(milton, layer, 0, 0, 10, 0, 10, k_red, 1, StrokeFlag_ERASER);
    EXPECT_TRUE( !test_svg(milton, SvgOrder_DRAWING, &svg, &stats) );

    layer = test_new_canvas(milton);
    for ( int i = 0; i < 100; ++i ) {
        f64 x = (i%10)*40 - 200;
        f64 y = (i/10)*40 - 200;
        test_add_line(milton, layer, x, y, x+20, y, 5, i%2 ? k_red : k_blue, 0.5f);
    }
    EXPECT_TRUE( test_svg(milton, SvgOrder_DRAWING, &svg, &stats) );
    EXPECT_TRUE( stats.num_strokes == 100 && stats.num_elements == 100 );
    EXPECT_TRUE( count_matches(&svg, "stroke:") == 2 && count_matches(&svg, "stroke-width") == 1 );
    EXPECT_TRUE( count_matches(&svg, "width=\"390\" height=\"370\"") == 1 );
    i64 size_drawing = svg.count;
    EXPECT_TRUE( test_svg(milton, SvgOrder_ISLANDS, &svg, &stats) );
    EXPECT_TRUE( stats.num_strokes == 100 && stats.num_elements == 2 );
    EXPECT_TRUE( svg.count < size_drawing/2 );

    layer = test_new_canvas(milton);
    test_add_line(milton, layer, -100, 0, 100, 0, 10, k_red);
    test_add_line(milton, layer, 0, -100, 0, 100, 10, k_blue);
    test_add_line(milton, layer, -100, 50, 100, 50, 10, k_red);
    test_add_line(milton, layer, -100, -150, 100, -150, 10, k_red);
    EXPECT_TRUE( test_svg(milton, SvgOrder_ISLANDS, &svg, &stats) );
    EXPECT_TRUE( stats.num_elements == 3 );

    for ( int i = 0; i < 2; ++i ) {
        f32 alpha = i ? 1.0f : 0.5f;
        layer = test_new_canvas(milton);
        test_add_line(milton, layer, -100, 0, 100, 0, 10, k_red, alpha);
        test_add_line(milton, layer, 0, -100, 0, 100, 10, k_red, alpha);
        test_svg(milton, SvgOrder_ISLANDS, &svg, &stats);
        EXPECT_TRUE( stats.num_elements == (i ? 1 : 2) );
    }

    layer = test_new_canvas(milton);
    test_add_line(milton, layer, -100, 0, 100, 0, 10, k_red);
    test_add_line(milton, layer, -100, 200, 100, 200, 10, k_red, 1, StrokeFlag_ERASER);
    test_svg(milton, SvgOrder_DRAWING, &svg, &stats);
    EXPECT_TRUE( count_matches(&svg, "<mask") == 0 );
    test_add_line(milton, layer, 0, -100, 0, 100, 10, k_red, 1, StrokeFlag_ERASER);
    test_add_line(milton, layer, 0, -100, 0, 100, 2, k_blue);
    test_svg(milton, SvgOrder_DRAWING, &svg, &stats);
    EXPECT_TRUE( count_matches(&svg, "<mask") == 1 && count_matches(&svg, "mask=") == 1 );

    layer = test_new_canvas(milton);
    test_add_line(milton, layer, -100, 0, 100, 0, 10, k_red);
    milton_new_layer(milton);
    Layer* top = layer->next;
    test_add_line(milton, top, -100, 0, 100, 0, 10, k_blue);
    snprintf(top->name, MAX_LAYER_NAME_LEN, "%s", "a<b & \"c\"");
    top->alpha = 0.5f;
    test_svg(milton, SvgOrder_ISLANDS, &svg, &stats);
    EXPECT_TRUE( count_matches(&svg, "inkscape:groupmode") == 2 );
    EXPECT_TRUE( count_matches(&svg, "a&lt;b &amp; &quot;c&quot;") == 1 && count_matches(&svg, "opacity=\".5\"") == 1 );
    top->flags &= ~LayerFlags_VISIBLE;
    test_svg(milton, SvgOrder_ISLANDS, &svg, &stats);
    EXPECT_TRUE( stats.num_strokes == 1 && count_matches(&svg, "#00f") == 0 );

    SvgExportOptions options = {};
    EXPECT_TRUE( svg_export_to_file(milton, options, TO_PATH_STR("TEST_file.svg")) );
    EXPECT_TRUE( !svg_export_to_file(milton, options, TO_PATH_STR("no_such_folder/TEST_file.svg")) );
    release(&svg);
}

static void
test_write_scene(Milton* milton, PATH_CHAR* png, PATH_CHAR* svg_drawing, PATH_CHAR* svg_islands)
{
    TestImage image = {};
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    EXPECT_TRUE( milton_save_buffer_to_file(png, image.pixels, image.w, image.h, v3f{1, 1, 1}) );
    mlt_free(image.pixels, "Bitmap");

    SvgExportOptions options = {};
    options.background = true;
    options.order = SvgOrder_DRAWING;
    EXPECT_TRUE( svg_export_to_file(milton, options, svg_drawing) );
    options.order = SvgOrder_ISLANDS;
    EXPECT_TRUE( svg_export_to_file(milton, options, svg_islands) );
}

void
test_svg_scenes(Milton* milton)
{
    static v2l points[400];
    static f32 pressures[400];

    Layer* layer = test_new_canvas(milton);

    for ( int kind = 0; kind < 6; ++kind ) {
        for ( int i = 0; i < 200; ++i ) {
            f64 t = i/199.0;
            points[i] = TEST_POINT(floor(-370 + 340*t), floor(-240 + kind*90 + 30*sin(t*10)));
            pressures[i] = (f32)(0.55 - 0.45*cos(t*9));
        }
        int flags[] = {
            0,
            0,
            StrokeFlag_DISTANCE_TO_OPACITY,
            StrokeFlag_DISTANCE_TO_OPACITY,
            StrokeFlag_PRESSURE_TO_OPACITY,
            StrokeFlag_DISTANCE_TO_OPACITY | StrokeFlag_PRESSURE_TO_OPACITY,
        };
        b32 has_pressure = kind != 0 && kind != 2;
        Stroke* s = test_add_stroke(milton, layer, points, has_pressure ? pressures : NULL, 200, 20,
                                    v3f{0.1f, 0.3f, 0.7f}, kind == 1 ? 0.5f : 1.0f, flags[kind]);
        s->brush.pressure_opacity_min = 0.1f;
        s->brush.hardness = kind == 3 ? 4.0f : 1.0f;
    }

    for ( int i = 0; i < 200; ++i ) {
        f64 t = i/199.0;
        points[i] = TEST_POINT(floor(80 + 200*t + 25*sin(t*50)), floor(-240 + 25*cos(t*50)));
        pressures[i] = (f32)(0.2 + 0.8*t);
    }
    test_add_stroke(milton, layer, points, pressures, 200, 14, k_red, 0.6f, 0);
    for ( int i = 0; i < 12; ++i ) {
        points[i] = TEST_POINT(60 + i*25, i%2 ? -180 : -120);
        pressures[i] = i%3 ? 1.0f : 0.3f;
    }
    test_add_stroke(milton, layer, points, NULL, 12, 6, k_green, 0.7f, 0);
    test_add_stroke(milton, layer, points, pressures, 12, 12, k_blue, 0.4f, 0);
    for ( int i = 0; i < 5; ++i ) {
        points[0] = TEST_POINT(80 + i*60, -60);
        f32 pressure = 0.3f + i*0.15f;
        Stroke* s = test_add_stroke(milton, layer, points, &pressure, 1, 25, k_red, 1,
                                    i%2 ? StrokeFlag_DISTANCE_TO_OPACITY : 0);
        s->brush.hardness = 2;
    }

    test_add_line(milton, layer, 50, 20, 370, 20, 18, v3f{0.9f, 0.6f, 0});
    test_add_line(milton, layer, 100, 0, 200, 50, 8, k_red, 1, StrokeFlag_ERASER);
    test_add_line(milton, layer, 60, 40, 360, 5, 6, v3f{0.5f, 0, 0.5f}, 0.8f);
    test_add_line(milton, layer, 300, 0, 320, 60, 8, k_red, 1, StrokeFlag_ERASER);

    points[0] = TEST_POINT(-395, -295);
    test_add_stroke(milton, layer, points, NULL, 1, 5, k_red, 1, 0);
    points[0] = TEST_POINT(395, 295);
    test_add_stroke(milton, layer, points, NULL, 1, 5, k_red, 1, 0);

    milton_new_layer(milton);
    Layer* faded = layer->next;
    test_add_line(milton, faded, 60, 100, 340, 100, 20, k_green);
    test_add_line(milton, faded, 200, 70, 200, 130, 20, k_blue);
    faded->alpha = 0.5f;

    milton_new_layer(milton);
    Layer* blurred = faded->next;
    test_add_line(milton, blurred, 100, 200, 220, 200, 20, k_red);
    test_add_line(milton, blurred, 240, 180, 300, 220, 10, k_blue, 0.7f);
    test_add_blur(milton, blurred, 8);

    test_write_scene(milton, TO_PATH_STR("TEST_scene.png"), TO_PATH_STR("TEST_scene_drawing.svg"),
                     TO_PATH_STR("TEST_scene_islands.svg"));

    layer = test_new_canvas(milton);
    test_set_view(milton, 1500, 0.5f);
    v3f colors[] = { k_red, k_green, k_blue, {0, 0, 0}, {0.8f, 0.6f, 0.2f} };

    for ( int i = 0; i < 2; ++i ) {
        f64 x = i ? 395 : -395;
        f64 y = i ? 295 : -295;
        f64 zoom = 1500/1024.0;
        points[0] = TEST_POINT(zoom*(x*cos(0.5) - y*sin(0.5)), zoom*(y*cos(0.5) + x*sin(0.5)));
        test_add_stroke(milton, layer, points, NULL, 1, 4.99*zoom, k_red, 1, 0);
    }

    u32 random = 1;
#define TEST_RANDOM() (((random = random*1664525u + 1013904223u) >> 8) / 16777216.0)
    for ( int i = 0; i < 1500; ++i ) {
        f64 x = -330 + 660*TEST_RANDOM();
        f64 y = -230 + 460*TEST_RANDOM();
        f64 angle = 6.28*TEST_RANDOM();
        f64 turn = 0.12*(TEST_RANDOM() - 0.5);
        int color_i = (int)(5*TEST_RANDOM());
        int kind = (int)(20*TEST_RANDOM());
        f64 size = kind == 0 ? 8 : (kind < 12 ? 2 : 1 + 3*TEST_RANDOM());
        int num_points = 10 + (int)(40*TEST_RANDOM());
        for ( int p = 0; p < num_points; ++p ) {
            points[p] = TEST_POINT(floor(x), floor(y));
            pressures[p] = (f32)sin(3.14159*(p + 1)/(num_points + 1));
            x += 3*cos(angle);
            y += 3*sin(angle);
            angle += turn;
        }
        test_add_stroke(milton, layer, points, kind < 12 ? NULL : pressures, num_points, size,
                        colors[color_i], kind%4 == 3 ? 0.5f : 1.0f, kind == 0 ? StrokeFlag_ERASER : 0);
    }
#undef TEST_RANDOM
    test_write_scene(milton, TO_PATH_STR("TEST_sketch.png"), TO_PATH_STR("TEST_sketch_drawing.svg"),
                     TO_PATH_STR("TEST_sketch_islands.svg"));
}

Milton*
init_drawing_tests()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) {
        return NULL;
    }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_Window* window = SDL_CreateWindow("Milton tests", 0, 0, TEST_WIDTH, TEST_HEIGHT,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if ( !window || !SDL_GL_CreateContext(window) || !gl::load() ) {
        return NULL;
    }

    Milton* milton = arena_bootstrap(Milton, root_arena, 1024*1024);
    static PlatformState platform = {};
    milton->platform = &platform;
    milton_init(milton, TEST_WIDTH, TEST_HEIGHT, 1, TO_PATH_STR("TEST_drawing.mlt"), MiltonInit_FOR_TEST);
    if ( !gpu_init(milton->renderer, milton->view, &milton->gui->picker) ) {
        return NULL;
    }
    gpu_update_brush_outline(milton->renderer, -100, -100, 1);
    gpu_update_picker(milton->renderer, &milton->gui->picker);
#if MILTON_SAVE_ASYNC
    SDL_LockMutex(milton->canvas_mutex);
#endif
    return milton;
}

static TextBlock
test_text_block(Milton* milton, const char* str, const char* font, f64 size, f64 width, f64 x, f64 y)
{
    TextBlock b = {};
    b.position = TEST_POINT(x, y);
    b.width = width*1024;
    b.style = text_default_style();
    snprintf(b.style.font, TEXT_MAX_FONT_NAME, "%s", font);
    b.style.size = size*1024;
    b.chars = arena_alloc_array(&milton->canvas->arena, strlen(str) + 1, u32);
    while ( *str ) {
        b.chars[b.num_chars++] = utf8_decode(&str);
    }
    return b;
}

static void
test_add_text(Milton* milton, Layer* layer, TextBlock block)
{
    layer->text = text_copy(&milton->canvas->arena, &block);
}

static void
test_layout_invariants(TextBlock* b, TextLayout* layout)
{
    i32 next = 0;
    for ( i64 li = 0; li < layout->lines.count; ++li ) {
        TextLine* line = &layout->lines.data[li];
        EXPECT_TRUE( line->first == next );
        EXPECT_TRUE( line->end <= line->next && line->first <= line->end );
        EXPECT_TRUE( line->width <= b->width*1.0001 || line->end - line->first == 1 );
        next = line->next;
        for ( i32 i = line->first; i < line->next; ++i ) {
            EXPECT_TRUE( text_line_for_char(layout, i) == li );
            EXPECT_TRUE( text_char_at_x(layout, (i32)li, text_caret_x(layout, i)) == i
                         || (i + 1 < line->next && text_caret_x(layout, i+1) == text_caret_x(layout, i)) );
        }
    }
    EXPECT_TRUE( next == b->num_chars );
}

static b32
test_line_is(TextBlock* b, TextLayout* layout, int line_i, const char* expected)
{
    TextLine* line = &layout->lines.data[line_i];
    char* str = text_to_utf8(b->chars + line->first, line->end - line->first);
    b32 ok = strcmp(str, expected) == 0;
    if ( !ok ) {
        fprintf(stderr, "Line %d is '%s', expected '%s'\n", line_i, str, expected);
    }
    mlt_free(str, "Text");
    return ok;
}

void
test_text_layout(Milton* milton)
{
    test_new_canvas(milton);
    TextLayout layout = {};

    TextBlock b = test_text_block(milton, "one two three  four\n\nfive\n", "Carlito", 20, 80, 0, 0);
    text_layout(&b, &layout);
    test_layout_invariants(&b, &layout);
    EXPECT_TRUE( layout.lines.count == 6 );
    EXPECT_TRUE( test_line_is(&b, &layout, 0, "one two") );
    EXPECT_TRUE( test_line_is(&b, &layout, 1, "three") );
    EXPECT_TRUE( test_line_is(&b, &layout, 2, "four") );
    EXPECT_TRUE( test_line_is(&b, &layout, 3, "") );
    EXPECT_TRUE( layout.lines.data[5].first == b.num_chars );

    b = test_text_block(milton, "Supercalifragilistic", "Carlito", 20, 50, 0, 0);
    text_layout(&b, &layout);
    test_layout_invariants(&b, &layout);
    EXPECT_TRUE( layout.lines.count > 2 );

    b = test_text_block(milton, "", "Carlito", 20, 50, 0, 0);
    text_layout(&b, &layout);
    EXPECT_TRUE( layout.lines.count == 1 && layout.height > 0 );
    EXPECT_TRUE( text_caret_x(&layout, 0) == 0 );

    b = test_text_block(milton, "W", "Carlito", 20, 1, 0, 0);
    text_layout(&b, &layout);
    EXPECT_TRUE( layout.lines.count == 1 );

    b = test_text_block(milton, "exact fit here", "Carlito", 20, 1000, 0, 0);
    text_layout(&b, &layout);
    b.width = layout.lines.data[0].width;
    for ( int i = 0; i < 200; ++i ) {
        f64 s = 1 + i*0.0173;
        TextBlock scaled = b;
        scaled.width *= s;
        scaled.style.size *= s;
        text_layout(&scaled, &layout);
        EXPECT_TRUE( layout.lines.count == 1 );
    }

    b = test_text_block(milton, "aa bb", "Carlito", 20, 200, 0, 0);
    b.style.align = TextAlign_RIGHT;
    text_layout(&b, &layout);
    EXPECT_TRUE( fabs(text_caret_x(&layout, 5) - b.width) < 1 );
    b.style.align = TextAlign_CENTER;
    text_layout(&b, &layout);
    EXPECT_TRUE( fabs(text_caret_x(&layout, 5) + text_caret_x(&layout, 0) - b.width) < 1 );

    b = test_text_block(milton, "AVATAR", "Carlito", 1000, 9000, 0, 0);
    text_layout(&b, &layout);
    EXPECT_TRUE( fabs(text_caret_x(&layout, 6)/1024 - 3086.9) < 1 );

    text_layout_free(&layout);

    const char* bad = "a\xff\xe2\x82";
    EXPECT_TRUE( utf8_decode(&bad) == 'a' && utf8_decode(&bad) == 0xFFFD && utf8_decode(&bad) == 0xFFFD && *bad == 0 );
}

static void
test_enter_text_mode(Milton* milton)
{
    MiltonInput input = {};
    input.mode_to_set = MiltonMode::TEXT;
    milton_update_and_render(milton, &input);
}

static void
test_click(Milton* milton, int x, int y)
{
    test_frame(milton, 0, 1, x, y);
    test_frame(milton, MiltonInputFlags_END_STROKE|MiltonInputFlags_CLICKUP, 1, x, y);
}

static void
test_drag(Milton* milton, int x0, int y0, int x1, int y1)
{
    test_frame(milton, 0, 1, x0, y0);
    test_frame(milton, 0, 1, (x0 + x1)/2, (y0 + y1)/2);
    test_frame(milton, MiltonInputFlags_END_STROKE|MiltonInputFlags_CLICKUP, 1, x1, y1);
}

static void
test_type(Milton* milton, const char* str)
{
    for ( const char* c = str; *c; ++c ) {
        SDL_Event e = {};
        e.type = SDL_TEXTINPUT;
        e.text.text[0] = *c;
        EXPECT_TRUE( text_tool_event(milton, &e) );
    }
    test_frame(milton, 0);
}

static void
test_key(Milton* milton, SDL_Keycode key, int mod = 0, int times = 1)
{
    SDL_Event e = {};
    e.type = SDL_KEYDOWN;
    e.key.keysym.sym = key;
    e.key.keysym.mod = (u16)mod;
    for ( int i = 0; i < times; ++i ) {
        text_tool_event(milton, &e);
    }
    test_frame(milton, 0);
}

static b32
test_text_is(TextBlock* b, const char* expected)
{
    char* str = b ? text_to_utf8(b->chars, b->num_chars) : NULL;
    b32 ok = str && strcmp(str, expected) == 0;
    if ( !ok ) {
        fprintf(stderr, "Got '%s', expected '%s'\n", str ? str : "no text", expected);
    }
    if ( str ) {
        mlt_free(str, "Text");
    }
    return ok;
}

static v2i
test_text_point(Milton* milton, TextBlock* b, f64 x, f64 y)
{
    TextTransform t = text_transform(b, milton->view, milton->view->scale);
    TextLayout layout = {};
    text_layout(b, &layout);
    v2d p = text_to_raster(&t, v2d{ x*b->width, y*layout.height });
    text_layout_free(&layout);
    return v2i{ (i32)round(p.x), (i32)round(p.y) };
}

void
test_text_tool(Milton* milton)
{
    TestImage image = {};
    TextTool* tool = milton->text_tool;
    Layer* layer = test_new_canvas(milton);
    test_enter_text_mode(milton);
    EXPECT_TRUE( milton->current_mode == MiltonMode::TEXT );

    test_drag(milton, 420, 120, 620, 180);
    Layer* text = layer->next;
    EXPECT_TRUE( text && text->text && tool->is_typing );
    EXPECT_TRUE( text->text->width == 200*1024 );
    test_type(milton, "Hello wrld this wraps");
    EXPECT_TRUE( test_text_is(text->text, "Hello wrld this wraps") );
    TextLayout layout = {};
    text_layout(text->text, &layout);
    EXPECT_TRUE( layout.lines.count > 1 );
    EXPECT_TRUE( test_render_all(milton, &image, 0) );
    int num_painted = 0;
    for ( int i = 0; i < image.w*image.h; ++i ) {
        num_painted += image.pixels[4*i + 3] != 0;
    }
    EXPECT_TRUE( num_painted > 500 );

    test_key(milton, SDLK_HOME, KMOD_LCTRL);
    test_key(milton, SDLK_RIGHT, KMOD_LCTRL);
    test_key(milton, SDLK_RIGHT);
    test_type(milton, "o");
    EXPECT_TRUE( test_text_is(text->text, "Hello world this wraps") );
    test_key(milton, SDLK_LEFT, KMOD_LCTRL);
    test_key(milton, SDLK_RIGHT, KMOD_LCTRL|KMOD_LSHIFT);
    test_type(milton, "x");
    EXPECT_TRUE( test_text_is(text->text, "Hello xthis wraps") );
    test_key(milton, SDLK_z, KMOD_LCTRL);
    EXPECT_TRUE( test_text_is(text->text, "Hello world this wraps") );
    test_key(milton, SDLK_y, KMOD_LCTRL);
    EXPECT_TRUE( test_text_is(text->text, "Hello xthis wraps") );
    test_key(milton, SDLK_BACKSPACE);
    test_key(milton, SDLK_DELETE, KMOD_LCTRL);
    EXPECT_TRUE( test_text_is(text->text, "Hello wraps") );
    test_key(milton, SDLK_END);
    test_key(milton, SDLK_RETURN);
    test_type(milton, "abc");
    test_key(milton, SDLK_UP);
    test_key(milton, SDLK_DOWN);
    test_type(milton, "d");
    EXPECT_TRUE( test_text_is(text->text, "Hello wraps\nabcd") );
    test_key(milton, SDLK_LEFT, 0, 100);
    test_key(milton, SDLK_BACKSPACE);
    test_key(milton, SDLK_RIGHT, 0, 100);
    test_key(milton, SDLK_DELETE);
    EXPECT_TRUE( test_text_is(text->text, "Hello wraps\nabcd") );

    test_key(milton, SDLK_ESCAPE);
    EXPECT_TRUE( !tool->is_typing && text->text != &tool->block );
    EXPECT_TRUE( milton->canvas->working_layer == layer );
    EXPECT_TRUE( milton->current_mode == MiltonMode::TEXT );
    EXPECT_TRUE( test_text_is(text->text, "Hello wraps\nabcd") );

    text_layout(text->text, &layout);
    v2i p = test_text_point(milton, text->text, (text_caret_x(&layout, 14) + 100)/text->text->width, 0.8);
    test_click(milton, p.x, p.y);
    EXPECT_TRUE( tool->is_typing && milton->canvas->working_layer == text );
    test_type(milton, "-");
    EXPECT_TRUE( test_text_is(text->text, "Hello wraps\nab-cd") );
    test_click(milton, 100, 500);
    EXPECT_TRUE( !tool->is_typing && milton->canvas->working_layer == layer );
    EXPECT_TRUE( layer::number_of_layers(layer) == 2 );

    test_click(milton, 100, 500);
    EXPECT_TRUE( layer::number_of_layers(layer) == 3 && tool->is_typing );
    test_key(milton, SDLK_ESCAPE);
    EXPECT_TRUE( layer::number_of_layers(layer) == 2 && milton->canvas->working_layer == layer );

    test_set_view(milton, 700, 0.4f);
    milton_set_working_layer(milton, text);
    TextBlock start = *text->text;
    v2i left = test_text_point(milton, text->text, 0, 0.5);
    v2i right = test_text_point(milton, text->text, 1, 0.5);
    v2i to = test_text_point(milton, text->text, 1.5, 0.5);
    test_drag(milton, right.x, right.y, to.x, to.y);
    EXPECT_TRUE( fabs(text->text->width/start.width - 1.5) < 0.01 );
    EXPECT_TRUE( text->text->position == start.position );

    start = *text->text;
    v2i far_corner = test_text_point(milton, text->text, 1, 1);
    v2i corner = test_text_point(milton, text->text, 0, 0);
    to = test_text_point(milton, text->text, 0.5, 0.5);
    test_drag(milton, corner.x, corner.y, to.x, to.y);
    EXPECT_TRUE( fabs(text->text->style.size/start.style.size - 0.5) < 0.02 );
    EXPECT_TRUE( fabs(text->text->width/start.width - 0.5) < 0.02 );
    v2i corner_after = test_text_point(milton, text->text, 1, 1);
    EXPECT_TRUE( abs(corner_after.x - far_corner.x) <= 1 && abs(corner_after.y - far_corner.y) <= 1 );

    start = *text->text;
    left = test_text_point(milton, text->text, 0, 0.5);
    right = test_text_point(milton, text->text, 1, 0.5);
    to = test_text_point(milton, text->text, 0.25, 0.5);
    test_drag(milton, left.x, left.y, to.x, to.y);
    corner_after = test_text_point(milton, text->text, 1, 0.5);
    EXPECT_TRUE( text->text->width < start.width );
    EXPECT_TRUE( abs(corner_after.x - right.x) <= 1 && abs(corner_after.y - right.y) <= 1 );

    start = *text->text;
    v2i top = test_text_point(milton, text->text, 0.5, 0);
    corner = test_text_point(milton, text->text, 0, 0);
    v2i below = test_text_point(milton, text->text, 0, 1);
    f64 up_x = (corner.x - below.x)/hypot(corner.x - below.x, corner.y - below.y);
    f64 up_y = (corner.y - below.y)/hypot(corner.x - below.x, corner.y - below.y);
    top.x += (i32)round(4*up_x);
    top.y += (i32)round(4*up_y);
    test_drag(milton, top.x, top.y, top.x + 37, top.y - 21);
    corner_after = test_text_point(milton, text->text, 0, 0);
    EXPECT_TRUE( abs(corner_after.x - corner.x - 37) <= 1 && abs(corner_after.y - corner.y + 21) <= 1 );
    EXPECT_TRUE( text->text->width == start.width && text->text->style.size == start.style.size );

    TextStyle style = text_tool_get_style(milton);
    f64 old_size = text->text->style.size;
    EXPECT_TRUE( fabs(style.size*milton->view->scale/old_size - 1) < 1e-9 );
    style.flags = TextFlags_BOLD;
    tool->panel_is_active = true;
    text_tool_set_style(milton, &style);
    test_frame(milton, 0);
    EXPECT_TRUE( tool->layer == text && text->text->style.size == old_size );
    style.size *= 2;
    text_tool_set_style(milton, &style);
    tool->panel_is_active = false;
    test_frame(milton, 0);
    EXPECT_TRUE( tool->layer == NULL && text->text->style.flags == TextFlags_BOLD );
    EXPECT_TRUE( fabs(text->text->style.size/old_size - 2) < 1e-9 );
    EXPECT_TRUE( tool->style.flags == TextFlags_BOLD );

    v3f old_hsv = milton->gui->picker.data.hsv;
    milton->gui->picker.data.hsv = v3f{ 0.33f, 1, 1 };
    test_frame(milton, 0);
    v3f rgb = gui_get_picker_rgb(milton->gui);
    EXPECT_TRUE( text->text->style.color.rgb == rgb );
    milton->gui->picker.data.hsv = old_hsv;
    milton_set_working_layer(milton, layer);
    test_frame(milton, 0);
    EXPECT_TRUE( text->text->style.color.rgb == rgb );

    milton_set_working_layer(milton, layer);
    test_drag(milton, 50, 500, 250, 540);
    test_type(milton, "upright");
    TextBlock* upright = milton->canvas->working_layer->text;
    corner = test_text_point(milton, upright, 0, 0);
    corner_after = test_text_point(milton, upright, 1, 0);
    EXPECT_TRUE( corner.x == 50 && corner.y == 500 && corner_after.x == 250 && corner_after.y == 500 );

    milton_delete_working_layer(milton);
    test_frame(milton, 0);
    EXPECT_TRUE( !tool->is_typing && layer::number_of_layers(layer) == 2 );

    milton_set_working_layer(milton, layer);
    test_drag(milton, 50, 500, 250, 540);
    test_type(milton, "x");
    milton_enter_mode(milton, MiltonMode::PEN);
    EXPECT_TRUE( !tool->is_typing && milton->canvas->working_layer == layer );
    EXPECT_TRUE( layer::number_of_layers(layer) == 3 );
    test_drag(milton, 300, 300, 400, 320);
    EXPECT_TRUE( layer->strokes.count == 1 );
    milton_set_working_layer(milton, text);
    test_drag(milton, 300, 300, 400, 320);
    EXPECT_TRUE( text->strokes.count == 0 && milton->text_tool->hint_until_ms > 0 );

    milton_fit_working_layer(milton);
    corner = test_text_point(milton, text->text, 0, 0);
    EXPECT_TRUE( corner.x >= 0 && corner.x < TEST_WIDTH && corner.y >= 0 && corner.y < TEST_HEIGHT );

    // The canvas is freed before the last frame is drawn
    milton_enter_mode(milton, MiltonMode::TEXT);
    milton_reset_canvas(milton);
    EXPECT_TRUE( text_tool_selected_layer(milton) == NULL );
    milton_enter_mode(milton, MiltonMode::PEN);

    text_layout_free(&layout);
    mlt_free(image.pixels, "Bitmap");
}

void
test_text_undo(Milton* milton)
{
    CanvasState* canvas = NULL;
    Layer* layer = test_new_canvas(milton);
    canvas = milton->canvas;
    auto undo = [&]() { test_frame(milton, MiltonInputFlags_UNDO); };
    auto redo = [&]() { test_frame(milton, MiltonInputFlags_REDO); };

    test_drag(milton, 300, 300, 400, 320);
    test_enter_text_mode(milton);
    test_drag(milton, 420, 120, 620, 180);
    Layer* text = layer->next;
    test_type(milton, "first");
    undo();
    EXPECT_TRUE( text->text->num_chars == 0 );
    redo();
    EXPECT_TRUE( test_text_is(text->text, "first") );
    test_key(milton, SDLK_ESCAPE);
    EXPECT_TRUE( canvas->history.count == 2 );

    milton_set_working_layer(milton, text);
    v2i right = test_text_point(milton, text->text, 1, 0.5);
    test_drag(milton, right.x, right.y, right.x + 100, right.y);
    EXPECT_TRUE( text->text->width == 300*1024 );
    v2i p = test_text_point(milton, text->text, 0.9, 0.5);
    test_click(milton, p.x, p.y);
    test_type(milton, " second");
    test_key(milton, SDLK_ESCAPE);
    EXPECT_TRUE( canvas->history.count == 4 );

    undo();
    EXPECT_TRUE( test_text_is(text->text, "first") && text->text->width == 300*1024 );
    undo();
    EXPECT_TRUE( text->text->width == 200*1024 );
    undo();
    EXPECT_TRUE( layer->next == NULL && canvas->working_layer == layer );
    undo();
    EXPECT_TRUE( layer->strokes.count == 0 && canvas->history.count == 0 );
    undo();
    for ( int i = 0; i < 4; ++i ) {
        redo();
    }
    EXPECT_TRUE( layer->strokes.count == 1 && layer->next == text && text->prev == layer );
    EXPECT_TRUE( test_text_is(text->text, "first second") && text->text->width == 300*1024 );

    milton_new_layer(milton);
    Layer* top = canvas->working_layer;
    p = test_text_point(milton, text->text, 0.1, 0.5);
    test_click(milton, p.x, p.y);
    test_key(milton, SDLK_a, KMOD_LCTRL);
    test_key(milton, SDLK_DELETE);
    test_key(milton, SDLK_ESCAPE);
    EXPECT_TRUE( layer->next == top && top->prev == layer && canvas->working_layer == top );
    undo();
    EXPECT_TRUE( layer->next == text && text->next == top && top->prev == text );
    EXPECT_TRUE( test_text_is(text->text, "first second") );

    PATH_CHAR* previous_path = milton->persist->mlt_file_path;
    milton->persist->mlt_file_path = TO_PATH_STR("TEST_text_undo.mlt");
    milton_save(milton);
    milton->persist->mlt_file_path = previous_path;
    EXPECT_TRUE( canvas->history.count == 4 );

    milton_set_working_layer(milton, text);
    milton_delete_working_layer(milton);
    undo();
    EXPECT_TRUE( canvas->history.count == 0 && layer->strokes.count == 0 && canvas->text_undo.count == 0 );

    layer = test_new_canvas(milton);
    EXPECT_TRUE( milton->current_mode == MiltonMode::TEXT );
    test_drag(milton, 420, 120, 620, 180);
    test_type(milton, "x");
    test_key(milton, SDLK_ESCAPE);
    text = layer->next;
    milton_set_working_layer(milton, text);
    right = test_text_point(milton, text->text, 1, 0.5);
    test_frame(milton, 0, 1, right.x, right.y);
    test_frame(milton, 0, 1, right.x + 60, right.y);
    EXPECT_TRUE( text->text->width == 260*1024 );
    undo();
    EXPECT_TRUE( text->text->width == 200*1024 );
    test_frame(milton, MiltonInputFlags_END_STROKE|MiltonInputFlags_CLICKUP, 1, right.x + 80, right.y);
    EXPECT_TRUE( text->text->width == 200*1024 && milton->text_tool->drag == TextDrag_NONE );
    EXPECT_TRUE( layer::number_of_layers(layer) == 2 );
    milton_enter_mode(milton, MiltonMode::PEN);
}

static TextBlock
test_screen_text(Milton* milton, const char* str, const char* font, f64 size, f64 x, f64 y, f64 width)
{
    TextBlock b = test_text_block(milton, str, font, size, width, 0, 0);
    b.position = raster_to_canvas_exact(milton->view, v2d{ x, y });
    b.angle = milton->view->angle;
    b.width = width*milton->view->scale;
    b.style.size = size*milton->view->scale;
    return b;
}

void
test_svg_text(Milton* milton)
{
    DArray<char> svg = {};
    SvgExportStats stats = {};
    SvgExportOptions options = {};

    Layer* layer = test_new_canvas(milton);
    test_set_view(milton, 1500, 0.5f);
    TextBlock b = test_screen_text(milton, "A <b> & \"c\" wraps here\n\nend", "Don't & Do", 20, 100, 100, 120);
    b.style.flags = TextFlags_BOLD|TextFlags_ITALIC;
    b.style.align = TextAlign_CENTER;
    b.style.color = v4f{ 1, 0.5f, 0, 0.25f };
    test_add_text(milton, layer, b);
    TextLayout layout = {};
    text_layout(&b, &layout);

    EXPECT_TRUE( svg_build(milton, options, &svg, &stats) );
    EXPECT_TRUE( stats.num_texts == 1 && stats.num_strokes == 0 );
    EXPECT_TRUE( count_matches(&svg, "<text ") == 1 && count_matches(&svg, "<path") == 0 );
    EXPECT_TRUE( count_matches(&svg, "sodipodi:role=\"line\"") == layout.lines.count );
    EXPECT_TRUE( count_matches(&svg, "font-family=\"'Don\\&apos;t &amp; Do', sans-serif\"") == 1
                 || count_matches(&svg, "font-family=\"'Don\\'t &amp; Do', sans-serif\"") == 1 );
    EXPECT_TRUE( count_matches(&svg, "font-size=\"20\"") == 1 );
    EXPECT_TRUE( count_matches(&svg, "font-weight=\"bold\" font-style=\"italic\" text-anchor=\"middle\"") == 1 );
    EXPECT_TRUE( count_matches(&svg, "x=\"60\"") == layout.lines.count );
    EXPECT_TRUE( count_matches(&svg, "fill=\"#ff8000\" fill-opacity=\".25\"") == 1 );
    EXPECT_TRUE( count_matches(&svg, "A &lt;b&gt; &amp;") + count_matches(&svg, "A &lt;b> &amp;") == 1 );
    EXPECT_TRUE( count_matches(&svg, "rotate(") == 0 );

    reset(&svg);
    options.text_as_outlines = true;
    EXPECT_TRUE( svg_build(milton, options, &svg, &stats) );
    EXPECT_TRUE( count_matches(&svg, "<text") == 0 && count_matches(&svg, "<path") == 1 );
    EXPECT_TRUE( count_matches(&svg, "sodipodi") == 0 );

    b.style.color.a = 0;
    test_add_text(milton, layer, b);
    EXPECT_TRUE( !svg_build(milton, options, &svg, &stats) );
    text_layout_free(&layout);

    layer = test_new_canvas(milton);
    test_set_view(milton, 1500, 0.5f);
    for ( int i = 0; i < 2; ++i ) {
        v2l p = raster_to_canvas_exact(milton->view, i ? v2d{ 795, 595 } : v2d{ 5, 5 });
        f64 x = p.x/1024.0;
        f64 y = p.y/1024.0;
        test_add_line(milton, layer, x, y, x, y, 4.99*1500/1024, k_red);
    }
    const char* fonts[] = { "Carlito", "Arial", "Georgia", "Times New Roman", "Consolas", "Segoe UI" };
    for ( int i = 0; i < 6; ++i ) {
        b = test_screen_text(milton, "AVATAR Tomorrow, the quick brown fox: ffi fl \xc3\xa9\xc3\xb1 jumps  over. Yes!",
                             fonts[i], 14 + 3*i, 40 + (i%3)*250, 40 + (i/3)*190, 220);
        b.style.align = i%3;
        b.style.flags = i%4;
        b.style.line_spacing = i == 4 ? 1.5f : 1.0f;
        milton_new_layer(milton);
        test_add_text(milton, milton->canvas->working_layer, b);
    }
    b = test_screen_text(milton, "Rotated, see-through and big", "Georgia", 48, 120, 470, 560);
    b.angle -= 0.15f;
    b.style.color = v4f{ 0.8f, 0, 0.2f, 0.5f };
    milton_new_layer(milton);
    test_add_text(milton, milton->canvas->working_layer, b);

    TestImage image = {};
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    stbi_write_png("TEST_text_scene.png", image.w, image.h, 4, image.pixels, 0);
    mlt_free(image.pixels, "Bitmap");
    for ( int i = 0; i < 2; ++i ) {
        options.text_as_outlines = i;
        options.background = true;
        EXPECT_TRUE( svg_export_to_file(milton, options, i ? TO_PATH_STR("TEST_text_scene_outlines.svg")
                                                           : TO_PATH_STR("TEST_text_scene_text.svg")) );
    }
    release(&svg);
}

void
test_settings_conversion()
{
    MiltonSettings current = {};
    set_default_bindings(&current.bindings);
    PATH_CHAR fname[MAX_PATH] = TO_PATH_STR("user_settings.bin");
    platform_fname_at_config(fname, MAX_PATH);

    for ( int num_missing = 1; num_missing <= 3; ++num_missing ) {
        MiltonSettings old = {};
        old.peek_out_increment = 3;
        int n = 0;
        for ( int i = 0; i < Action_COUNT_WITH_RELEASE; ++i ) {
            Binding b = current.bindings.bindings[i];
            if ( i > Action_MODE_TEXT - num_missing && i <= Action_MODE_TEXT ) {
                continue;
            }
            if ( b.action > Action_MODE_TEXT ) {
                b.action = (BindableAction)(b.action - num_missing);
            }
            old.bindings.bindings[n++] = b;
        }
        old.bindings.bindings[Action_MODE_PEN].bound_key = 't';
        u16 size = (u16)(sizeof(old) - num_missing*sizeof(Binding));
        FILE* fd = platform_fopen(fname, TO_PATH_STR("wb"));
        fwrite(&size, sizeof(size), 1, fd);
        fwrite(&old, size, 1, fd);
        fclose(fd);

        MiltonSettings loaded = {};
        EXPECT_TRUE( milton_settings_load(&loaded) );
        EXPECT_TRUE( loaded.peek_out_increment == 3 );
        for ( int i = 0; i < Action_COUNT_WITH_RELEASE; ++i ) {
            Binding a = loaded.bindings.bindings[i];
            Binding b = current.bindings.bindings[i];
            i8 expected_key = i == Action_MODE_PEN ? 't' : i == Action_MODE_TEXT ? (i8)Binding::UNBOUND : b.bound_key;
            EXPECT_TRUE( a.action == b.action && a.bound_key == expected_key && a.modifiers == b.modifiers );
        }
    }
    platform_delete_file_at_config(TO_PATH_STR("user_settings.bin"), DeleteErrorTolerance_OK_NOT_EXIST);
}

static u32
test_file_version(PATH_CHAR* path)
{
    u32 header[2] = {};
    FILE* fd = platform_fopen(path, TO_PATH_STR("rb"));
    if ( fd ) {
        fread(header, sizeof(u32), 2, fd);
        fclose(fd);
    }
    return header[1];
}

void
test_text_save_load(Milton* milton)
{
    PATH_CHAR* path = TO_PATH_STR("TEST_text.mlt");
    PATH_CHAR* previous_path = milton->persist->mlt_file_path;

    Layer* layer = test_new_canvas(milton);
    milton->persist->mlt_file_path = path;
    test_add_line(milton, layer, -20, 0, 20, 0, 5, k_red);
    milton_save(milton);
    EXPECT_TRUE( test_file_version(path) == 10 );

    milton_new_layer(milton);
    TextBlock b = test_text_block(milton, "Hello\n w\xc3\xb6rld \xf0\x9f\x98\x80", "Arial", 33.3, 250, 12, -7);
    b.angle = 0.25f;
    b.style.flags = TextFlags_BOLD|TextFlags_ITALIC;
    b.style.align = TextAlign_CENTER;
    b.style.line_spacing = 1.5f;
    b.style.color = v4f{ 0.1f, 0.2f, 0.3f, 0.4f };
    test_add_text(milton, layer->next, b);
    milton_new_layer(milton);
    test_add_line(milton, layer->next->next, -20, 0, 20, 0, 5, k_blue);
    milton_save(milton);
    EXPECT_TRUE( test_file_version(path) == 11 );

    TextBlock expected = b;
    expected.chars = (u32*)mlt_calloc((size_t)b.num_chars, sizeof(u32), "Text");
    memcpy(expected.chars, b.chars, (size_t)b.num_chars*sizeof(u32));

    milton_load(milton);
    layer = milton->canvas->root_layer;
    EXPECT_TRUE( layer::number_of_layers(layer) == 3 );
    EXPECT_TRUE( layer->text == NULL && layer->next->next->text == NULL );
    EXPECT_TRUE( layer->next->text && text_is_equal(layer->next->text, &expected) );
    EXPECT_TRUE( layer::count_strokes(layer) == 2 );
    EXPECT_TRUE( milton->canvas->history.count == 2 );

    milton_set_working_layer(milton, layer->next);
    milton_delete_working_layer(milton);
    milton_save(milton);
    EXPECT_TRUE( test_file_version(path) == 10 );

    mlt_free(expected.chars, "Text");
    milton->persist->mlt_file_path = previous_path;
}

void
test_fonts()
{
    TextFont* bundled = text_get_font("Carlito", 0);
    TextFont* missing = text_get_font("No such font", TextFlags_BOLD);
    EXPECT_TRUE( !bundled->is_missing );
    EXPECT_TRUE( missing->is_missing && missing->ascent == bundled->ascent );
    EXPECT_TRUE( text_get_font("No such font", TextFlags_BOLD) == missing );

    char** names = NULL;
    i32 num_names = platform_list_fonts(&names);
    for ( i32 i = 0; i < num_names; i += max(num_names/10, 1) ) {
        EXPECT_TRUE( !text_get_font(names[i], 0)->is_missing );
    }
}

void
test_text_drawing(Milton* milton)
{
    TestImage image = {};
    int cx = TEST_WIDTH/2;
    int cy = TEST_HEIGHT/2;

    Layer* layer = test_new_canvas(milton);
    TextBlock b = test_text_block(milton, "I", "Carlito", 400, 380, 0, 0);
    TextLayout layout = {};
    text_layout(&b, &layout);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBox(&layout.font->info, stbtt_FindGlyphIndex(&layout.font->info, 'I'), &x0, &y0, &x1, &y1);
    f64 unit = layout.font->unit * b.style.size;
    b.position = v2l{ (i64)(-(x0 + x1)/2*unit), (i64)((y0 + y1)/2*unit - layout.lines.data[0].baseline) };
    text_layout_free(&layout);
    f64 stem = (x1 - x0)*unit/1024;

    b.style.color = v4f{ 1, 0, 0, 1 };
    test_add_text(milton, layer, b);
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx, cy), 255, 0, 0, 255) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx + (int)(stem/2) - 2, cy), 255, 0, 0, 255) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx + (int)(stem/2) + 3, cy), 255, 255, 255, 255) );

    EXPECT_TRUE( test_render(milton, &image, 3, cx - 50, cy - 50, 100, 100, 0) );
    EXPECT_TRUE( is_color(test_pixel(&image, 150, 150), 255, 0, 0, 255) );
    EXPECT_TRUE( test_pixel(&image, 150 + (int)(1.5*stem) + 4, 150).w == 0 );

    b.style.color.a = 0.5f;
    test_add_text(milton, layer, b);
    EXPECT_TRUE( test_render_all(milton, &image, 0) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx, cy), 255, 0, 0, 127) );

    b.style.color.a = 1;
    test_add_text(milton, layer, b);
    test_set_view(milton, MINIMUM_SCALE, 0.3f);
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    EXPECT_TRUE( is_color(test_pixel(&image, 5, 5), 255, 0, 0, 255) );
    test_set_view(milton, VIEW_SCALE_LIMIT, 0);
    EXPECT_TRUE( test_render_all(milton, &image, 1) );

    test_set_view(milton, 1024, 0);
    milton_new_layer(milton);
    test_add_line(milton, layer->next, -20, 0, 20, 0, 10, k_green);
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx, cy), 0, 255, 0, 255) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx, cy + 40), 255, 0, 0, 255) );
    test_add_blur(milton, layer, 10);
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    v4i edge = test_pixel(&image, cx + (int)(stem/2) + 3, cy + 60);
    EXPECT_TRUE( edge.y > 60 && edge.y < 240 );
    layer->flags &= ~LayerFlags_VISIBLE;
    EXPECT_TRUE( test_render_all(milton, &image, 1) );
    EXPECT_TRUE( is_color(test_pixel(&image, cx, cy + 40), 255, 255, 255, 255) );

    mlt_free(image.pixels, "Bitmap");
}

extern "C" int
main()
{
    setvbuf(stdout, NULL, _IONBF, 0);

    RUN_TEST( test_save_load() );
    RUN_TEST( test_simplify() );
    RUN_TEST( test_image_files() );
    RUN_TEST( test_svg_fitting() );
    RUN_TEST( test_settings_conversion() );

    Milton* milton = init_drawing_tests();
    if ( milton ) {
        RUN_TEST( test_eraser_and_transparency(milton) );
        RUN_TEST( test_render_framing(milton) );
        RUN_TEST( test_many_strokes(milton) );
        RUN_TEST( test_depth_wrap(milton) );
        RUN_TEST( test_blur(milton) );
        RUN_TEST( test_drawing(milton) );
        RUN_TEST( test_text_layout(milton) );
        RUN_TEST( test_fonts() );
        RUN_TEST( test_text_drawing(milton) );
        RUN_TEST( test_text_save_load(milton) );
        RUN_TEST( test_text_tool(milton) );
        RUN_TEST( test_text_undo(milton) );
        RUN_TEST( test_svg_export(milton) );
        RUN_TEST( test_svg_scenes(milton) );
        RUN_TEST( test_svg_text(milton) );
        RUN_TEST( test_async_save(milton) );
        SDL_UnlockMutex(milton->canvas_mutex);
        milton_kill_save_thread(milton);
    }
    else {
        printf("No OpenGL. Skipped the tests that draw.\n");
    }

    if ( g_num_failed_tests == 0 ) {
        printf("All tests passed.\n");
    }
    else {
        printf("%d tests failed.\n", g_num_failed_tests);
    }
    return g_num_failed_tests == 0 ? 0 : 1;
}
