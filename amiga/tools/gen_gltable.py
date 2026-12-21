"""Generates a table of GL functions for the Amiga build from glad's header.

The port calls OpenGL through glad's function pointers (glad_glBegin, ...). The Amiga layer fills those pointers
itself instead of gladLoadGL. This script writes, for every GL function the port's sources name:

  null   gl_null.cpp:  a stub with the exact signature that does nothing and returns 0 / nullptr, and
         GlNull_InstallDefaults() setting every pointer to its stub (headless builds and tests).
  minigl (--minigl DISPATCH_H C_OUT CPP_OUT): for every used function that minigl68k's dispatch header defines
         (`#define glX MGLD_glX`), a C thunk calling it (C_OUT, compiled against the MiniGL headers only) and
         GlMiniGL_InstallThunks() (CPP_OUT, compiled against glad) pointing glad's pointers at them. The two files
         share one table in name order. Functions MiniGL lacks keep what was installed before (the null stubs or
         the hand-written emulation in amiga/src/gl_minigl_emul.cpp).

The used set is the gl* identifiers found in port/src and port/game that glad declares, so the table follows
upstream without editing. Stubs that must keep state (texture sizes, ids) are written by hand (amiga/src).
"""
import argparse
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GLAD = ROOT / 'port' / 'third_party' / 'glad' / 'include' / 'glad' / 'gl.h'
SOURCES = [ROOT / 'port' / 'src', ROOT / 'port' / 'game']

TYPEDEF = re.compile(r'^typedef (.+?) \(GLAD_API_PTR \*PFN(GL[A-Z0-9_]+)PROC\)\((.*)\);$')


def used_names():
    names = set()
    for base in SOURCES:
        for path in sorted(base.rglob('*')):
            if path.suffix in ('.cpp', '.h'):
                names.update(re.findall(r'\bgl[A-Z][A-Za-z0-9]*\b', path.read_text(errors='replace')))
    return names


def glad_functions():
    funcs = {}
    for line in GLAD.read_text().splitlines():
        m = TYPEDEF.match(line.strip())
        if m:
            ret, upper, params = m.groups()
            funcs[upper] = (ret.strip(), params.strip())
    by_name = {}
    for line in GLAD.read_text().splitlines():
        m = re.match(r'^GLAD_API_CALL PFN(GL[A-Z0-9_]+)PROC glad_(gl[A-Za-z0-9]+);$', line.strip())
        if m and m.group(1) in funcs:
            by_name[m.group(2)] = funcs[m.group(1)]
    return by_name


def unnamed(params):
    """'GLenum mode, const GLfloat * v' -> 'GLenum, const GLfloat *' (stubs ignore their arguments)."""
    if params in ('', 'void'):
        return 'void'
    out = []
    for p in params.split(','):
        p = p.strip()
        m = re.match(r'^(.*?)([A-Za-z_][A-Za-z0-9_]*)$', p)
        out.append(m.group(1).strip() if m and m.group(1).strip() else p)
    return ', '.join(out)


def write_if_changed(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def params_named(params):
    """'GLenum mode, const GLfloat * v' -> (['GLenum a0', 'const GLfloat * a1'], ['a0', 'a1'])."""
    if params in ('', 'void'):
        return ['void'], []
    decls, names = [], []
    for i, t in enumerate(unnamed(params).split(', ')):
        decls.append(f'{t} a{i}')
        names.append(f'a{i}')
    return decls, names


KHRONOS = {'khronos_int8_t': 'signed char', 'khronos_uint8_t': 'unsigned char', 'khronos_int16_t': 'short',
           'khronos_uint16_t': 'unsigned short', 'khronos_int32_t': 'int', 'khronos_uint32_t': 'unsigned int',
           'khronos_float_t': 'float', 'khronos_intptr_t': 'long', 'khronos_ssize_t': 'long',
           'khronos_int64_t': 'long long', 'khronos_uint64_t': 'unsigned long long'}


def glad_primitives():
    """GL type name -> the C primitive glad's header gives it (GLboolean -> unsigned char, GLsizei -> int, ...)."""
    prims = {}
    for line in GLAD.read_text().splitlines():
        m = re.match(r'^typedef (.+?) (GL[A-Za-z0-9]+);$', line.strip())
        if m and m.group(2) != 'GLvoid':
            prims[m.group(2)] = KHRONOS.get(m.group(1), m.group(1))
    return prims


def split_type(t):
    """'const GLfloat *' -> (True, 'GLfloat')"""
    return '*' in t, re.sub(r'\bconst\b|\*', '', t).strip()


def thunk_params(params, prims):
    """Parameters of a thunk in glad's primitive types, and the arguments converted to MiniGL's types."""
    if params in ('', 'void'):
        return ['void'], []
    decls, args = [], []
    for i, t in enumerate(unnamed(params).split(', ')):
        ptr, base = split_type(t)
        if ptr:   # every pointer is just an address; MiniGL's older entry points lack `const`
            decls.append(f'{"const " if "const" in t else ""}void *a{i}')
            args.append(f'(void *)a{i}')
        else:
            decls.append(f'{prims.get(base, base)} a{i}')
            args.append(f'({base})a{i}' if base in prims else f'a{i}')
    return decls, args


# MiniGL functions the game does not call but gl_minigl_emul.cpp does (its wrappers cannot include MiniGL's headers,
# which clash with glad's). (field of struct MglExtra in amiga/src/gl_minigl_emul.h, MiniGL name, C parameters).
EXTRAS = [
    ('ActiveTextureARB', 'glActiveTextureARB', ['unsigned int']),
    ('LightModelf', 'glLightModelf', ['unsigned int', 'float']),
    ('ArrayElement', 'glArrayElement', ['int']),
    ('ColorPointer', 'glColorPointer', ['int', 'unsigned int', 'int', 'const void *']),
    ('Hint', 'glHint', ['unsigned int', 'unsigned int']),
]


# Calls that change nothing MiniGL draws: they may run while a block is held back (gl_minigl_emul.cpp)
QUERIES = {'glGetError', 'glGetFloatv', 'glGetIntegerv', 'glGetBooleanv', 'glGetString', 'glIsEnabled',
           'glGetTexLevelParameteriv', 'glGetTexParameteriv'}


# Calls that change MiniGL's matrices: their thunks call MglBridge_TouchMatrix() (a held block drawn, then the
# bridge's matrix generation bumped: its copies of the matrices are read again, features/minigl-rework step 5)
MATRIX = {'glFrustum', 'glLoadIdentity', 'glLoadMatrixd', 'glLoadMatrixf', 'glMultMatrixd', 'glMultMatrixf', 'glOrtho',
          'glPopMatrix', 'glPushMatrix', 'glRotated', 'glRotatef', 'glScaled', 'glScalef', 'glTranslated',
          'glTranslatef'}


def write_minigl(dispatch_h, c_out, cpp_out, glad, used):
    have = set(re.findall(r'^#define (gl[A-Z][A-Za-z0-9]*) MGLD_', dispatch_h.read_text(), re.M))
    names = sorted(n for n in used if n in glad and n in have)
    for n in names:   # a matrix call outside MATRIX would leave the bridge's copies of the matrices stale
        if re.search(r'Matrix|Rotate|Scale|Translate|Ortho|Frustum', n) and n not in MATRIX and n != 'glMatrixMode':
            raise SystemExit(f'gen_gltable: {n} looks like a matrix call: add it to MATRIX (or to the exceptions)')
    for _, mgl, _ in EXTRAS:
        if mgl not in have:
            raise SystemExit(f'gen_gltable: {mgl} is not in the dispatch header')
    c = ['/* Generated by amiga/tools/gen_gltable.py --minigl: C thunks onto minigl68k\'s dispatch (MGLD_gl*).',
         ' * The thunks have glad\'s calling signature (glad\'s primitive types: GLboolean is unsigned char here, unsigned',
         ' * int in MiniGL\'s header), because the game calls them through glad\'s function pointer types; the arguments',
         ' * are converted to MiniGL\'s own types at the call.',
         ' * Every thunk but the pure queries first calls MglBridge_Touch() (gl_minigl_emul.cpp): a glBegin block the',
         ' * bridge holds back is drawn, and its deferred state applied, before anything else reaches MiniGL.',
         ' * The matrix calls call MglBridge_TouchMatrix() instead: the same, and the bridge\'s copies of the matrices',
         ' * are read again. */',
         '#include <libraries/minigl_dispatch.h>', '', 'extern void MglBridge_Touch(void);',
         'extern void MglBridge_TouchMatrix(void);', '']
    prims = glad_primitives()
    for n in names:
        ret, params = glad[n]
        decls, args = thunk_params(params, prims)
        call = f'{n}({", ".join(args)})'
        if n in MATRIX:
            call = f'(MglBridge_TouchMatrix(), {call})'
        elif n not in QUERIES:
            call = f'(MglBridge_Touch(), {call})'
        rptr, rbase = split_type(ret)
        if ret == 'void':
            c.append(f'static void t_{n}({", ".join(decls)}) {{ {call}; }}')
        elif rptr:
            c.append(f'static void *t_{n}({", ".join(decls)}) {{ return (void *){call}; }}')
        else:
            rp = prims.get(rbase, rbase)
            c.append(f'static {rp} t_{n}({", ".join(decls)}) {{ return ({rp}){call}; }}')
    for _, mgl, ptypes in EXTRAS:
        decls = ', '.join(f'{t} a{i}' for i, t in enumerate(ptypes))
        args = ', '.join(f'a{i}' for i in range(len(ptypes)))
        c.append(f'static void t_{mgl}({decls}) {{ MglBridge_Touch(); {mgl}({args}); }}')
    c += ['', f'void *const MglBridge_Table[{len(names)}] = {{']
    c += [f'    (void *)t_{n},' for n in names]
    c += ['};', '', f'void *const MglBridge_Extra[{len(EXTRAS)}] = {{']
    c += [f'    (void *)t_{mgl},' for _, mgl, _ in EXTRAS]
    c += ['};', '']
    cpp = ['// Generated by amiga/tools/gen_gltable.py --minigl: glad pointers -> the C thunks onto minigl68k.',
           '#include <glad/gl.h>', '#include "gl_minigl_emul.h"', '',
           f'extern "C" void* const MglBridge_Table[{len(names)}];',
           f'extern "C" void* const MglBridge_Extra[{len(EXTRAS)}];', '', 'MglExtra g_mglx;', '',
           '// The GL functions minigl68k has, in glad\'s pointer table; and the extras the emulation calls.',
           'void GlMiniGL_InstallThunks() {']
    cpp += [f'    glad_{n} = (PFN{n.upper()}PROC)MglBridge_Table[{i}];' for i, n in enumerate(names)]
    for i, (field, _, ptypes) in enumerate(EXTRAS):
        cpp.append(f'    g_mglx.{field} = (void (*)({", ".join(ptypes)}))MglBridge_Extra[{i}];')
    cpp += ['}', f'// {len(names)} of {len([u for u in used if u in glad])} functions; the rest: '
            + ' '.join(sorted(u for u in used if u in glad and u not in have)), '']
    write_if_changed(c_out, '\n'.join(c))
    write_if_changed(cpp_out, '\n'.join(cpp))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('output', type=Path, nargs='?')
    parser.add_argument('--minigl', nargs=3, type=Path, metavar=('DISPATCH_H', 'C_OUT', 'CPP_OUT'))
    args = parser.parse_args()
    glad = glad_functions()
    if args.minigl:
        write_minigl(*args.minigl, glad, used_names())
        return
    names = sorted(n for n in used_names() if n in glad)
    lines = ['// Generated by amiga/tools/gen_gltable.py from glad/gl.h and the gl* names in port/src, port/game.',
             '#include <glad/gl.h>', '', 'namespace {']
    for name in names:
        ret, params = glad[name]
        body = '' if ret == 'void' else ' return 0; '
        lines.append(f'{ret} GLAD_API_PTR null_{name}({unnamed(params)}) {{{body}}}')
    lines += ['}  // namespace', '', '// Every GL function the port uses -> a stub that does nothing.',
              'void GlNull_InstallDefaults() {']
    lines += [f'    glad_{n} = null_{n};' for n in names]
    lines += ['}', f'// {len(names)} functions', '']
    write_if_changed(args.output, '\n'.join(lines))


if __name__ == '__main__':
    main()
