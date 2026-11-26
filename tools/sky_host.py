"""Expose the sky fragment functions to the offline C++ sampler. Keep their maths in GLSL."""
import hashlib
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
shaders = root / "src/graphics/shaders"


def source(path):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)


def blocks(path, tag):
    return dict(re.findall(r"^@" + tag + r" (\w+)\n(.*?)^@end", source(path), re.M | re.S))


def host(code):
    code = re.sub(r"^@.*$|^layout\([^\n]*$", "", code, flags=re.M)
    code = re.sub(r"\bout (\w+) (\w+)", r"\1 &\2", code)
    code = re.sub(r"\b(\d+\.\d+(?:e[-+]?\d+)?)\b", r"\1f", code)
    return code.replace("flux.length()", "ECLIPSE_FLUX_TABLE_SIZE")


def located(path, tag):
    """(name, start, end, text, fail) for each block, comments blanked but lines kept."""
    text = re.sub(r"/\*.*?\*/|//[^\n]*", lambda m: "\n" * m[0].count("\n"), path.read_text(), flags=re.S)
    for m in re.finditer(r"^@" + tag + r" (\w+)\n(.*?)^@end", text, re.M | re.S):
        def fail(pos, why):
            sys.exit("%s:%d: %s" % (path.relative_to(root), text.count("\n", 0, pos) + 1, why))
        yield m[1], m.start(2), m.end(2), text, fail


def check_literals(start, end, text, fail):
    """host() suffixes d.d and d.de-d; any other float literal would stay a C++ double."""
    for m in re.finditer(r"(?<![\w.])(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?\w*", text[start:end]):
        if not re.fullmatch(r"\d+\.\d+(?:e[-+]?\d+)?|\d+[uU]?|0[xX][0-9a-fA-F]+[uU]?|"
                            r"(?:\d+\.\d*|\.\d+|\d+)(?:[eE][-+]?\d+)?[fF]", m[0]):
            fail(start + m.start(), "float literal %s is not translated; write it as d.d or d.de-d" % m[0])


def check_frag(start, end, text, fail):
    """Each write of frag becomes a return: it must end main on its path."""
    def match(i, step):
        depth, pair = 0, {"{": 1, "}": -1, "(": 1, ")": -1}
        while True:
            depth += pair.get(text[i], 0) * step
            if depth == 0:
                return i
            i += step

    def ws(i):
        return len(text) - len(text[i:].lstrip())

    body = re.compile(r"\bvoid main\(\)\s*\{").search(text, start, end)
    close = match(body.end() - 1, 1)
    for w in re.compile(r"\bfrag\s*=(?!=)").finditer(text, start, end):
        if not body.end() <= w.start() < close:
            fail(w.start(), "frag is written outside main")
        i = ws(text.index(";", w.start()) + 1)
        while i != close:
            opener = text[:match(i, -1)].rstrip() if text[i] == "}" else ""
            head = text[:match(len(opener) - 1, -1)].rstrip() if opener.endswith(")") else opener
            if not re.search(r"\b(if|else)$", head):
                fail(w.start(), "frag is written before more code on its path, so the host would return early")
            i = ws(i + 1)
            while re.match(r"else\b", text[i:]):
                i = ws(i + 4)
                if re.match(r"if\s*\(", text[i:]):
                    i = ws(match(ws(i + 2), 1) + 1)
                if text[i] != "{":
                    fail(i, "an else branch without braces")
                i = ws(match(i, 1) + 1)


common = blocks(shaders / "sky_common.glsl", "block")
stages = blocks(shaders / "sky.glsl", "fs")
uniforms = common["sky_uniforms"].split("{", 1)[1].split("}", 1)[0]
used = ("sky_view_map", "sky_table_sizes", "sky_atmosphere", "sky_transmittance_lookup",
        "sky_view_lookup", "meter")
for name, start, end, text, fail in located(shaders / "sky_common.glsl", "block"):
    if name in used:
        check_literals(start, end, text, fail)
    if name == "sky_uniforms":
        tables = source(root / "tests/sky_tables.cpp")
        for m in re.finditer(r"\b\w+\s+(\w+)(?:\[\d+\])?;", text[start:end]):
            if not re.search(r"(?<![\w.])%s\s*=(?!=)|\bmemcpy\(%s\b" % (m[1], m[1]), tables):
                fail(start + m.start(1), "uniform %s is not set by tests/sky_tables.cpp" % m[1])
for name, start, end, text, fail in located(shaders / "sky.glsl", "fs"):
    check_literals(start, end, text, fail)
    check_frag(start, end, text, fail)
code = uniforms + "".join(host(common[b]) for b in used)
# Integrate the analytic coronal loss in double, before shader literal rounding.
corona = blocks(shaders / "scene.glsl", "block")["corona_mean"]
code += corona.replace("float ", "double ")
for name, body in stages.items():
    # Each pass has its own STEPS and helpers. Returning the colour lets a
    # texture evaluate its texels on demand, including nested texture reads.
    body = host(body).replace("void main()", "vec4 shade(vec2 gl_FragCoord)")
    code += "\nnamespace " + name + " {\n" + body.replace("frag =", "return") + "\n}\n"

# Fingerprint the reduction inputs, ignoring comments and whitespace. Include
# the eclipse geometry, corona integral, uniform wiring and reduction method.
world = root / "src/world"
sky = source(world / "sky.c")
inputs = [code, source(world / "sky.h"), source(world / "eclipse.h"), source(world / "eclipse.c"),
          sky[sky.index("f32 sky_corona_beam_share"):sky.index("f32 sky_source_illuminance")],
          sky[sky.index("static f32 ground_sample"):], source(root / "src/graphics/sky.c"),
          source(root / "tests/sky_tables.cpp")]
digest = hashlib.sha256("\n".join("".join(s.split()) for s in inputs).encode()).hexdigest()
sky_file = world / "sky.c"
rows = re.compile(r"(?<=static const ground_light_row_t ground_light\[\] = \{\n).*?(?=^};)", re.S | re.M)
if sys.argv[1:] == ["--check"]:
    block = rows.search(sky_file.read_text())
    if not block or not block[0].startswith("/* Ground light inputs " + digest + "."):
        sys.exit("Ground light inputs changed. Regenerate with make -C tests ground-light")
elif sys.argv[1:] == ["--install"]:
    data = sys.stdin.read()
    if not data.startswith("/* Ground light inputs " + digest + ".") or not data.endswith("},\n") or re.search(r"\b(nan|inf)f\b", data):
        sys.exit("Incomplete or stale ground-light output")
    old = sky_file.read_text()
    new, count = rows.subn(lambda _: data, old)
    if count != 1:
        sys.exit("Cannot locate the ground_light initializer in sky.c")
    if new != old:
        tmp = sky_file.with_suffix(".c.tmp")
        tmp.write_text(new)
        tmp.replace(sky_file)
elif not sys.argv[1:]:
    print('#define GROUND_INPUTS "' + digest + '"')
    print(code)
else:
    sys.exit("usage: sky_host.py [--check|--install]")
