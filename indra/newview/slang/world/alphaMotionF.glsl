// SPDX-License-Identifier: GPL-3.0-or-later
// The display program renames the fixed surface's main and mask call.
// Only this program uses early tests. Its depth writes are disabled.
layout(early_fragment_tests) in;
in vec4 motionPrevious;
uniform vec2 motionSize;
uniform uint motionKey;

int alpha_stochastic_mask(float a);
void alpha_motion_surface();

int alpha_motion_mask(float a)
{
    int coverage = alpha_stochastic_mask(a);
    if (a > 0.0)
    {
        collectMotion_0(gl_FragCoord.xy, motionPrevious, motionSize, motionKey);
    }
    return coverage;
}

void main()
{
    alpha_motion_surface();
}
