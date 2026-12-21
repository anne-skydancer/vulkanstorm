# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the materialized SPIR-V interface for both targets, independent of symbol names.

spirv-val checks each module's legality. It cannot know the viewer's record
stride, resource slots or expected depth writes. Fail closed on new ABI types.
"""
from collections import defaultdict
import subprocess


class Interface:
    def __init__(self, assembly):
        self.types = {}
        self.tags = defaultdict(dict)
        self.variables = []
        self.entries = []
        self.modes = set()
        self.discard = False
        self.instructions = {}
        self.stores = defaultdict(list)
        self.fetches = []
        self.bitcasts = set()
        self.sqrt = False
        for line in assembly.splitlines():
            tokens = line.split()
            if not tokens:
                continue
            op, *args = tokens
            if op == 'OpEntryPoint':
                self.entries.append(args[0])
            elif op in ('OpKill', 'OpTerminateInvocation', 'OpDemoteToHelperInvocation'):
                self.discard = True
            elif op == 'OpExecutionMode':
                self.modes.add(args[1])
            elif op == 'OpStore':
                self.stores[args[0]].append(args[1])
            elif op == 'OpDecorate':
                self.tags[args[0]][args[1]] = args[2:]
            elif op == 'OpMemberDecorate':
                self.tags[args[0], args[1]][args[2]] = args[3:]
            elif len(args) >= 2 and args[0] == '=':
                if args[1] == 'OpImageFetch':
                    self.fetches.append(args[5] if len(args) > 5 else None)
                elif args[1] == 'OpBitcast':
                    self.bitcasts.add(args[2])
                elif args[1] == 'OpExtInst' and args[4] == 'Sqrt':
                    self.sqrt = True
                if args[1].startswith('OpType'):
                    self.types[op] = args[1:]
                elif args[1] in ('OpMatrixTimesVector', 'OpCompositeConstruct', 'OpLoad', 'OpAccessChain',
                                 'OpBitcast', 'OpConstant', 'OpCompositeExtract', 'OpCopyLogical', 'OpCopyObject'):
                    self.instructions[op] = (args[1], args[3:])
                elif args[1] == 'OpVariable' and args[3] != 'Function':
                    self.variables.append((op, args[2], args[3]))

    def shape(self, type_id):
        op, *args = self.types[type_id]
        if op == 'OpTypeFloat' and args == ['32']:
            return 'f'
        if op == 'OpTypeInt' and args[0] == '32':
            return {'0': 'u', '1': 'i'}[args[1]]
        if op == 'OpTypeVector':
            return self.shape(args[0]) + args[1]
        if (op == 'OpTypeImage' and args[1] == '2D' and args[2] in ('0', '2')
                and args[3:] == ['0', '0', '2', 'R32ui'] and self.shape(args[0]) == 'u'):
            return 'uimage2D:R32ui'
        if op == 'OpTypeSampledImage':
            image, scalar, dim, depth, array, multisample, sampled, *_ = self.types[args[0]]
            if image == 'OpTypeImage' and dim == '2D' and sampled == '1' and depth != '1':
                prefix = {'f': '', 'u': 'u'}[self.shape(scalar)]
                return prefix + 'sampler2D' + ('MS' if multisample == '1' else '') + ('Array' if array == '1' else '')
        if op == 'OpTypeRuntimeArray':
            stride, = self.tags[type_id]['ArrayStride']
            return 'array' + stride + self.shape(args[0])
        if op == 'OpTypeStruct':
            fields = []
            for index, field in enumerate(args):
                offset, = self.tags[type_id, str(index)]['Offset']
                fields.append(offset + ':' + self.shape(field))
            return '(' + ','.join(fields) + ')'
        raise ValueError(f'unsupported shader interface type {op} {args}')

    def operands(self, value, opcode):
        actual, args = self.instructions.get(value, (None, ()))
        if actual != opcode:
            raise ValueError(f'world position expected {opcode}, got {actual}')
        return args

    def pointer(self, ptr):
        indices = []
        while self.instructions.get(ptr, (None,))[0] == 'OpAccessChain':
            ptr, *fields = self.operands(ptr, 'OpAccessChain')
            indices = fields + indices
        return ptr, indices

    def subscript(self, ref):
        if self.instructions.get(ref, (None,))[0] == 'OpConstant':
            return int(self.operands(ref, 'OpConstant')[0])
        if self.instructions.get(ref, (None,))[0] == 'OpBitcast':
            ref, = self.operands(ref, 'OpBitcast')
        source, = self.operands(ref, 'OpLoad')
        if self.tags[source].get('BuiltIn') != ['BaseInstance']:
            raise ValueError('world draw index must use firstInstance')
        return 'first'

    def source(self, value):
        # glslang can load a single column or a whole record followed by
        # composite extracts. Both must identify the exact same source field.
        fields = []
        while True:
            op, args = self.instructions.get(value, (None, ()))
            if op in ('OpCopyLogical', 'OpCopyObject'):
                value, = args
            elif op == 'OpCompositeExtract':
                value, *indices = args
                fields = [int(i) for i in indices] + fields
            else:
                break
        ptr, = self.operands(value, 'OpLoad')
        var, path = self.pointer(ptr)
        return var, [self.subscript(ref) for ref in path] + fields

    def matrix(self, value, binding, fields):
        columns = self.operands(value, 'OpCompositeConstruct')
        if len(columns) != 4:
            raise ValueError('world matrix must have four columns')
        for index, col in enumerate(columns):
            var, path = self.source(col)
            if self.tags[var].get('Binding') != [str(binding)] or path != [*fields, index]:
                raise ValueError(f'world matrix must come from binding {binding}, fields {fields}')

    def check_position(self, output, vertex, coverage):
        writes = []
        for ptr, values in self.stores.items():
            var, path = self.pointer(ptr)
            if var == output:
                writes.extend((path, value) for value in values)
        if len(writes) != 1:
            raise ValueError('expected a single clip position write')
        path, clip = writes[0]
        if path and (len(path) != 1 or self.subscript(path[0]) != 0):
            raise ValueError('unexpected clip position field')
        projection, eye = self.operands(clip, 'OpMatrixTimesVector')
        model_view, point = self.operands(eye, 'OpMatrixTimesVector')
        if coverage is None:
            self.matrix(model_view, 4, (0,))
            self.matrix(projection, 4, (1,))
            if any('NoContraction' not in self.tags[value] for value in (eye, clip)):
                raise ValueError('lamp projection lost NoContraction')
        else:
            self.matrix(model_view, 5, (0, 'first', 0))
            self.matrix(projection, 4, (0,))
        x, y, z, w = self.operands(point, 'OpCompositeConstruct')
        if (any(self.source(v) != (vertex, [i]) for i, v in enumerate((x, y, z))) or
                self.operands(w, 'OpConstant') != ['1']):
            raise ValueError('world input must be float4(position, 1)')
        if coverage is None:
            return
        tag, = self.stores[coverage]
        var, path = self.source(tag)
        if self.tags[var].get('Binding') != ['5'] or path != [0, 'first', 1, 0]:
            raise ValueError('coverage must use the current draw key')

    def validate(self, stage):
        expected = [{'vert': 'Vertex', 'frag': 'Fragment'}[stage.kind]]
        if self.entries != expected:
            raise ValueError(f'expected {expected}, got {self.entries}')
        io = {'Input': {}, 'Output': {}}
        variables = {}
        descriptors = {}
        builtins = set()
        position = None
        for var, ptr, storage in self.variables:
            tag = self.tags[var]
            _, _, data = self.types[ptr]
            if storage in io:
                if 'BuiltIn' in tag:
                    builtins.add(tag['BuiltIn'][0])
                    if tag['BuiltIn'] == ['FragDepth'] and (storage != 'Output' or not self.stores.get(var)):
                        raise ValueError('missing depth write')
                    if tag['BuiltIn'] == ['Position']:
                        position = (var, tag)
                    continue
                if 'Location' not in tag:
                    # glslang emits the built-in gl_PerVertex output block.
                    if storage == 'Output' and self.tags[data, '0'].get('BuiltIn') == ['Position']:
                        builtins.add('Position')
                        position = (var, self.tags[data, '0'])
                        continue
                    raise ValueError(f'{storage} lacks an explicit location')
                if {'NoPerspective', 'Sample'} & tag.keys() or ('Centroid' in tag and 'Flat' in tag):
                    raise ValueError('unregistered interpolation mode')
                slot = int(tag['Location'][0])
                if slot in io[storage] or 'Component' in tag or 'Index' in tag:
                    raise ValueError(f'overlapping or packed {storage} at {slot}')
                variables[storage, slot] = var
                interpolation = 'flat ' if 'Flat' in tag else 'centroid ' if 'Centroid' in tag else ''
                io[storage][slot] = interpolation + self.shape(data)
            elif storage in ('UniformConstant', 'Uniform', 'StorageBuffer'):
                slot = int(tag['Binding'][0])
                if tag.get('DescriptorSet') != ['0'] or slot in descriptors:
                    raise ValueError(f'wrong set or aliased binding {slot}')
                prefix = ''
                if storage != 'UniformConstant':
                    # OpenGL SPIR-V uses BufferBlock + Uniform for SSBOs.
                    buffer = storage == 'StorageBuffer' or 'BufferBlock' in self.tags[data]
                    prefix = 'ssbo' if buffer else 'ubo'
                    if buffer and 'NonWritable' not in tag and 'NonWritable' not in self.tags[data, '0']:
                        if stage.entry != 'checkTintWrite' or slot != 6:
                            raise ValueError(f'unexpected writable buffer at {slot}')
                        prefix = 'rwssbo'
                descriptors[slot] = prefix + self.shape(data)
            elif storage != 'Private':
                raise ValueError(f'unregistered storage {storage}')

        for label, actual, wanted in (
                ('inputs', io['Input'], dict(enumerate(stage.inputs))),
                ('outputs', io['Output'], dict(enumerate(stage.outputs))),
                ('descriptors', descriptors, dict(stage.bindings)),
                ('depth', 'FragDepth' in builtins, stage.depth)):
            if actual != wanted:
                raise ValueError(f'{label} expected {wanted}, got {actual}')
        if stage.entry == 'checkMotion':
            if self.discard or builtins != {'FragCoord'} or 'EarlyFragmentTests' not in self.modes:
                raise ValueError('motion image atomics require early depth, read-only coverage')
        if stage.entry == 'current':
            if builtins != {'FragCoord'} or self.discard:
                raise ValueError('measurement must write every covered pixel')
            if self.fetches != ['Lod', 'Sample', 'Sample', 'Sample']:
                raise ValueError('measurement must use exact per-sample reads')
            if (not self.sqrt or not any(self.types[t] == ['OpTypeInt', '32', '0'] for t in self.bitcasts)
                    or any('RelaxedPrecision' in tags for tags in self.tags.values())):
                raise ValueError('measurement lost non-finite handling or full-precision grain')
        if stage.function:
            if 'EarlyFragmentTests' in self.modes:
                raise ValueError('early depth writes would bypass G-buffer discard')
            if builtins != ({'FrontFacing'} if stage.function == 'pbrSurface' else set()):
                raise ValueError(f'wrong material builtins {builtins}')
            if not self.discard:
                raise ValueError('material lost discard')
        if stage.depth and ('DepthReplacing' not in self.modes or
                            {'EarlyFragmentTests', 'DepthGreater', 'DepthLess', 'DepthUnchanged'} & self.modes):
            raise ValueError('copy requires unrestricted depth replacement')
        if stage.kind == 'vert' and 'Position' not in builtins:
            raise ValueError('missing clip position')
        if stage.static_position:
            local = stage.entry == 'localShadow'
            if not local and 'BaseInstance' not in builtins:
                raise ValueError('world draw index must use firstInstance')
            output, position_tags = position
            if 'Invariant' not in position_tags:
                raise ValueError('world clip position lost Invariant')
            self.check_position(output, variables['Input', 0], None if local else variables['Output', 0])


def verify(binary, stage):
    text = subprocess.check_output(['spirv-dis', '--raw-id', binary], text=True, encoding='utf-8')
    try:
        Interface(text).validate(stage)
    except (ValueError, KeyError, IndexError) as err:
        raise ValueError(f'{binary.name} interface mismatch: {err}') from err
