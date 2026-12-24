# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Equivalence test between C++ cube_face_basis() (llprojectorshadows.cpp) and GLSL
stCubeFacePick() / stCubeFaceNormal() (shadowStochasticUtil.glsl) across all 6 faces,
including orthonormal right-handedness and dominant-axis boundaries."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]
CPP = ROOT / 'indra/newview/llprojectorshadows.cpp'
GLSL = ROOT / 'indra/newview/app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl'


def parse_cpp_basis(text):
    m = re.search(r'void\s+cube_face_basis\s*\([^)]*\)\s*\{(.*?)\n\s*\}', text, re.S)
    assert m, 'cube_face_basis not found in llprojectorshadows.cpp'
    body = m.group(1)
    pat = re.compile(
        r'(?:case\s+(\d+)|default)\s*:\s*'
        r'right\.set\(([^)]+)\);\s*'
        r'up\.set\(([^)]+)\);\s*'
        r'look\.set\(([^)]+)\);'
    )
    faces = {}
    for fm in pat.finditer(body):
        idx = int(fm.group(1)) if fm.group(1) is not None else 0
        def vec(s):
            return tuple(float(x.strip().rstrip('fF')) for x in s.split(','))
        faces[idx] = (vec(fm.group(2)), vec(fm.group(3)), vec(fm.group(4)))
    return faces


def dot3(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def cross3(a, b):
    return (
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    )


def eval_vec3_expr(expr, v):
    x, y, z = v
    env = {'x': x, 'y': y, 'z': z}
    m = re.match(r'vec3\(([^,]+),([^,]+),([^)]+)\)', expr.replace(' ', ''))
    assert m, f'unexpected vec3 expr: {expr}'
    def term(t):
        t = re.sub(r'\b(?:lp|nl)\.', '', t)
        if t.startswith('-'):
            return -env[t[1:]]
        return env[t]
    return (term(m.group(1)), term(m.group(2)), term(m.group(3)))


def parse_glsl_cube_normal(text):
    m = re.search(r'vec3\s+stCubeFaceNormal\s*\([^)]*\)\s*\{(.*?)\n\}', text, re.S)
    assert m, 'stCubeFaceNormal not found in shadowStochasticUtil.glsl'
    body = m.group(1)
    exprs = {}
    for fm in re.finditer(r'if\s*\(\s*face\s*==\s*(\d+)\s*\)\s*return\s*(vec3\([^)]+\));', body):
        exprs[int(fm.group(1))] = fm.group(2)
    tail = re.search(r'\n\s*return\s*(vec3\([^)]+\));', body)
    assert tail, 'default return not found in stCubeFaceNormal'
    exprs[5] = tail.group(1)
    return exprs


def glsl_cube_face_pick(lp):
    x, y, z = lp
    ax, ay, az = abs(x), abs(y), abs(z)
    if az >= ax and az >= ay:
        if z <= 0.0:
            return 0, (x, y, -z)
        return 5, (-x, y, z)
    if ax >= ay:
        if x >= 0.0:
            return 1, (z, y, x)
        return 2, (-z, y, -x)
    if y >= 0.0:
        return 3, (x, z, y)
    return 4, (x, -z, -y)


class CubeFaceBasisEquivalence(unittest.TestCase):
    def test_all_six_faces_orthonormal_and_right_handed(self):
        faces = parse_cpp_basis(CPP.read_text(encoding='utf-8'))
        self.assertEqual(sorted(faces.keys()), [0, 1, 2, 3, 4, 5])
        for face, (r, u, l) in faces.items():
            self.assertAlmostEqual(dot3(r, r), 1.0, msg=f'face {face} right unit')
            self.assertAlmostEqual(dot3(u, u), 1.0, msg=f'face {face} up unit')
            self.assertAlmostEqual(dot3(l, l), 1.0, msg=f'face {face} look unit')
            self.assertAlmostEqual(dot3(r, u), 0.0, msg=f'face {face} r.u == 0')
            self.assertAlmostEqual(dot3(r, l), 0.0, msg=f'face {face} r.l == 0')
            self.assertAlmostEqual(dot3(u, l), 0.0, msg=f'face {face} u.l == 0')
            # OpenGL camera +Z = -look, so right x up must equal -look
            c = cross3(r, u)
            self.assertEqual(c, (-l[0], -l[1], -l[2]), msg=f'face {face} right-handed')

    def test_position_projection_matches_glsl_including_boundaries(self):
        faces = parse_cpp_basis(CPP.read_text(encoding='utf-8'))
        glsl_text = GLSL.read_text(encoding='utf-8')
        # Verify stCubeFacePick handles all 6 faces in source
        m = re.search(r'int\s+stCubeFacePick\s*\([^)]*\)\s*\{(.*?)\n\}', glsl_text, re.S)
        self.assertIsNotNone(m, 'stCubeFacePick missing from shadowStochasticUtil.glsl')
        for f_id in range(6):
            self.assertIn(f'return {f_id};', m.group(1))

        samples = [
            # Interior of all 6 faces
            (0.2, -0.3, -2.5),
            (3.0, 0.4, -0.7),
            (-3.0, -0.4, 0.7),
            (0.5, 4.0, -0.8),
            (-0.5, -4.0, 0.8),
            (-0.2, 0.3, 2.5),
            # Dominant-axis boundaries (|x| == |z|, |y| == |z|, |x| == |y|, corners)
            (1.0, 0.2, -1.0),
            (-1.0, 0.2, -1.0),
            (1.0, 0.2, 1.0),
            (-1.0, -0.2, 1.0),
            (0.2, 1.0, -1.0),
            (0.2, -1.0, 1.0),
            (1.0, 1.0, 0.2),
            (-1.0, 1.0, -0.2),
            (1.0, -1.0, -0.2),
            (-1.0, -1.0, 0.2),
            (1.0, 1.0, -1.0),
            (-1.0, -1.0, 1.0),
        ]
        for lp in samples:
            face, fp_glsl = glsl_cube_face_pick(lp)
            r, u, l = faces[face]
            fp_cpp = (dot3(lp, r), dot3(lp, u), dot3(lp, l))
            self.assertEqual(fp_cpp, fp_glsl, msg=f'lp={lp} face={face}')
            self.assertGreater(fp_cpp[2], 0.0, msg=f'lp={lp} face={face} rz > 0')
            self.assertLessEqual(abs(fp_cpp[0]), fp_cpp[2] + 1e-6)
            self.assertLessEqual(abs(fp_cpp[1]), fp_cpp[2] + 1e-6)

    def test_normal_projection_matches_glsl(self):
        faces = parse_cpp_basis(CPP.read_text(encoding='utf-8'))
        glsl_exprs = parse_glsl_cube_normal(GLSL.read_text(encoding='utf-8'))
        self.assertEqual(sorted(glsl_exprs.keys()), [0, 1, 2, 3, 4, 5])
        normals = [(0.3, -0.5, 0.8), (-0.7, 0.2, -0.6), (0.0, 1.0, 0.0), (1.0, 0.0, 0.0), (0.0, 0.0, -1.0)]
        for face in range(6):
            r, u, l = faces[face]
            for nl in normals:
                nf_cpp = (dot3(nl, r), dot3(nl, u), dot3(nl, l))
                nf_glsl = eval_vec3_expr(glsl_exprs[face], nl)
                self.assertEqual(nf_cpp, nf_glsl, msg=f'face={face} nl={nl}')


if __name__ == '__main__':
    unittest.main()
