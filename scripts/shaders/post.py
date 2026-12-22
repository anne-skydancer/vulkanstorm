# SPDX-License-Identifier: GPL-3.0-or-later
"""Build postprocessing, including both stochastic surface and camera history paths."""
from pathlib import Path
import re
import tempfile

from shaders.user_interface import BLOCK, CLASS1, EXTENSIONS, HEADER, PORT, SOURCE, _run, specialize


OUTPUT = CLASS1 / 'slang/post'
STAGES = {
    'postDeferredNoTCV': 'opacity',
    'alphaStochasticCurrentF': 'opacity',
    'alphaStochasticExpandF': 'opacity',
    'alphaStochasticCompositeF': 'composite',
    'alphaStochasticResolveF': 'resolve',
    'postDeferredV': 'display',
    'postDeferredGammaCorrect': 'display',
    'postDeferredTonemap': 'display',
    'postDeferredVisualizeBuffers': 'display',
    'luminanceF': 'display',
    'exposureF': 'display',
    'cofF': 'focus',
    'postDeferredF': 'focus',
    'postDeferredNoDoFF': 'focus',
    'dofCombineF': 'focus',
    'exoPostBaseV': 'opacity',
    'exoVignetteF': 'display',
    'snapshotFrameF': 'display',
}
LIBRARIES = {'alphaStochasticF': 'coverage', 'stochasticSampleF': 'coverage', 'stochasticResolveUtilF': 'resolveUtil',
             'srgbF': 'color', 'tonemapUtilF': 'tonemap'}
FOLDERS = {'srgbF': 'environment', 'exoPostBaseV': 'post', 'exoVignetteF': 'post', 'snapshotFrameF': 'post'}
MAPPINGS = {f'{FOLDERS.get(name, "deferred")}/{name}.glsl': f'slang/post/{name}.glsl' for name in STAGES | LIBRARIES}
SOURCES = {f'slang/post/{name}.glsl': f'post/{module}.slang'
           for name, module in (STAGES | LIBRARIES).items()}
MODULES = set(SOURCES.values()) | {'post/history.slang', 'post/surfaceHistory.slang'}
FLAGS = {
    'alphaStochasticResolveF': (('ALPHA_MOTION',), ()),
    'postDeferredGammaCorrect': (('LEGACY_GAMMA',), ()),
    'postDeferredTonemap': (('GAMMA_CORRECT', 'LEGACY_GAMMA', 'NO_POST'), ('GAMMA_CORRECT', 'LEGACY_GAMMA'),
                            ('GAMMA_CORRECT', 'NO_POST'), ('GAMMA_CORRECT',), ('NO_POST',), ()),
    'exposureF': (('USE_LAST_EXPOSURE',), ()),
    'postDeferredNoDoFF': (('HAS_NOISE',), ()),
}
LICENSE = ('// Stochastic transparency in Vulkanstorm, copyright (C) 2026 Anne Skydancer.\n'
           '// Grain and temporal weights from Aurora Viewer PR 3663 (Gaalrauch / Rohacan Hirons).\n')
SAMPLERS = {name: kind for kind, names in {
    'sampler2D': ('depthMap sceneDepth alpha_st_aux alpha_st_mask alpha_st_history alpha_st_extra alpha_st_current '
                  'validationFrame diffuseRect lightMap normalMap emissiveRect exposureMap'),
    'sampler2DMS': 'alpha_st_accum alpha_st_depth alpha_st_trans',
    'usampler2D': 'stoch_masks',
}.items() for name in names.split()}
ALIASES = {'accumulation': 'alpha_st_accum', 'transmission': 'alpha_st_trans',
           'stochasticDepth': 'alpha_st_depth', 'opaqueDepth': 'depthMap'}
FIELDS = {name: kind for kind, names in {
    'mat4x4': 'stoch_reproj inv_proj',
    'vec2': 'screen_res tc_scale',
    'vec3': 'border_color vignette',
    'vec4': 'frame_rect dynamic_exposure_params dynamic_exposure_params2',
    'float': ('stoch_weight st_min_alpha gamma mipLevel dt diffuse_luminance_scale border_thickness '
              'max_cof res_scale focal_distance blur_constant tan_pixel_angle magnification dof_width dof_height '
              'exposure tonemap_mix'),
    'int': ('st_mode st_samples_hw st_samples st_seed st_frame st_temporal st_glow '
            'stoch_history_valid motionHistory tonemap_type'),
}.items() for name in names.split()}
IMAGES = ('motionX', 'motionY', 'motionIdentity', 'priorIdentity')


def _once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'expected one Slang declaration: {old}')
    return text.replace(old, new)


def _abi(glsl):
    """Keep the original OpenGL uniform names and types, including read-only motion images."""
    header = '#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n'
    if not glsl.startswith(header):
        raise ValueError('unexpected post stage or matrix layout')
    text = glsl[len(header):]
    for block in BLOCK.finditer(text):
        uniforms = []
        for line in block[3].strip().splitlines():
            kind, field = line.strip().removesuffix('_0;').split()
            if FIELDS.get(field) != kind:
                raise ValueError(f'unexpected post field {field} of type {kind}')
            reference = f'{block[4]}.{field}_0'
            if reference in text:
                uniforms.append(f'uniform {kind} {field};')
                text = text.replace(reference, field)
        text = _once(text, block[0], '\n'.join(uniforms))
    for match in re.finditer(r'layout\(binding = \d+\)\s+uniform (u?sampler\w+) (\w+);', text):
        name = ALIASES.get(match[2], match[2])
        if SAMPLERS.get(name) != match[1]:
            raise ValueError(f'unexpected sampler {name} of type {match[1]}')
        text = _once(text, match[0], f'uniform {match[1]} {match[2]};')
        text = re.sub(r'\b' + match[2] + r'\b', name, text)
    if 'uimage2D' in text:
        for binding, name in enumerate(IMAGES, 1):
            decl = f'layout(r32ui)\nlayout(binding = {binding})\nuniform uimage2D {name};'
            text = _once(text, decl, f'layout(binding = {binding}, r32ui) readonly uniform uimage2D {name};')
        if 'imageStore' in text or 'imageAtomic' in text:
            raise ValueError('the resolve must never modify the motion images')
    unresolved = re.sub(r'layout\(binding = [1-4], r32ui\) readonly uniform uimage2D \w+;', '', text)
    if re.search(r'layout\(binding|uniform block_|#extension', unresolved):
        raise ValueError('unmapped post interface')
    return text


def _adapt(stage, text):
    for match in PORT.finditer(text):
        slot, direction, kind, symbol, _ = match.groups()
        if stage.endswith('V'):
            name = symbol.removesuffix('_0')
            if (direction, kind, name) not in (('in', 'vec3', 'position'), ('out', 'vec2', 'vary_fragcoord'),
                                               ('out', 'vec2', 'vary_tc')):
                raise ValueError(f'unexpected fullscreen port {match[0]}')
            decl = f'{direction} {kind} {name};'
        elif direction == 'out' and kind == 'vec4':
            name = 'postTarget' + slot
            decl = f'layout(location = {slot}) out vec4 {name};'
        elif direction == 'in' and kind == 'vec2' and symbol == 'vary_fragcoord_0':
            name, decl = 'vary_fragcoord', 'in vec2 vary_fragcoord;'
        else:
            raise ValueError(f'unexpected post port {match[0]}')
        text = _once(text, match[0], decl)
        text = re.sub(r'\b' + symbol + r'\b', name, text)
    if stage in ('alphaStochasticCompositeF', 'alphaStochasticResolveF'):
        # The separately linked stochastic utility also declares our callback.
        if text.count('vec4 stoch_current_0(ivec2 ') != 1:
            raise ValueError('missing current-frame lookup')
        text = text.replace('stoch_current_0(', 'stoch_current(')
    return text.strip() + '\n'


def _libraries(text):
    # Split the validation entry into the two independently compiled libraries
    # of LLShaderMgr::attachShaderFeatures. Preserve the mask table's symbols.
    uniforms, sampling = text.split('uniform usampler2D stoch_masks;')
    sampling, test = sampling.split('layout(location = 0)', 1)
    if 'alpha_stochastic_mask_0(' not in test or 'gl_PrimitiveID' not in test:
        raise ValueError('missing stochastic triangle coverage call')
    for export in ('stoch_hash', 'stoch_frame_seed', 'stoch_finite', 'stoch_dither', 'stoch_mask'):
        if not re.search(r'^(?:uint|bool|float) ' + export + r'_0\(', sampling, re.M):
            raise ValueError(f'missing stochastic export {export}')
        sampling = sampling.replace(export + '_0(', export + '(')
    signature = r'int alpha_stochastic_mask_0\(float (\w+), uint (\w+), vec2 (\w+)\)'
    function = re.search(signature, sampling)
    if not function:
        raise ValueError('unexpected stochastic coverage arguments')
    coverage = re.sub(r'\b' + function[2] + r'\b', 'uint(gl_PrimitiveID)', sampling[function.end():])
    coverage = re.sub(r'\b' + function[3] + r'\b', 'gl_FragCoord.xy', coverage)
    prototypes = 'bool stoch_finite(float);\nuint stoch_hash(uint);\nuint stoch_mask(float, uint, int, uvec2, uint);\n'
    return {
        'stochasticSampleF': 'uniform usampler2D stoch_masks;\n' + sampling[:function.start()].strip() + '\n',
        'alphaStochasticF': uniforms + prototypes + f'int alpha_stochastic_mask(float {function[1]})' + coverage.rstrip() + '\n',
    }


def _resolve_library(text):
    # Restore the GL function-parameter ABI after Slang specializes a sampler
    # to the validation module's global. The history arithmetic is untouched.
    text, test = text.split('layout(location = 0)', 1)
    if 'entryPointParam_validateHistory_0' not in test:
        raise ValueError('missing history validation harness')
    text = _once(text, 'uniform sampler2D validationFrame;', '')
    text = _once(text, 'uniform sampler2D alpha_st_history;', '')
    callback = re.search(r'vec4 stoch_current_0\(ivec2 \w+\)\s*\{[^}]+\}', text)
    if not callback or 'validationFrame' not in callback[0]:
        raise ValueError('missing validation-frame callback')
    text = _once(text, callback[0], 'vec4 stoch_current(ivec2);').replace('stoch_current_0(', 'stoch_current(')
    exports = ('stoch_has_history stoch_reproject stoch_history_bilinear stoch_history_nearest '
               'stoch_neighbourhood stoch_accumulate stoch_accumulate_w st_like_total st_grain_reach st_box_widen')
    names = {name: name for name in exports.split()}
    names.update(frameWeight='st_frame_weight', rejectHistory='st_left_out',
                 validColor='stoch_finite4', cubicHistory='stoch_history_catmull_rom')
    for symbol, export in names.items():
        extra = 'sampler2D alpha_st_history, ' if export.startswith('stoch_history_') else ''
        text = _once(text, ' ' + symbol + '_0(', ' ' + export + '(' + extra)
        text = text.replace(symbol + '_0(', export + '(')
    return text.rstrip() + '\n'


def _color_library(text, name):
    text, test = text.split('layout(location = 0)', 1)
    if 'entryPointParam_validate' not in test:
        raise ValueError('missing colour validation harness')
    if name == 'srgbF':
        exports = ('srgb_to_linear srgb_to_linear4 linear_to_srgb linear_to_srgb_unclamped '
                   'ColorFromRadiance rgb2hsv hsv2rgb inv_RRTAndODTFit inv_toneMapACES_Hill')
    else:
        exports = ('toneMapACES_Narkowicz RRTAndODTFit toneMapACES_Hill PBRNeutralToneMapping '
                   'toneMap toneMapNoExposure debugExposure')
        # Debug exposure reads the legacy fullscreen varying, not a second parameter.
        signature = re.search(r'void debugExposure_0\(inout vec3 (\w+), vec2 (\w+)\)', text)
        if not signature:
            raise ValueError('missing exposure debug coordinates')
        text = _once(text, signature[0], f'in vec2 vary_fragcoord;\nvoid debugExposure_0(inout vec3 {signature[1]})')
        text = re.sub(r'\b' + signature[2] + r'\b', 'vary_fragcoord', text)
    for symbol in exports.split():
        if not re.search(r'^(?:vec[34]|void) ' + symbol + r'_0\(', text, re.M):
            raise ValueError(f'missing display export {symbol}')
        text = text.replace(symbol + '_0(', symbol + '(')
    return text.rstrip() + '\n'


def _compile(work, module, entry, flags=()):
    path = work / ('stage' + EXTENSIONS.get(entry[-1], '.frag'))
    _run('slangc', SOURCE / 'post' / (module + '.slang'), '-entry', entry, '-target', 'glsl',
         '-profile', 'glsl_460', '-no-mangle', '-matrix-layout-row-major', '-line-directive-mode', 'none',
         *('-D' + flag + '=1' for flag in flags), '-o', path)
    glsl = path.read_text(encoding='utf-8')
    if entry == 'alphaStochasticExpandF':
        # The pinned Slang compiler does not expose a sample-position semantic.
        glsl = _once(glsl, 'layout(location = 0)\nin vec2 samplePosition_0;', '')
        glsl = _once(glsl, 'samplePosition_0', 'gl_SamplePosition')
        path.write_bytes(glsl.encode())
    binary = work / 'stage.spv'
    for target, options in (('opengl4.5', ['-G']), ('vulkan1.2', ['-V', '--target-env', 'vulkan1.2'])):
        _run('glslangValidator', *options, '-Os', path, '-o', binary)
        _run('spirv-val', '--target-env', target, binary)
    return _abi(glsl)


def display_libraries(entry):
    if entry == 'postDeferredGammaCorrect':
        return ('srgbF',)
    if entry == 'postDeferredTonemap':
        return ('srgbF', 'tonemapUtilF')
    if entry in ('alphaStochasticCompositeF', 'alphaStochasticResolveF'):
        return ('stochasticResolveUtilF',)
    return ()


def _link(work, stages):
    vertex = work / 'post.vert'
    vertex.write_bytes(stages['postDeferredNoTCV'].encode())
    helpers = {name: work / (name + '.frag') for name in LIBRARIES}
    for name, path in helpers.items():
        path.write_bytes(stages[name].encode())
    fragment = work / 'post.frag'
    other = work / 'scaled.vert'
    other.write_bytes(stages['postDeferredV'].encode())
    fragment.write_bytes(b'#version 420\nin vec2 vary_tc; in vec2 vary_fragcoord; out vec4 c;\n'
                         b'void main(){c = vec4(vary_tc, vary_fragcoord);}\n')
    _run('glslangValidator', '-l', other, fragment)
    for entry in STAGES:
        if entry.endswith('V'):
            continue
        attached = [helpers[name] for name in display_libraries(entry)]
        for flags in FLAGS.get(entry, ((),)):
            fragment.write_bytes(specialize(stages[entry], dict.fromkeys(flags, 1)).encode())
            _run('glslangValidator', '-l', vertex, fragment, *attached)
    fragment.write_bytes(b'#version 420\nint alpha_stochastic_mask(float);\n'
                         b'void main(){gl_SampleMask[0] = alpha_stochastic_mask(gl_FragCoord.x);}\n')
    _run('glslangValidator', '-l', vertex, fragment, helpers['alphaStochasticF'], helpers['stochasticSampleF'])
    for compute in (False, True):
        suffix = '.comp' if compute else '.frag'
        chain = [] if compute else [vertex]
        for name in ('stochasticResolveUtilF', 'shadowStochasticResolveUtilF',
                     'shadowStochasticResolveC' if compute else 'shadowStochasticResolveF'):
            path = work / (name + suffix)
            if name in stages:
                body = stages[name]
            else:
                reference = CLASS1 / 'deferred' / (name + '.glsl')
                body = ('#version 430\n' if compute else '#version 420\n') + reference.read_text(encoding='utf-8')
            path.write_bytes(body.encode())
            chain.append(path)
        _run('glslangValidator', '-l', *chain)


def outputs():
    from shaders import build
    build.compiler_version()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        stages = _libraries(_compile(work, 'coverage', 'validateCoverage'))
        stages['stochasticResolveUtilF'] = _resolve_library(_compile(work, 'resolveUtil', 'validateHistory'))
        for library, entry in (('srgbF', 'validateColor'), ('tonemapUtilF', 'validateTonemap')):
            stages[library] = _color_library(_compile(work, LIBRARIES[library], entry), library)
        for entry, module in STAGES.items():
            if entry == 'exoPostBaseV':
                stages[entry] = stages['postDeferredNoTCV']
                continue
            variants = []
            for flags in FLAGS.get(entry, ((),)):
                if flags:
                    conditional = '#elif ' if variants else '#if '
                    variants.append(conditional + ' && '.join(f'defined({name})' for name in flags) + '\n')
                elif variants:
                    variants.append('#else\n')
                variants.append(_adapt(entry, _compile(work, module, entry, flags)))
            stages[entry] = ''.join(variants) + ('#endif\n' if entry in FLAGS else '')
        for name in stages:
            notice = LICENSE if 'stochastic' in name.lower() else ''
            if name in ('exoPostBaseV', 'exoVignetteF'):
                notice = '// Original Exo postprocessing by Geenz Spad, 2012.\n'
            stages[name] = HEADER + notice + stages[name]
        _link(work, stages)
        return {OUTPUT / (name + '.glsl'): data for name, data in stages.items()}
