// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

uniform vec4 u_color;

#ifdef TEXT_FROM_COVERAGE
uniform sampler2D u_canvas;
uniform vec2 u_screen_size;
#endif

void
main()
{
    out_color = u_color;
#ifdef TEXT_FROM_COVERAGE
    out_color *= texture(u_canvas, gl_FragCoord.xy / u_screen_size).a;
#endif
}
