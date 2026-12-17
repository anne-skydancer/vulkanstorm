# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Checks of the kept sun-shadow bias fix (D3 of the light restore): no altitude term, and the receiver-plane
PCF bias of pcfShadow instead. No GL, no viewer launch.

Firestorm 7.2.5's LLPipeline::bindDeferredShader set
    shadow_bias = RenderShadowBias + RenderShadowBiasError * |camera z| / 3000
(-0.002 - 0.007 z / 3000), a constant in each cascade's [0,1] depth, so 4.4x wider at 3000 m. It came from
MAINT-653 (Linden Lab, 2012) in the pre-PBR renderer. The sun shadow views are anchored at the camera
(LLPipeline::generateSunShadow), so the remaining altitude dependence is float32 rounding only; the acne the
term masked on slanted surfaces is handled at every altitude by the receiver-plane bias of pcfShadow.

Tests:
  * the code: bindDeferredShader's live code has no RenderShadowBiasError / altitude term, and shadow_bias is
    RenderShadowBias (default -0.002);
  * the receiver-plane bias: a float64 port of pcfDepthGradient (shadowUtil.glsl, constants read from it)
    gives the true depth slope of the receiver plane in shadow texture space, for slanted planes;
  * (needs numpy) the float32 precision loss of the receiver-vs-caster depth up to 4000 m altitude stays
    far below the smallest bias in metres, so no altitude compensation is needed.
The GL scene renders of the old test (acne and contact gaps at each altitude) are not ported: they needed the
removed Legacy bench harness; the in-world check covers them.
"""
import math
import re
import unittest
from pathlib import Path

try:
    import numpy as np
except ImportError:  # the float32 analysis is skipped without numpy
    np = None

ROOT = Path(__file__).resolve().parents[2]
SHADER = (ROOT / "indra/newview/app_settings/shaders/class1/deferred/shadowUtil.glsl").read_text()
PIPELINE = (ROOT / "indra/newview/pipeline.cpp").read_text()
SETTINGS = (ROOT / "indra/newview/app_settings/settings.xml").read_text()

BIAS = -0.002          # RenderShadowBias
ALTITUDES = (0.0, 25.0, 500.0, 1000.0, 2000.0, 3000.0, 4000.0)


def define(name):
    return float(re.search(r"#define\s+" + name + r"\s+([0-9.eE+-]+)", SHADER).group(1))


STEP, CAP = define("PCF_RPDB_STEP"), define("PCF_RPDB_MAX")


def sub(a, b): return [a[i] - b[i] for i in range(3)]
def dot(a, b): return sum(x * y for x, y in zip(a, b))
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def unit(a): l = math.sqrt(dot(a, a)); return [x / l for x in a]
def madd(p, d, s): return [p[i] + d[i] * s for i in range(3)]


def project(m, p):
    v = [sum(m[i][k] * (p[k] if k < 3 else 1.0) for k in range(4)) for i in range(4)]
    return [v[0] / v[3], v[1] / v[3], v[2] / v[3]]


def pcf_depth_gradient(m, pos, norm):
    """pcfDepthGradient of shadowUtil.glsl: d depth / d uv of the receiver plane (float64)."""
    if dot(norm, norm) < 1.0e-8:
        return (0.0, 0.0)
    n = unit(norm)
    t1 = unit(cross(n, [1.0, 0.0, 0.0] if abs(n[0]) < 0.9 else [0.0, 1.0, 0.0]))
    t2 = cross(n, t1)
    c = project(m, pos)
    d1 = sub(project(m, madd(pos, t1, STEP)), c)
    d2 = sub(project(m, madd(pos, t2, STEP)), c)
    det = d1[0] * d2[1] - d1[1] * d2[0]
    if abs(det) < 1.0e-14:
        return (1.0e4, 1.0e4)
    return (abs((d1[2] * d2[1] - d1[1] * d2[2]) / det), abs((d1[0] * d2[2] - d1[2] * d2[0]) / det))


def sun_matrix(sun_dir, extent=30.0, depth=20.0):
    """texture space * orthographic projection * light view, for a light looking along -sun_dir."""
    d = unit([-x for x in sun_dir])
    up = [0.0, 0.0, 1.0] if abs(d[2]) < 0.99 else [0.0, 1.0, 0.0]
    lft = unit(cross(d, up)); upn = cross(lft, d)
    view = [lft + [0.0], upn + [0.0], [-d[0], -d[1], -d[2], 0.0], [0.0, 0.0, 0.0, 1.0]]
    ortho = [[1 / extent, 0, 0, 0], [0, 1 / extent, 0, 0], [0, 0, -2 / depth, 0], [0, 0, 0, 1]]
    tex = [[0.5, 0, 0, 0.5], [0, 0.5, 0, 0.5], [0, 0, 0.5, 0.5], [0, 0, 0, 1]]
    def mul(a, b): return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]
    return mul(tex, mul(ortho, view))


class BiasWithoutAltitude(unittest.TestCase):
    def test_bind_deferred_shader_has_no_altitude_term(self):
        bodies = []
        for m in re.finditer(r"^void LLPipeline::bindDeferredShader\b", PIPELINE, re.M):
            bodies.append(PIPELINE[m.start():PIPELINE.index("\n}\n", m.start())])
        body = max(bodies, key=len)   # the long overload sets the shadow uniforms
        live = [l for l in body.split("\n") if not l.strip().startswith("//")]
        self.assertFalse([l for l in live if "RenderShadowBiasError" in l or "mV[2]" in l and "bias" in l.lower()], live)
        self.assertTrue(any(re.search(r"F32 shadow_bias\s*=\s*RenderShadowBias;", l) for l in live))
        self.assertTrue(any("DEFERRED_SHADOW_BIAS, shadow_bias" in l for l in live))

    def test_default_bias(self):
        m = re.search(r"<key>RenderShadowBias</key>.*?<real>([-0-9.]+)</real>", SETTINGS, re.S)
        self.assertEqual(float(m.group(1)), BIAS)

    def test_pcf_uses_the_receiver_plane_bias(self):
        pcf = SHADER[SHADER.index("float pcfShadow("):SHADER.index("float pcfSpotShadow(")]
        self.assertIn("pcfDepthGradient(m, pos, norm", pcf)
        self.assertEqual(len(re.findall(r"min\(dot\(grad,", pcf)), 5)   # all five taps
        self.assertFalse([l for l in SHADER.split("\n") if "RenderShadowBiasError" in l and not l.strip().startswith("//")])


class ReceiverPlaneGradient(unittest.TestCase):
    def true_gradient(self, m, pos, norm):
        """d depth / d uv of the plane (pos, norm): from two arbitrary in-plane steps of 0.3 m, a different basis
        from the shader's."""
        n = unit(norm)
        a = unit(cross(n, [0.3, 0.9, 0.1])); b = cross(n, a)
        c = project(m, pos)
        d1 = sub(project(m, madd(pos, a, 0.3)), c)
        d2 = sub(project(m, madd(pos, b, 0.3)), c)
        det = d1[0] * d2[1] - d1[1] * d2[0]
        return (abs((d1[2] * d2[1] - d1[1] * d2[2]) / det), abs((d1[0] * d2[2] - d1[2] * d2[0]) / det))

    def test_gradient_of_slanted_planes(self):
        for sun in ([0.3, 0.4, 0.2], [0.8, 0.2, 0.1], [-0.2, -0.5, 0.7]):
            m = sun_matrix(sun)
            for norm in ([0.0, 0.0, 1.0], [0.2, 0.1, 1.0], [1.0, 0.3, 0.05], [-0.7, 0.7, 0.2]):
                pos = [3.0, -2.0, 1.5]
                got, want = pcf_depth_gradient(m, pos, norm), self.true_gradient(m, pos, norm)
                for g, w in zip(got, want):
                    self.assertAlmostEqual(g, w, delta=1e-9 + 1e-6 * abs(w), msg=(sun, norm))

    def test_flat_receiver_facing_the_light_has_no_slope(self):
        sun = [0.3, 0.4, 0.2]
        g = pcf_depth_gradient(sun_matrix(sun), [1.0, 2.0, 3.0], sun)
        self.assertAlmostEqual(g[0], 0.0, places=9)
        self.assertAlmostEqual(g[1], 0.0, places=9)

    def test_degenerate_and_zero_normals(self):
        self.assertEqual(pcf_depth_gradient(sun_matrix([0.3, 0.4, 0.2]), [0, 0, 0], [0.0, 0.0, 0.0]), (0.0, 0.0))
        self.assertEqual(CAP, 0.004)
        self.assertEqual(STEP, 0.05)


@unittest.skipIf(np is None, "numpy not installed")
class PrecisionAtAltitude(unittest.TestCase):
    """The float32 precision loss of the receiver depth against the caster depth (the self-shadowing error the
    bias must cover), for vertices around a camera at altitude z."""
    @staticmethod
    def f32(a): return np.asarray(a, dtype=np.float32)

    def look(self, pos, d, up):
        pos, d, up = self.f32(pos), self.f32(d), self.f32(up)
        lft = np.cross(d, up); lft = lft / np.linalg.norm(lft)
        upn = np.cross(lft, d); upn = upn / np.linalg.norm(upn)
        dn = d / np.linalg.norm(d)
        m = np.eye(4, dtype=np.float32)
        m[0, :3], m[1, :3], m[2, :3] = lft, upn, -dn
        m[0, 3], m[1, 3], m[2, 3] = -np.dot(lft, pos), -np.dot(upn, pos), np.dot(dn, pos)
        return m.astype(np.float32)

    def loss(self, z, rng, count=20000, extent=30.0, depth_range=20.0):
        f32 = self.f32
        eye = np.array([128.3, 97.6, z + 1.7])
        yaw = rng.uniform(0, 2 * np.pi); pitch = -0.3
        at = np.array([np.cos(pitch) * np.cos(yaw), np.cos(pitch) * np.sin(yaw), np.sin(pitch)])
        left = np.cross([0, 0, 1], at); left /= np.linalg.norm(left); up = np.cross(at, left)
        view = np.eye(4, dtype=np.float32)
        view[0, :3], view[1, :3], view[2, :3] = f32(-left), f32(up), f32(-at)
        view[:3, 3] = -(view[:3, :3] @ f32(eye))
        light = np.array([np.cos(0.35) * np.cos(3.5), np.cos(0.35) * np.sin(3.5), -np.sin(0.35)])
        lview = self.look(eye, light, -at)
        proj = np.zeros((4, 4), dtype=np.float32)
        proj[0, 0] = 1 / extent; proj[1, 1] = 1 / extent; proj[2, 2] = -2 / depth_range; proj[3, 3] = 1
        trans = f32([[0.5, 0, 0, 0.5], [0, 0.5, 0, 0.5], [0, 0, 0.5, 0.5], [0, 0, 0, 1]])
        shadow = (trans @ proj @ lview @ np.linalg.inv(view).astype(np.float32)).astype(np.float32)
        caster = (proj @ lview).astype(np.float32)
        pts = eye + rng.uniform(-extent * 0.8, extent * 0.8, size=(count, 3)) * np.array([1, 1, 0.1])
        v = np.concatenate([f32(pts), np.ones((count, 1), np.float32)], axis=1)
        d_rec = ((v @ view.T).astype(np.float32) @ shadow.T)[:, 2]
        d_cas = (v @ caster.T)[:, 2] * np.float32(0.5) + np.float32(0.5)
        return float((np.abs(d_rec.astype(np.float64) - d_cas.astype(np.float64)) * depth_range).max())

    def test_loss_far_below_the_smallest_bias(self):
        rng = np.random.default_rng(653)
        worst = max(self.loss(4000.0, rng) for _ in range(8))
        smallest_bias_m = 2 * abs(BIAS) * 1.55   # cascade 0 of a skybox room: about 6 mm
        self.assertLess(worst, 0.25 * smallest_bias_m, (worst, smallest_bias_m))


if __name__ == "__main__":
    unittest.main()
