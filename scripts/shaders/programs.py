# SPDX-License-Identifier: GPL-3.0-or-later
"""Device-facing pass contracts. Tuple order is the shader location. All descriptors use set zero."""
from dataclasses import dataclass


@dataclass(frozen=True)
class Stage:
    source: str
    entry: str
    kind: str
    inputs: tuple[str, ...] = ()
    outputs: tuple[str, ...] = ()
    bindings: tuple[tuple[int, str], ...] = ()
    depth: bool = False
    static_position: bool = False
    function: str = ''
    defines: tuple[str, ...] = ()

    @property
    def filename(self):
        return f'{self.entry}.{self.kind}'


# Viewer names are retained for GL's texture channel mapper. Vulkan consumes the
# declared bindings in this order. A copy without a depth input also feeds the
# downsampler, which requires texture unit zero.
UNIFORMS = {'diffuseMap': 'DIFFUSE_MAP', 'depthMap': 'DEFERRED_DEPTH',
            'diffuseRect': 'DEFERRED_DIFFUSE', 'emissiveRect': 'DEFERRED_EMISSIVE'}


@dataclass(frozen=True)
class Screen:
    entry: str
    source: str
    label: str
    fallback: str
    samplers: tuple[str, ...]
    depth: bool = False
    unit_zero: bool = False

    def fragment(self):
        bindings = tuple((index, 'sampler2D') for index in range(len(self.samplers)))
        return Stage(self.source, self.entry, 'frag', ('f2',), ('f4',), bindings, self.depth)


SCREENS = (
    Screen('copyColor', 'copy.slang', 'Copy Shader', 'copy', ('diffuseMap',), unit_zero=True),
    Screen('copyDepth', 'copy.slang', 'Copy Depth Shader', 'copy', ('diffuseMap', 'depthMap'), depth=True),
    Screen('glowCombine', 'post/glow.slang', 'Glow Combine Shader', 'glowcombine', ('diffuseRect', 'emissiveRect')),
    Screen('glowLuma', 'post/glow.slang', 'Glow CombineFXAA Shader', 'glowcombineFXAA', ('diffuseRect',)),
)

SCREEN_VERTEX = Stage('copy.slang', 'copyVertex', 'vert', ('f3',), ('f2',))
SCREEN_STAGES = (SCREEN_VERTEX, *(screen.fragment() for screen in SCREENS))
MEASURE_SOURCE = 'post/alphaMeasure.slang'
MEASURE_STAGES = (
    Stage(MEASURE_SOURCE, 'screen', 'vert'),
    Stage(MEASURE_SOURCE, 'current', 'frag', (), ('f4', 'f4', 'f4'),
          ((0, 'sampler2DMS'), (1, 'sampler2DMS'), (2, 'sampler2DMS'), (3, 'sampler2D'))),
)
MOTION_STAGES = (
    Stage('world/alphaMotion.slang', 'checkMotion', 'frag', ('f4', 'flat f2', 'flat u'),
          bindings=((1, 'uimage2D:R32ui'), (2, 'uimage2D:R32ui'), (3, 'uimage2D:R32ui'))),
)
# An offset followed by the field type. Draw records use four explicit matrix
# columns and a key, so neither backend depends on a matrix-major default.
FOUR_COLUMNS = '0:f4,16:f4,32:f4,48:f4'
LAMP_PARAMS = (0, f'ubo({FOUR_COLUMNS})')
LAMP_STAGES = (
    Stage('world/localShadow.slang', 'localShadow', 'vert', ('f3',),
          bindings=((4, f'ubo(0:({FOUR_COLUMNS}),64:({FOUR_COLUMNS}))'),), static_position=True),
    Stage('lamp.slang', 'proxyCast', 'vert', ('f3',), bindings=(LAMP_PARAMS,)),
    Stage('lamp.slang', 'proxyDepth', 'frag'),
    Stage('lampWorn.slang', 'wornCast', 'vert', ('f3', 'f4'), ('f2', 'flat f2'), (LAMP_PARAMS,)),
    Stage('lampWorn.slang', 'wornDepth', 'frag', ('f2', 'flat f2'),
          bindings=tuple((slot, 'sampler2D') for slot in range(1, 12))),
    Stage('lamp.slang', 'proxyScreen', 'vert'),
    Stage('lamp.slang', 'proxyResolve', 'frag', (), ('u',), (LAMP_PARAMS, (12, 'sampler2DMSArray'))),
    # Compile the actual functions inserted in the separate GLSL lamp receiver.
    Stage('lamp.slang', 'proxyCheck', 'frag', ('f4',), ('f',), ((23, 'usampler2DArray'),)),
    Stage('lamp.slang', 'checkPlane', 'frag', ('f4', 'f4'), ('f4',)),
    Stage('lampPacket.slang', 'checkLampPacket', 'frag', ('f4',), ('f4',)),
    Stage('lampContact.slang', 'checkLampContact', 'frag', ('f4',), ('f4',)),
    Stage('lampTransmission.slang', 'checkTintWrite', 'frag', ('f4', 'f4', 'f3'), ('f4',),
          ((6, 'rwssbo(0:array4u)'),), defines=('TINT_PRODUCER',)),
    Stage('lampTransmission.slang', 'checkTintRead', 'frag', ('f4',), ('f3',),
          ((6, 'ssbo(0:array4u)'),)),
)
WORLD_STAGES = (
    Stage('world/geometry.slang', 'worldVertex', 'vert', ('f3',), ('flat u',),
          ((4, f'ubo(0:({FOUR_COLUMNS}))'), (5, f'ssbo(0:array80(0:({FOUR_COLUMNS}),64:u4))')), static_position=True),
    Stage('world/geometry.slang', 'worldCoverage', 'frag', ('flat u',), ('u',)),
)
FAMILIES = {'screen': SCREEN_STAGES, 'lamp': LAMP_STAGES, 'world': WORLD_STAGES,
            'measure': MEASURE_STAGES, 'motion': MOTION_STAGES}
PAIRS = {
    'screen': tuple((SCREEN_VERTEX.entry, screen.entry) for screen in SCREENS),
    'lamp': (('proxyCast', 'proxyDepth'), ('proxyScreen', 'proxyResolve'), ('wornCast', 'wornDepth')),
    'world': (('worldVertex', 'worldCoverage'),),
    'measure': (('screen', 'current'),),
    'motion': (),
}

# Modules have no entry points of their own. The two lamp fragments are
# validation drivers for functions that ship inside the receiver.
MODULES = ('fullscreen.slang', 'world/position.slang', 'world/gbuffer.slang')
DRIVERS = ('proxyCheck', 'checkPlane', 'localShadow', 'checkLampPacket')
DRIVERS += ('checkTintWrite', 'checkTintRead', 'checkLampContact')
DRIVERS += ('checkMotion',)
