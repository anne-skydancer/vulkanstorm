// SPDX-License-Identifier: GPL-3.0-or-later
// Only the total-opacity program renames its fixed vertex main. Keep its
// projection and varyings exactly as supplied, adding one smooth varying.
/*[EXTRA_CODE_HERE]*/
#undef main
void alpha_motion_surface();
invariant gl_Position;
in vec3 position;
out vec4 motionPrevious;
uniform int motionValid;
uniform mat4 motionModelView;
uniform mat4 motionProjection;

#ifdef HAS_SKIN
in vec4 weight4;
uniform mat3x4 motionPalette[MAX_JOINTS_PER_MESH_OBJECT];
#endif

void main()
{
    alpha_motion_surface();
    motionPrevious = vec4(0.0);
    if (motionValid == 0) return;

    mat4 transform = motionModelView;
#ifdef HAS_SKIN
    // Same four packed influences and matrix convention as objectSkinV.
    // A bad index must never access the tail of a prior avatar's upload.
    vec4 weights = fract(weight4);
    float sum = weights.x + weights.y + weights.z + weights.w;
    if (!(sum > 0.0) || !all(greaterThanEqual(weight4, vec4(0.0))) ||
        !all(lessThan(weight4, vec4(float(motionValid)))))
    {
        motionPrevious = vec4(uintBitsToFloat(0x7fc00000u));
        return;
    }
    weights *= 1.0 / sum;
    ivec4 joints = ivec4(floor(weight4));
    mat3x4 skin = motionPalette[joints.x] * weights.x;
    skin += motionPalette[joints.y] * weights.y;
    skin += motionPalette[joints.z] * weights.z;
    skin += motionPalette[joints.w] * weights.w;
    transform *= mat4(vec4(skin[0].xyz, 0), vec4(skin[1].xyz, 0),
                      vec4(skin[2].xyz, 0), vec4(skin[0].w, skin[1].w, skin[2].w, 1));
#endif
    motionPrevious = motionProjection * (transform * vec4(position, 1));
}
