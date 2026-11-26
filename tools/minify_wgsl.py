#!/usr/bin/env python3
"""Minify sokol-shdc's embedded WGSL in place. Each module gets one rename
map by declared spelling, with fresh short names assigned in frequency order.
Keep the entry point, keywords, reserved words, built-in names, swizzles,
overrides, attributes, their references and directives. Drop comments and
unnecessary spaces.

Check the token round trip, member accesses, protected tokens and array lengths.
tools/regen_shaders.sh runs this on the headers it generates.

usage: minify_wgsl.py <shader_*.h>...
"""
import re
import sys
from collections import Counter
from itertools import count, product
from string import ascii_letters

ARRAY = re.compile(r'(static const uint8_t (\w+_source_wgsl)\[)(\d+)(\] = \{)(.*?)(\};)', re.S)
# WGSL's multi-character operators, longest first (maximal munch).
PUNCT = ['<<=', '>>=', '->', '&&', '||', '--', '++', '==', '!=', '<=', '>=', '<<', '>>',
         '+=', '-=', '*=', '/=', '%=', '&=', '|=', '^=']
WORD = re.compile(r'[A-Za-z_][A-Za-z0-9_]*')
# WGSL spec §§ 3.2 and 3.5.2. Match floats before their integer prefixes.
LINE_BREAKS = '\n\v\f\r\x85\u2028\u2029'
BLANKSPACE = ' \t\u200e\u200f' + LINE_BREAKS
NUMBER = re.compile(r'''
    0[xX](?:
        (?:[0-9a-fA-F]*\.[0-9a-fA-F]+|[0-9a-fA-F]+\.) (?:[pP][+-]?[0-9]+[fh]?)?
        | [0-9a-fA-F]+ [pP][+-]?[0-9]+ [fh]?
        | [0-9a-fA-F]+ [iu]?
    )
    | (?:[0-9]*\.[0-9]+|[0-9]+\.) (?:[eE][+-]?[0-9]+)? [fh]?
    | [0-9]+ [eE][+-]?[0-9]+ [fh]?
    | (?:0|[1-9][0-9]*) [fhiu]?
''', re.VERBOSE)
STAGES = {'vertex', 'fragment', 'compute'}
DIRECTIVES = {'enable', 'requires', 'diagnostic'}
LOCAL_DECLS = {'var', 'let', 'const'}
GROUPS = {'(': ')', '[': ']', '{': '}'}
SWIZZLE = re.compile(r'[xyzw]{1,4}|[rgba]{1,4}')
BUILTIN_MEMBERS = {'fract', 'whole', 'exp', 'sig', 'old_value', 'exchanged'}

# WGSL spec §§ 16.1–16.2.
KEYWORDS = set('''
    alias break case const const_assert continue continuing default diagnostic
    discard else enable false fn for if let loop override requires return struct
    switch true var while
'''.split())
RESERVED = set('''
    NULL Self abstract active alignas alignof as asm asm_fragment async attribute
    auto await become cast catch class co_await co_return co_yield coherent
    column_major common compile compile_fragment concept const_cast consteval
    constexpr constinit crate debugger decltype delete demote demote_to_helper do
    dynamic_cast enum explicit export extends extern external fallthrough filter
    final finally friend from fxgroup get goto groupshared highp impl implements
    import inline instanceof interface layout lowp macro macro_rules match
    mediump meta mod module move mut mutable namespace new nil noexcept noinline
    nointerpolation non_coherent noncoherent noperspective null nullptr of
    operator package packoffset partition pass patch pixelfragment precise
    precision premerge priv protected pub public readonly ref regardless register
    reinterpret_cast require resource restrict self set shared sizeof smooth
    snorm static static_assert static_cast std subroutine super target template
    this thread_local throw trait try type typedef typeid typename typeof union
    unless unorm unsafe unsized use using varying virtual volatile wgsl where
    with writeonly yield
'''.split())
# Types and aliases, enumerants, built-in values, built-in functions and the
# named members of their result structs (WGSL spec §§ 3.8, 6, 13.3.1.1, 17).
PREDECLARED = set('''
    bool i32 u32 f32 f16 array atomic ptr buffer sampler sampler_comparison
    texture_1d texture_2d texture_2d_array texture_3d texture_cube
    texture_cube_array texture_multisampled_2d texture_external texture_depth_2d
    texture_depth_2d_array texture_depth_cube texture_depth_cube_array
    texture_depth_multisampled_2d texture_storage_1d texture_storage_2d
    texture_storage_2d_array texture_storage_3d

    function private workgroup uniform storage immediate handle read write read_write
    r8unorm r8snorm r8uint r8sint r16unorm r16snorm r16uint r16sint r16float
    rg8unorm rg8snorm rg8uint rg8sint rg16unorm rg16snorm rg16uint rg16sint rg16float
    rgba8unorm rgba8snorm rgba8uint rgba8sint rgba16unorm rgba16snorm rgba16uint
    rgba16sint rgba16float r32uint r32sint r32float rg32uint rg32sint rg32float
    rgba32uint rgba32sint rgba32float bgra8unorm rgb10a2unorm rgb10a2uint rg11b10ufloat
    perspective linear flat center centroid sample first either less greater off info
    warning error

    vertex_index instance_index clip_distances position front_facing frag_depth
    primitive_index sample_index sample_mask local_invocation_id local_invocation_index
    global_invocation_id global_invocation_index workgroup_id workgroup_index
    num_workgroups subgroup_invocation_id subgroup_size subgroup_id num_subgroups

    bitcast all any select arrayLength abs acos acosh asin asinh atan atanh atan2
    ceil clamp cos cosh countLeadingZeros countOneBits countTrailingZeros cross
    degrees determinant distance dot dot4U8Packed dot4I8Packed exp exp2 extractBits
    faceForward firstLeadingBit firstTrailingBit floor fma fract frexp insertBits
    inverseSqrt ldexp length log log2 max min mix modf normalize pow quantizeToF16
    radians reflect refract reverseBits round saturate sign sin sinh smoothstep
    sqrt step tan tanh transpose trunc dpdx dpdxCoarse dpdxFine dpdy dpdyCoarse
    dpdyFine fwidth fwidthCoarse fwidthFine
    textureDimensions textureGather textureGatherCompare textureLoad textureNumLayers
    textureNumLevels textureNumSamples textureSample textureSampleBias textureSampleCompare
    textureSampleCompareLevel textureSampleGrad textureSampleLevel
    textureSampleBaseClampToEdge textureStore atomicLoad atomicStore atomicAdd atomicSub
    atomicMax atomicMin atomicAnd atomicOr atomicXor atomicExchange atomicCompareExchangeWeak
    atomicStoreMin atomicStoreMax
    pack4x8snorm pack4x8unorm pack4xI8 pack4xU8 pack4xI8Clamp pack4xU8Clamp pack2x16snorm
    pack2x16unorm pack2x16float unpack4x8snorm unpack4x8unorm unpack4xI8 unpack4xU8
    unpack2x16snorm unpack2x16unorm unpack2x16float storageBarrier textureBarrier
    workgroupBarrier workgroupUniformLoad subgroupAdd subgroupExclusiveAdd
    subgroupInclusiveAdd subgroupAll subgroupAnd subgroupAny subgroupBallot subgroupBroadcast
    subgroupBroadcastFirst subgroupElect subgroupMax subgroupMin subgroupMul
    subgroupExclusiveMul subgroupInclusiveMul subgroupOr subgroupShuffle subgroupShuffleDown
    subgroupShuffleUp subgroupShuffleXor subgroupXor quadBroadcast quadSwapDiagonal
    quadSwapX quadSwapY bufferView bufferArrayView bufferLength
'''.split())
PREDECLARED.update(f'vec{n}{suffix}' for n in '234' for suffix in ('', 'i', 'u', 'f', 'h'))
PREDECLARED.update(f'mat{c}x{r}{suffix}' for c, r in product('234', repeat=2)
                   for suffix in ('', 'f', 'h'))
FIXED_WORDS = KEYWORDS | RESERVED | PREDECLARED | BUILTIN_MEMBERS


def tokens(src):
    """The source's tokens, without comments and whitespace."""
    out, i, n = [], 0, len(src)
    while i < n:
        c = src[i]
        if c in BLANKSPACE:
            i += 1
        elif src.startswith('//', i):
            i += 2
            while i < n and src[i] not in LINE_BREAKS:
                i += 1
        elif src.startswith('/*', i):
            depth, i = 1, i + 2
            while depth:
                if src.startswith('/*', i):
                    depth, i = depth + 1, i + 2
                elif src.startswith('*/', i):
                    depth, i = depth - 1, i + 2
                elif i >= n:
                    raise ValueError('unterminated comment')
                else:
                    i += 1
        elif not c.isascii():
            raise ValueError(f'unsupported WGSL code character {c!r}')
        else:
            m = WORD.match(src, i) or (NUMBER.match(src, i) if c in '.0123456789' else None)
            if m:
                tok = m.group(0)
            else:
                tok = next((p for p in PUNCT if src.startswith(p, i)), c)
            out.append(tok)
            i += len(tok)
    return out


def joins(prev, tok):
    """Whether the two tokens read back as themselves with no space between."""
    try:
        return tokens(prev + tok) == [prev, tok]
    except ValueError:  # '/' '*' opens a comment
        return False


def after_group(toks, i):
    """Skip balanced parentheses, brackets or braces."""
    closes = [GROUPS[toks[i]]]
    while closes:
        i += 1
        tok = toks[i]
        if tok in GROUPS:
            closes.append(GROUPS[tok])
        elif tok in GROUPS.values():
            if tok != closes.pop():
                raise ValueError(f'unexpected {tok!r} in group')
    return i + 1


def declaration_tokens(toks):
    """Hide attributes and directives from the collector, keeping stage markers."""
    visible, protected = [], []
    i = 0
    while i < len(toks):
        if toks[i] == '@':
            attr = identifier(toks, i + 1)
            end = i + 2
            if toks[end:end + 1] == ['(']:
                end = after_group(toks, end)
            if attr in STAGES:
                visible.append(i)
        elif toks[i] in DIRECTIVES:
            end = toks.index(';', i) + 1
        else:
            visible.append(i)
            i += 1
            continue
        protected.append((i, end))
        i = end
    code = ['@' + toks[i + 1] if toks[i] == '@' else toks[i] for i in visible]
    return code, visible, protected


def identifier(toks, i):
    name = toks[i]
    if not WORD.fullmatch(name) or name == '_' or name.startswith('__'):
        raise ValueError(f'expected identifier, got {name!r}')
    return name


def after_template(toks, i):
    """Skip a type or var template, ignoring angles inside nested groups."""
    depth = 0
    while True:
        tok = toks[i]
        if tok in ('(', '['):
            i = after_group(toks, i)
            continue
        if tok == '<':
            depth += 1
        elif tok in ('>', '>>'):
            depth -= len(tok)
            if depth == 0:
                return i + 1
        if depth < 0 or tok in (':', ';', ')', ']', '{', '}'):
            raise ValueError(f'unexpected {tok!r} in template')
        i += 1


def after_type(toks, i):
    identifier(toks, i)
    end = i + 1
    return after_template(toks, end) if toks[end] == '<' else end


def collect_fields(toks, i, opening, names):
    """Collect NAME : TYPE entries in a struct body or parameter list."""
    if toks[i] != opening:
        raise ValueError(f'expected {opening!r} before fields')
    close = GROUPS[opening]
    i += 1
    while toks[i] != close:
        name = identifier(toks, i)
        if toks[i + 1] != ':':
            raise ValueError(f'expected colon after {name!r}')
        names.add(name)
        i = after_type(toks, i + 2)
        if toks[i] == ',':
            i += 1
        elif toks[i] != close:
            raise ValueError(f'expected comma or {close!r} after {name!r}')
    return i + 1


def value_name(toks, i):
    kind = toks[i]
    j = i + 1
    if kind == 'var' and toks[j] == '<':
        j = after_template(toks, j)
    name = identifier(toks, j)
    following = ('=',) if kind == 'alias' else (':', '=')
    if toks[j + 1] not in following:
        raise ValueError(f'unrecognized {kind} declaration of {name!r}')
    return name


def collect_declarations(toks):
    """Recognize declaration sites without parsing statements or expressions."""
    names, members, overrides, entries = set(), set(), set(), []
    i = 0
    while i < len(toks):
        stage = toks[i].startswith('@')
        if stage:
            i += 1
            if toks[i] != 'fn':
                raise ValueError('expected function after stage attribute')
        kind = toks[i]
        if kind == 'fn':
            names.add(identifier(toks, i + 1))
            if stage:
                entries.append(i + 1)
            i = collect_fields(toks, i + 2, '(', names)
            if toks[i] == '->':
                i = after_type(toks, i + 1)
            if toks[i] != '{':
                raise ValueError('expected function body')
            end = after_group(toks, i)
            for j in range(i + 1, end - 1):
                if toks[j] in LOCAL_DECLS:
                    names.add(value_name(toks, j))
            i = end
        elif kind == 'struct':
            names.add(identifier(toks, i + 1))
            i = collect_fields(toks, i + 2, '{', members)
        elif kind in LOCAL_DECLS or kind in ('override', 'alias', 'const_assert'):
            if kind != 'const_assert':
                name = value_name(toks, i)
                names.add(name)
                if kind == 'override':
                    overrides.add(name)
            i = toks.index(';', i) + 1
        elif kind == ';':
            i += 1
        else:
            raise ValueError(f'unrecognized module declaration starting with {kind!r}')
    return names | members, members | BUILTIN_MEMBERS, overrides, entries


def check_member_access(toks, members):
    """Check member spellings and leading-dot numbers without using NUMBER."""
    prev = None
    for tok in toks:
        if tok.startswith('.') and len(tok) > 1 and tok[1] not in '0123456789':
            raise ValueError(f'invalid leading-dot numeric token {tok!r}')
        if prev == '.' and WORD.fullmatch(tok) and tok not in members and not SWIZZLE.fullmatch(tok):
            raise ValueError(f'undeclared struct member {tok!r}')
        prev = tok


def fixed(name):
    return name in FIXED_WORDS or SWIZZLE.fullmatch(name) is not None


def short_names(existing):
    for length in count(1):
        for letters in product(ascii_letters, repeat=length):
            name = ''.join(letters)
            if name not in existing and not fixed(name):
                yield name


def minify(src):
    toks = tokens(src)
    code, visible, protected = declaration_tokens(toks)
    names, members, external, entries = collect_declarations(code)
    check_member_access(toks, members)
    if [code[i] for i in entries] != ['main']:
        raise ValueError('expected one stage entry point named main')
    entry = visible[entries[0]]
    freq = Counter(toks)
    for start, end in protected:
        # These three attributes contain names from their own syntax. Other
        # attributes can refer to declarations, e.g. @workgroup_size(width).
        if toks[start] == '@' and toks[start + 1] not in ('builtin', 'interpolate', 'diagnostic'):
            external.update(names.intersection(toks[start + 2:end]))
    eligible = sorted((n for n in names - external if n != 'main' and not fixed(n)),
                      key=lambda n: (-freq[n], n))
    rename = dict(zip(eligible, short_names(freq)))
    renamed = [rename.get(t, t) for t in toks]
    for start, end in protected:
        renamed[start:end] = toks[start:end]

    out = [renamed[0]]
    for prev, tok in zip(renamed, renamed[1:]):
        out.append(tok if joins(prev, tok) else ' ' + tok)
    small = ''.join(out)
    readback = tokens(small)
    output_code, _, _ = declaration_tokens(readback)
    _, output_members, _, _ = collect_declarations(output_code)
    check_member_access(readback, output_members)
    inverse = {new: old for old, new in rename.items()}
    if (readback != renamed or len(inverse) != len(rename) or inverse.keys() & freq.keys()
            or [inverse.get(t, t) for t in readback] != toks):
        raise ValueError('minified WGSL failed the inverse token check')
    if any(new != old and fixed(new) for old, new in zip(toks, readback)):
        raise ValueError('minified WGSL introduced a protected spelling')
    if readback[entry] != 'main' or any(readback[a:b] != toks[a:b] for a, b in protected):
        raise ValueError('minified WGSL changed an entry point, attribute or directive')
    return small


def array_bytes(match):
    data = bytes(int(b, 16) for b in re.findall(r'0x([0-9a-fA-F]{2})', match.group(5)))
    if len(data) != int(match.group(3)):
        raise ValueError(match.group(2) + ': array length does not match WGSL bytes')
    return data


def rewrite(match):
    src = array_bytes(match)
    if not src.endswith(b'\0'):
        raise ValueError(match.group(2) + ': expected NUL-terminated WGSL')
    try:
        data = minify(src[:-1].decode()).encode() + b'\0'
    except IndexError as error:
        raise ValueError(match.group(2) + ': truncated WGSL declaration or group') from error
    except ValueError as error:
        raise ValueError(f'{match.group(2)}: {error}') from error
    rows = ',\n    '.join(','.join('0x%02x' % b for b in data[i:i + 16]) for i in range(0, len(data), 16))
    return '%s%d%s\n    %s,\n%s' % (match.group(1), len(data), match.group(4), rows, match.group(6))


for path in sys.argv[1:]:
    with open(path) as f:
        text = f.read()
    text, array_count = ARRAY.subn(rewrite, text)
    if array_count == 0:
        sys.exit(path + ': no WGSL source arrays found')
    for match in ARRAY.finditer(text):
        array_bytes(match)
    with open(path, 'w') as f:
        f.write(text)
