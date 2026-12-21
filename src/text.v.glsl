// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

in vec2 a_position;

uniform vec2 u_offset;
uniform vec2 u_screen_size;

void
main()
{
    vec2 p = (a_position + u_offset) / u_screen_size;
    gl_Position = vec4(2.0*p.x - 1.0, 1.0 - 2.0*p.y, 0.0, 1.0);
}
