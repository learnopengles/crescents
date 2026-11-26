"""Path-traced reference for the eclipse shadow, in Blender Cycles.

Run: blender -b --python tools/blender_reference.py -- --obj casters.obj
         --params params.json --cx X --cz Z --side S --size PX --samples SPP
         --out lit.pgm

Writes the share of the visible sun's light that reaches each point of a
ground square (world x, z), the same quantity as `shadow_reference pinhole`.
The project is Y up; Blender is Z up: blender = (x, -z, y) for every vector.
"""
import argparse
import json
import math
import os
import sys
import time

import bpy
import numpy as np
from mathutils import Matrix, Vector

# Cycles loses most of a mesh light's samples once it is farther than about
# 3e4 m (measured with Blender 5.2: the unshadowed ground drops to a third and
# turns noisy and banded between 2e4 and 4e4 m, on GPU and CPU alike). 1e4 m is
# clean. Sun and moon are centred on the ground square, so within the square
# the parallax shifts a shadow by under a millimetre.
SUN_DISTANCE = 1.0e4
MOON_DISTANCE = 0.9 * SUN_DISTANCE
DISC_SIDES = 256


def to_blender(v):
    return Vector((v[0], -v[2], v[1]))


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    p = argparse.ArgumentParser(prog="blender_reference.py")
    p.add_argument("--obj", required=True)
    p.add_argument("--params", required=True)
    p.add_argument("--cx", type=float, required=True)
    p.add_argument("--cz", type=float, required=True)
    p.add_argument("--side", type=float, required=True)
    p.add_argument("--size", type=int, required=True)
    p.add_argument("--samples", type=int, required=True)
    p.add_argument("--out", required=True)
    return p.parse_args(argv)


def diffuse_material(name, grey):
    m = bpy.data.materials.new(name)
    nodes = m.node_tree.nodes
    nodes.clear()
    bsdf = nodes.new("ShaderNodeBsdfDiffuse")
    bsdf.inputs["Color"].default_value = (grey, grey, grey, 1)
    bsdf.inputs["Roughness"].default_value = 1.0
    out = nodes.new("ShaderNodeOutputMaterial")
    m.node_tree.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return m


def sun_material(u, v, scale):
    """Emission I = 1 - U(1 - mu) - V(1 - mu^2), mu = sqrt(max(0, 1 - r2)),
    r2 from object-space coordinates of a unit disc in its local XY plane."""
    m = bpy.data.materials.new("sun")
    m.cycles.emission_sampling = "FRONT_BACK"
    nt = m.node_tree
    nodes, links = nt.nodes, nt.links
    nodes.clear()

    def math_node(op, a, b=None):
        n = nodes.new("ShaderNodeMath")
        n.operation = op
        for i, x in enumerate((a, b)):
            if x is None:
                continue
            if isinstance(x, (int, float)):
                n.inputs[i].default_value = x
            else:
                links.new(x, n.inputs[i])
        return n.outputs[0]

    coord = nodes.new("ShaderNodeTexCoord")
    sep = nodes.new("ShaderNodeSeparateXYZ")
    links.new(coord.outputs["Object"], sep.inputs[0])
    r2 = math_node("ADD", math_node("MULTIPLY", sep.outputs["X"], sep.outputs["X"]),
                   math_node("MULTIPLY", sep.outputs["Y"], sep.outputs["Y"]))
    mu = math_node("SQRT", math_node("MAXIMUM", math_node("SUBTRACT", 1.0, r2), 0.0))
    one_minus_mu = math_node("SUBTRACT", 1.0, mu)
    one_minus_mu2 = math_node("SUBTRACT", 1.0, math_node("MULTIPLY", mu, mu))
    intensity = math_node("SUBTRACT",
                          math_node("SUBTRACT", 1.0, math_node("MULTIPLY", one_minus_mu, u)),
                          math_node("MULTIPLY", one_minus_mu2, v))
    strength = math_node("MULTIPLY", intensity, scale)
    emit = nodes.new("ShaderNodeEmission")
    emit.inputs["Color"].default_value = (1, 1, 1, 1)
    links.new(strength, emit.inputs["Strength"])
    out = nodes.new("ShaderNodeOutputMaterial")
    links.new(emit.outputs["Emission"], out.inputs["Surface"])
    return m


def disc_object(name, centre, radius, right, up, material):
    """Filled 256-gon of unit radius in local XY, scaled to `radius`, local X/Y
    along `right`/`up` (so local +Z = right x up points back at the origin)."""
    verts = [(0.0, 0.0, 0.0)] + [(math.cos(2 * math.pi * i / DISC_SIDES),
                                  math.sin(2 * math.pi * i / DISC_SIDES), 0.0)
                                 for i in range(DISC_SIDES)]
    faces = [(0, 1 + i, 1 + (i + 1) % DISC_SIDES) for i in range(DISC_SIDES)]
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces)
    mesh.materials.append(material)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    z = right.cross(up).normalized()
    if z.dot(centre) > 0:  # centres lie ~D from the origin, so this holds for any square
        raise SystemExit(f"{name}: disc normal does not face the origin")
    rot = Matrix((right, up, z)).transposed().to_4x4()
    obj.matrix_world = Matrix.Translation(centre) @ rot @ Matrix.Diagonal((radius, radius, radius, 1))
    return obj


def import_casters(path):
    before = set(bpy.data.objects)
    bpy.ops.wm.obj_import(filepath=path, forward_axis="NEGATIVE_Z", up_axis="Y")
    objs = [o for o in bpy.data.objects if o not in before]
    if len(objs) != 1:
        raise SystemExit(f"OBJ import produced {len(objs)} objects, expected 1")
    obj = objs[0]
    # Fail loudly unless the importer gave blender = (x, -z, y): compare the
    # first vertices of the file, including one off the ground, with the mesh.
    expected = []
    with open(path) as f:
        for line in f:
            if line.startswith("v "):
                expected.append([float(t) for t in line.split()[1:4]])
                if len(expected) == 8:
                    break
    mw = obj.matrix_world
    for i, v in enumerate(expected):
        got = mw @ obj.data.vertices[i].co
        want = to_blender(v)
        if (got - want).length > 1e-5:
            raise SystemExit(f"OBJ axis check failed at vertex {i}: world {v} -> {tuple(got)},"
                             f" expected {tuple(want)}")
    if not any(abs(v[1]) > 1e-3 for v in expected):
        raise SystemExit("OBJ axis check: no off-ground vertex among the first 8")
    print(f"casters: {len(obj.data.vertices)} vertices, {len(obj.data.polygons)} faces;"
          f" axis check ok (vertex 0 {expected[0]} -> {tuple(mw @ obj.data.vertices[0].co)})")
    return obj


def setup_cycles(scene, args):
    scene.render.engine = "CYCLES"
    c = scene.cycles
    prefs = bpy.context.preferences.addons["cycles"].preferences
    device, metal = "CPU", []
    try:
        prefs.compute_device_type = "METAL"
        prefs.get_devices()
        metal = [d for d in prefs.devices if d.type == "METAL"]
        for d in prefs.devices:
            d.use = d.type == "METAL"
        if metal:
            device = "GPU"
    except TypeError:
        pass
    c.device = device
    print("cycles device:", "GPU (Metal: " + ", ".join(d.name for d in metal) + ")"
          if device == "GPU" else "CPU")
    c.max_bounces = 0
    c.diffuse_bounces = 0
    c.glossy_bounces = 0
    c.transmission_bounces = 0
    c.volume_bounces = 0
    c.transparent_max_bounces = 0
    c.caustics_reflective = False
    c.caustics_refractive = False
    c.use_denoising = False
    c.use_adaptive_sampling = False
    c.sample_clamp_direct = 0.0
    c.sample_clamp_indirect = 0.0
    c.light_sampling_threshold = 0.0
    c.pixel_filter_type = "BOX"
    c.filter_width = 1.0
    c.film_exposure = 1.0
    scene.render.film_transparent = False
    scene.render.resolution_x = args.size
    scene.render.resolution_y = args.size
    scene.render.resolution_percentage = 100
    scene.render.pixel_aspect_x = scene.render.pixel_aspect_y = 1
    scene.render.use_compositing = False
    scene.render.use_sequencer = False
    vs = scene.view_settings
    vs.view_transform = "Standard"
    vs.look = "None"
    vs.exposure = 0.0
    vs.gamma = 1.0
    im = scene.render.image_settings
    im.file_format = "OPEN_EXR"
    im.color_mode = "RGB"
    im.color_depth = "32"
    im.exr_codec = "ZIP"


def render(scene, samples, path):
    scene.cycles.samples = samples
    scene.render.filepath = path
    t = time.time()
    bpy.ops.render.render(write_still=True)
    seconds = time.time() - t
    img = bpy.data.images.load(path)
    w, h = img.size
    px = np.empty(w * h * 4, dtype=np.float32)
    img.pixels.foreach_get(px)
    bpy.data.images.remove(img)
    # Linear EXR, rows bottom-up; flip so row 0 is the image top.
    rgb = px.reshape(h, w, 4)[::-1, :, :3].astype(np.float64)
    return rgb.mean(axis=2), seconds


def write_pgm(path, lit):
    h, w = lit.shape
    data = np.round(lit * 65535).astype(">u2")
    with open(path, "wb") as f:
        f.write(f"P5\n{w} {h}\n65535\n".encode())
        f.write(data.tobytes())


def main():
    args = parse_args()
    with open(args.params) as f:
        p = json.load(f)
    if p.get("direct_flux", p["visible_flux"]) == 0:
        write_pgm(args.out, np.zeros((args.size, args.size)))
        return
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene

    sun_dir = to_blender(p["sun_dir"]).normalized()
    right = to_blender(p["right"]).normalized()
    up = to_blender(p["up"]).normalized()
    t, k = p["tan_radius"], p["moon_ratio"]
    mx, my = p["moon_x"], p["moon_y"]

    world = bpy.data.worlds.new("black")
    world.color = (0, 0, 0)
    if world.node_tree is None:
        world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0, 0, 0, 1)
        bg.inputs["Strength"].default_value = 0.0
    scene.world = world

    half = args.side
    gmesh = bpy.data.meshes.new("ground")
    gmesh.from_pydata([(-half, -half, 0), (half, -half, 0), (half, half, 0), (-half, half, 0)],
                      [], [(0, 1, 2, 3)])
    gmesh.materials.append(diffuse_material("white", 1.0))
    ground = bpy.data.objects.new("ground", gmesh)
    ground.location = (args.cx, -args.cz, 0.0)
    scene.collection.objects.link(ground)

    casters = import_casters(args.obj)
    casters.data.materials.clear()
    casters.data.materials.append(diffuse_material("black", 0.0))
    # Light on the ground is wanted, not the casters' black tops.
    casters.visible_camera = False

    sun_radius = SUN_DISTANCE * t
    anchor = Vector((args.cx, -args.cz, 0.0))
    disc_object("sun", anchor + SUN_DISTANCE * sun_dir, sun_radius, right, up,
                sun_material(p["limb_u"], p["limb_v"], 1.0 / (math.pi * t * t)))
    if mx * mx + my * my < (1 + k) ** 2:
        centre = anchor + MOON_DISTANCE * (sun_dir + t * (mx * right + my * up))
        disc_object("moon", centre, MOON_DISTANCE * t * k, right, up,
                    diffuse_material("moon", 0.0))
        print(f"moon: centre disc ({mx:.6f}, {my:.6f}), ratio {k}")
    else:
        print("moon: clear of the sun, skipped")

    cam_data = bpy.data.cameras.new("camera")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = args.side
    zs = [(casters.matrix_world @ v.co).z for v in casters.data.vertices]
    top = max(zs) if zs else 0.0
    cam_data.clip_start = 0.01
    cam_data.clip_end = top + 2.0
    cam = bpy.data.objects.new("camera", cam_data)
    cam.location = (args.cx, -args.cz, top + 1.0)
    cam.rotation_euler = (0, 0, 0)  # looks down -Z, +Y (world -z) at the image top
    scene.collection.objects.link(cam)
    scene.camera = cam

    setup_cycles(scene, args)
    tmp = os.path.dirname(os.path.abspath(args.out))  # the EXRs sit beside the PGM
    stem = os.path.splitext(os.path.basename(args.out))[0]
    image1, t1 = render(scene, args.samples, os.path.join(tmp, stem + "_casters.exr"))
    casters.hide_render = True
    image2, t2 = render(scene, 64, os.path.join(tmp, stem + "_open.exr"))
    unshadowed = image2.mean()
    if not unshadowed > 0:
        raise SystemExit("unshadowed render is black")
    lit = np.clip(image1 / unshadowed, 0.0, 1.0)
    write_pgm(args.out, lit)
    print(f"render with casters: {args.samples} spp, {t1:.2f} s;"
          f" without: 64 spp, {t2:.2f} s (unshadowed mean {unshadowed:.6g},"
          f" relative spread {image2.std() / unshadowed:.3g})")
    print(f"lit: min={lit.min():.6f} max={lit.max():.6f} mean={lit.mean():.6f} -> {args.out}")


if __name__ == "__main__":
    main()
