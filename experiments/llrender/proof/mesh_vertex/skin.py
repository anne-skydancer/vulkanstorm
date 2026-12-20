# SPDX-License-Identifier: GPL-3.0-or-later
"""Pinned rigged-vertex references and synthetic LLVolume weight/palette inputs."""

import re
import subprocess

import numpy as np

from oracle import FIRESTORM, PIN as VULKANSTORM, ROOT


SHADERS = "indra/newview/app_settings/shaders/class1"
JOINTS = 110  # LL_MAX_JOINTS_PER_MESH_OBJECT in llcharacter/lljoint.h
OFFSET = 3  # In vec4s, as for skin_palette_offset in the viewer.
BINDING = 6


def palette():
    """Nonidentity, non-axis-aligned poses in updateSkinInfoMatrixPalette order."""
    data = np.empty((OFFSET + 3 * JOINTS, 4), dtype=np.float32)
    data[:OFFSET] = -17  # Detect accidentally reading from the start of the SSBO.
    for j, cols in enumerate(data[OFFSET:].reshape(JOINTS, 3, 4)):
        # Rz(a) Ry(b). The viewer stores columns with one translation
        # component in each w. Translation is in region coordinates.
        a = 0.19 * (j + 1)
        b = 0.65 * np.sin(0.13 * (j + 1))
        ca, sa, cb, sb = np.cos(a), np.sin(a), np.cos(b), np.sin(b)
        cols[0] = (ca * cb, sa * cb, -sb, 128.0 + 0.35 * sa)
        cols[1] = (-sa, ca, 0.0, 64.0 + 0.35 * ca)
        cols[2] = (ca * sb, sa * sb, cb, 3576.0 + 1.8 * j / JOINTS)
    return data


def weights(count):
    """Pack one to four LLVolume influences, including joint 109 and both clamps."""
    row = np.arange(count)[:, None]
    lane = np.arange(4)[None, :]
    active = lane <= (row % 4)
    joint = (JOINTS - 1 + row * 13 + lane * 17) % JOINTS
    mass = np.where(active, 1 + (row * 23 + lane * 31) % 97, 0.0)
    mass[3::16, 0] = 0.01  # A nonzero influence below the viewer's minimum.
    encoded = np.rint(mass / mass.sum(axis=1, keepdims=True) * 65535)
    fraction = np.clip(encoded.astype(np.float32) / np.float32(65535), 0.001, 0.999)
    return np.where(active, joint.astype(np.float32) + fraction, np.float32(0))


def reference(firestorm=False):
    """Return GLSL declarations, without a version or entry point.

    The palette transport is shared for identical bytes on the three paths.
    Firestorm's uniform mat3x4 array becomes an SSBO at the same byte offset
    as the viewer's packed columns. Extract only the active SSBO branch on
    Vulkanstorm. Preserve the two callers' different treatment of eye.w.
    """
    revision = FIRESTORM if firestorm else VULKANSTORM

    def source(name):
        return subprocess.check_output(
            ["git", "show", f"{revision}:{SHADERS}/{name}.glsl"],
            cwd=ROOT, text=True, encoding="utf-8")

    obj = source("avatar/objectSkinV")
    pbr = source("deferred/pbropaqueV").split("void main()", 1)[1]
    shadow = source("deferred/shadowSkinnedV").split("void main()", 1)[1]
    method = obj.split("mat4 getObjectSkinnedTransform()", 1)[1]
    method = method[:method.index("return ret;") + len("return ret;")]
    if firestorm:
        storage = f"vec4 prefix[{OFFSET}]; mat3x4 matrixPalette[];"
    else:
        storage = "vec4 skin_matrices[];"
        method = method.replace("if (skin_palette_offset >= 0)\n    {", "")

    # Capture raw transformed directions before normalize() and the material
    # texture-space transform. Bind shape is already applied to the attributes.
    position, directions = re.findall(r"#ifdef HAS_SKIN\s+(.*?)#else", pbr, re.S)
    shadow = shadow[shadow.index("{") + 1:shadow.index("gl_Position = pos;")]
    position = position.replace("gl_Position", "clip")
    return f"""
#define MAX_JOINTS_PER_MESH_OBJECT {JOINTS}
layout(std430, column_major, binding = {BINDING}) readonly buffer SkinPaletteBuffer
{{
    {storage}
}};
const int skin_palette_offset = {OFFSET};
mat4 getObjectSkinnedTransform(vec4 weight4)
{method}
}}
#undef MAX_JOINTS_PER_MESH_OBJECT

void skinVertex(vec3 position, vec3 normal, vec4 tangent, vec4 weight4,
                mat4 modelview_matrix, mat4 projection_matrix,
                out vec3 vary_position, out vec3 outNormal,
                out vec4 outTangent, out vec4 clip)
{{
    {position.replace("getObjectSkinnedTransform()", "getObjectSkinnedTransform(weight4)")}
    {directions}
    outNormal = n;
    outTangent = vec4(t, tangent.w);
}}

vec4 skinShadow(vec3 position, vec4 weight4,
                mat4 modelview_matrix, mat4 projection_matrix)
{{
    {shadow.replace("getObjectSkinnedTransform()", "getObjectSkinnedTransform(weight4)")}
    return pos;
}}
"""
