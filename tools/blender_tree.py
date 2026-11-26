"""Cycles beauty reference of the exported tree (Blender 5.2).

blender -b --factory-startup --python tools/blender_tree.py -- \
    --obj tree.obj --params params.json --eye 6 3 7 --target 0 2 0 --out tree.png

All input coordinates are app-world metres: Y up, north +Z, east -X.
Blender coordinates are (x, -z, y), as in blender_reference.py. The OBJ's
UVs, corner normals and material assignments survive the native C++ import;
there is no Python pass over its millions of faces and no mesh splitting.

Lighting preserves 100 klux direct-normal / 12 klux diffuse-horizontal.
A common fixed daylight gain maps 100 klux to pi Cycles irradiance units
(unit-albedo Lambertian facing the sun has radiance 1). This is an RGB
photometric approximation, with daylight exposure folded into both lights,
so --exposure 0 is useful; it is not a spectral radiometric reference.
An empty-scene white-patch render normalizes the physical sky to 12 klux.
Both sources then scale by visible_flux, without modelling the moon's bite.
"""

import argparse
import json
import math
from pathlib import Path
import sys
import tempfile
import time

import bpy
from mathutils import Vector


DIRECT_NORMAL_LUX = 100_000.0
SKY_HORIZONTAL_LUX = 12_000.0
DAYLIGHT_GAIN = math.pi / DIRECT_NORMAL_LUX
REPO_ROOT = Path(__file__).resolve().parent.parent


def to_blender(v):
    return Vector((v[0], -v[2], v[1]))


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    p = argparse.ArgumentParser(prog="blender_tree.py", description=__doc__)
    p.add_argument("--obj", required=True)
    p.add_argument("--params", required=True)
    p.add_argument("--eye", nargs=3, type=float, required=True, metavar=("X", "Y", "Z"))
    p.add_argument("--target", nargs=3, type=float, required=True, metavar=("X", "Y", "Z"))
    p.add_argument("--fov", type=float, default=60, help="vertical field of view in degrees")
    p.add_argument("--size", nargs=2, type=int, default=(1280, 720), metavar=("W", "H"))
    p.add_argument("--samples", type=int, default=256)
    p.add_argument("--exposure", type=float, default=0, help="stops relative to daylight")
    p.add_argument("--textures", type=Path, help="bark directory, short or original filenames")
    p.add_argument("--out", required=True)
    args = p.parse_args(argv)
    if not 0 < args.fov < 180 or min(args.size) < 1 or args.samples < 1:
        p.error("require 0 < fov < 180, positive image dimensions and samples")
    if not all(math.isfinite(x) for x in (*args.eye, *args.target, args.exposure)):
        p.error("camera coordinates and exposure must be finite")
    direction = to_blender(args.target) - to_blender(args.eye)
    if direction.length < 1e-6 or direction.cross(Vector((0, 0, 1))).length < 1e-6:
        p.error("eye/target must define a direction not parallel to world up")
    return args


def material_tree(name):
    mat = bpy.data.materials.new(name)
    if mat.node_tree is None:
        mat.use_nodes = True
    mat.node_tree.nodes.clear()
    return mat, mat.node_tree


def color_input(nt, socket, color):
    if isinstance(color, tuple):
        socket.default_value = (*color, 1)
    else:
        nt.links.new(color, socket)


def uv_gradient(nt, base, tip, end=1):
    uv = nt.nodes.new("ShaderNodeTexCoord")
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    nt.links.new(uv.outputs["UV"], sep.inputs[0])
    ramp = nt.nodes.new("ShaderNodeValToRGB")
    ramp.color_ramp.interpolation = "LINEAR"
    ramp.color_ramp.elements[0].color = (*base, 1)
    ramp.color_ramp.elements[1].position = end
    ramp.color_ramp.elements[1].color = (*tip, 1)
    nt.links.new(sep.outputs["Y"], ramp.inputs["Fac"])
    return ramp.outputs["Color"]


def diffuse_surface(nt, color, transmission=0, coat=False):
    diffuse = nt.nodes.new("ShaderNodeBsdfDiffuse")
    color_input(nt, diffuse.inputs["Color"], color)
    surface = diffuse.outputs["BSDF"]
    if transmission:
        # Thin sheets, no solidify/refraction or backface culling. Only the
        # petal's varying colour uses the specified squared transmission tint.
        translucent = nt.nodes.new("ShaderNodeBsdfTranslucent")
        if isinstance(color, tuple):
            color_input(nt, translucent.inputs["Color"], color)
        else:
            square = nt.nodes.new("ShaderNodeMixRGB")
            square.blend_type = "MULTIPLY"
            square.inputs[0].default_value = 1
            nt.links.new(color, square.inputs[1])
            nt.links.new(color, square.inputs[2])
            nt.links.new(square.outputs[0], translucent.inputs["Color"])
        mix = nt.nodes.new("ShaderNodeMixShader")
        mix.inputs[0].default_value = transmission
        nt.links.new(surface, mix.inputs[1])
        nt.links.new(translucent.outputs["BSDF"], mix.inputs[2])
        surface = mix.outputs[0]
    if coat:
        # Glossy was renamed Anisotropic in Blender 4; zero anisotropy is
        # the isotropic glossy BSDF. A 4% coat leaves the 70/30 base ratio.
        glossy = nt.nodes.new("ShaderNodeBsdfAnisotropic")
        glossy.inputs["Color"].default_value = (1, 1, 1, 1)
        glossy.inputs["Roughness"].default_value = 0.45
        glossy.inputs["Anisotropy"].default_value = 0
        mix = nt.nodes.new("ShaderNodeMixShader")
        mix.inputs[0].default_value = 0.04
        nt.links.new(surface, mix.inputs[1])
        nt.links.new(glossy.outputs["BSDF"], mix.inputs[2])
        surface = mix.outputs[0]
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    nt.links.new(surface, out.inputs["Surface"])


def diffuse_material(name, color):
    mat, nt = material_tree(name)
    diffuse_surface(nt, color)
    return mat


def bark_texture(nt, directory, short, original, color_space):
    # An override replaces the search directories; missing maps still have
    # sensible per-channel fallbacks rather than a dependency on an MTL.
    dirs = [directory] if directory else [REPO_ROOT / "platforms/web/assets",
                                          REPO_ROOT / "assets/sakura_bark"]
    for folder in dirs:
        for name in (short, original):
            path = folder / name
            if path.is_file():
                tex = nt.nodes.new("ShaderNodeTexImage")
                tex.image = bpy.data.images.load(str(path.resolve()), check_existing=True)
                tex.image.colorspace_settings.name = color_space
                tex.extension = "REPEAT"
                # Image Texture's unconnected Vector uses the active OBJ UV.
                print(f"bark: {path}")
                return tex.outputs["Color"]
    return None


def wood_material(mat, directory):
    if mat.node_tree is None:
        mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Base Color"].default_value = (0.16, 0.10, 0.07, 1)
    bsdf.inputs["Roughness"].default_value = 0.8
    diff = bark_texture(nt, directory, "bark_diff.webp", "sakura_bark_diff_2k.jpg", "sRGB")
    normal = bark_texture(nt, directory, "bark_nor.webp", "sakura_bark_nor_gl_2k.jpg", "Non-Color")
    arm = bark_texture(nt, directory, "bark_arm.webp", "sakura_bark_arm_2k.jpg", "Non-Color")
    if arm is not None:
        channels = nt.nodes.new("ShaderNodeSeparateColor")
        channels.mode = "RGB"
        nt.links.new(arm, channels.inputs["Color"])
        nt.links.new(channels.outputs["Green"], bsdf.inputs["Roughness"])
        ao = nt.nodes.new("ShaderNodeMixRGB")
        ao.blend_type = "MULTIPLY"
        ao.inputs[0].default_value = 1
        color_input(nt, ao.inputs[1], diff if diff is not None else (0.16, 0.10, 0.07))
        nt.links.new(channels.outputs["Red"], ao.inputs[2])
        diff = ao.outputs[0]
    if diff is not None:
        darken = nt.nodes.new("ShaderNodeMixRGB")  # BARK_DARKEN in tree.glsl
        darken.blend_type = "MULTIPLY"
        darken.inputs[0].default_value = 1
        nt.links.new(diff, darken.inputs[1])
        darken.inputs[2].default_value = (0.5, 0.5, 0.5, 1)
        nt.links.new(darken.outputs[0], bsdf.inputs["Base Color"])
    if normal is not None:
        nmap = nt.nodes.new("ShaderNodeNormalMap")
        nmap.space = "TANGENT"  # OpenGL +Y; do not invert green.
        nt.links.new(normal, nmap.inputs["Color"])
        nt.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])


def import_tree(path, textures):
    before = set(bpy.data.objects)
    bpy.ops.wm.obj_import(filepath=str(Path(path).resolve()),
                          forward_axis="NEGATIVE_Z", up_axis="Y",
                          use_split_objects=False, use_split_groups=False)
    objects = [o for o in bpy.data.objects if o not in before]
    if len(objects) != 1 or objects[0].type != "MESH":
        raise RuntimeError("expected one triangle mesh from the OBJ")
    obj = objects[0]
    if not obj.data.polygons or not obj.data.uv_layers:
        raise RuntimeError("OBJ must have faces and UVs")
    # Same inexpensive axis sanity check as blender_reference.py. The OBJ
    # contract uses every vertex and the importer preserves their order.
    with open(path) as f:
        expected = []
        for line in f:
            if line.startswith("v "):
                expected.append(tuple(map(float, line.split()[1:4])))
                if len(expected) == 8:
                    break
    for i, vertex in enumerate(expected):
        if (obj.matrix_world @ obj.data.vertices[i].co - to_blender(vertex)).length > 1e-5:
            raise RuntimeError(f"OBJ axis check failed at vertex {i}")
    # Edit the imported slots in place: no material-name collisions, face
    # reassignment, or Python iteration over the mesh's face array.
    for mat in obj.data.materials:
        if mat is None:
            raise RuntimeError("OBJ has an unnamed material slot")
        name = mat.name
        if name == "wood":
            wood_material(mat, textures)
            continue
        if name not in {"petal", "stalk", "bud", "leaf"}:
            raise RuntimeError(f"unexpected OBJ material: {name}")
        nt = mat.node_tree
        if nt is None:
            mat.use_nodes = True
            nt = mat.node_tree
        nt.nodes.clear()
        if name == "petal":
            color = uv_gradient(nt, (0.700, 0.160, 0.290), (0.900, 0.410, 0.500), 0.55)
            diffuse_surface(nt, color, 0.30, coat=True)
        elif name == "stalk":
            color = uv_gradient(nt, (0.262, 0.045, 0.045), (0.200, 0.110, 0.050))
            diffuse_surface(nt, color)
        elif name == "bud":
            diffuse_surface(nt, (0.679, 0.114, 0.242), 0.20)
        else:
            diffuse_surface(nt, (0.262, 0.205, 0.045), 0.25)
    if not obj.data.materials:
        raise RuntimeError("OBJ must assign its faces with usemtl")
    faces = len(obj.data.polygons)
    print(f"tree: {len(obj.data.vertices)} vertices, {faces} faces; axis check ok")
    return faces


def plane(scene, name, x0, x1, z0, z1, height, material):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([to_blender((x0, height, z1)), to_blender((x1, height, z1)),
                      to_blender((x1, height, z0)), to_blender((x0, height, z0))],
                     [], [(0, 1, 2, 3)])
    mesh.materials.append(material)
    obj = bpy.data.objects.new(name, mesh)
    scene.collection.objects.link(obj)
    return obj


def camera(scene, eye, target, fov):
    data = bpy.data.cameras.new("camera")
    data.type = "PERSP"
    data.sensor_fit = "VERTICAL"
    data.lens = data.sensor_height / (2 * math.tan(math.radians(fov) / 2))
    data.clip_start, data.clip_end = 0.05, 300
    obj = bpy.data.objects.new("camera", data)
    obj.location = to_blender(eye)
    obj.rotation_euler = (to_blender(target) - obj.location).to_track_quat("-Z", "Y").to_euler()
    scene.collection.objects.link(obj)
    scene.camera = obj
    return obj


def setup_cycles(scene):
    scene.render.engine = "CYCLES"
    prefs = bpy.context.preferences.addons["cycles"].preferences
    metal = []
    try:
        prefs.compute_device_type = "METAL"
        prefs.get_devices()
        metal = [d for d in prefs.devices if d.type == "METAL"]
        for device in prefs.devices:
            device.use = device.type == "METAL"
    except (TypeError, RuntimeError):
        pass
    scene.cycles.device = "GPU" if metal else "CPU"
    device_name = "GPU (Metal: " + ", ".join(d.name for d in metal) + ")" if metal else "CPU"
    scene.cycles.max_bounces = 12
    scene.cycles.diffuse_bounces = 8
    scene.cycles.glossy_bounces = 4
    scene.cycles.transmission_bounces = 8
    scene.cycles.use_adaptive_sampling = False
    scene.render.film_transparent = False
    scene.render.resolution_percentage = 100
    scene.render.pixel_aspect_x = scene.render.pixel_aspect_y = 1
    scene.render.use_compositing = False
    scene.render.use_sequencer = False
    scene.render.use_file_extension = False
    print(f"cycles device: {device_name}")
    return device_name


def lighting(scene, sun_dir, tan_radius, flux):
    world = bpy.data.worlds.new("daylight")
    if world.node_tree is None:
        world.use_nodes = True
    nt = world.node_tree
    nt.nodes.clear()
    sky = nt.nodes.new("ShaderNodeTexSky")
    # Blender 5 renamed NISHITA to SINGLE_SCATTERING and added this model.
    sky.sky_type = "MULTIPLE_SCATTERING"
    sky.sun_disc = False
    sky.sun_elevation = math.asin(sun_dir.z)
    # Sky rotation 0 points +Y in Blender, positive rotation toward +X.
    sky.sun_rotation = math.atan2(sun_dir.x, sun_dir.y)
    sky.sun_size = 2 * math.atan(tan_radius)
    sky.altitude = 0
    # The app's planet is all atmosphere: keep the same azimuth below the
    # horizon and sample the matching positive elevation instead of black.
    coord = nt.nodes.new("ShaderNodeTexCoord")
    split = nt.nodes.new("ShaderNodeSeparateXYZ")
    nt.links.new(coord.outputs["Normal"], split.inputs[0])
    elevation = nt.nodes.new("ShaderNodeMath")
    elevation.operation = "ABSOLUTE"
    nt.links.new(split.outputs["Z"], elevation.inputs[0])
    mirrored = nt.nodes.new("ShaderNodeCombineXYZ")
    nt.links.new(split.outputs["X"], mirrored.inputs["X"])
    nt.links.new(split.outputs["Y"], mirrored.inputs["Y"])
    nt.links.new(elevation.outputs[0], mirrored.inputs["Z"])
    nt.links.new(mirrored.outputs[0], sky.inputs["Vector"])
    bg = nt.nodes.new("ShaderNodeBackground")
    bg.inputs["Strength"].default_value = 1
    nt.links.new(sky.outputs["Color"], bg.inputs["Color"])
    out = nt.nodes.new("ShaderNodeOutputWorld")
    nt.links.new(bg.outputs[0], out.inputs["Surface"])
    scene.world = world

    # Only this patch and its camera exist yet. A unit Lambertian's linear
    # outgoing luminance is E/pi: integrate the actual sky rather than guess
    # a model/version/elevation-dependent world strength. No denoising or
    # display transform enters the EXR measurement. Scratch lives in TMPDIR.
    patch = plane(scene, "sky-meter", -5, 5, -5, 5, 0,
                  diffuse_material("sky-meter", (1, 1, 1)))
    meter = camera(scene, (0, 1, 0), (0, 0, 0), 60)
    meter.data.type = "ORTHO"
    meter.data.ortho_scale = 1
    scene.render.resolution_x = scene.render.resolution_y = 16
    scene.cycles.samples = 128
    scene.cycles.use_denoising = False
    scene.render.image_settings.file_format = "OPEN_EXR"
    scene.render.image_settings.color_depth = "32"
    scene.render.image_settings.color_mode = "RGB"
    with tempfile.TemporaryDirectory(prefix="blender-tree-") as tmp:
        scene.render.filepath = str(Path(tmp) / "sky.exr")
        bpy.ops.render.render(write_still=True)
        image = bpy.data.images.load(scene.render.filepath, check_existing=False)
        pixels = image.pixels[:]
        luminance = sum(0.2126 * pixels[i] + 0.7152 * pixels[i + 1] +
                        0.0722 * pixels[i + 2] for i in range(0, len(pixels), 4)) / (len(pixels) / 4)
        bpy.data.images.remove(image)
    bpy.data.objects.remove(patch, do_unlink=True)
    bpy.data.objects.remove(meter, do_unlink=True)
    if not math.isfinite(luminance) or luminance <= 0:
        raise RuntimeError("physical sky produced no measurable irradiance")
    bg.inputs["Strength"].default_value = SKY_HORIZONTAL_LUX * DAYLIGHT_GAIN / (math.pi * luminance) * flux
    data = bpy.data.lights.new("sun", "SUN")
    data.angle = 2 * math.atan(tan_radius)
    data.energy = DIRECT_NORMAL_LUX * DAYLIGHT_GAIN * flux
    sun = bpy.data.objects.new("sun", data)
    sun.rotation_euler = (-sun_dir).to_track_quat("-Z", "Y").to_euler()
    scene.collection.objects.link(sun)
    print(f"lighting: DNI {DIRECT_NORMAL_LUX * flux:g} lux, sky {SKY_HORIZONTAL_LUX * flux:g} lux;"
          f" world strength {bg.inputs['Strength'].default_value:.6g}")


def main():
    args = parse_args()
    with open(args.params) as f:
        params = json.load(f)
    sun_dir = to_blender(params["sun_dir"])
    radius, flux = float(params["tan_radius"]), float(params["visible_flux"])
    if (not all(math.isfinite(x) for x in (*sun_dir, radius, flux)) or
            sun_dir.length < 1e-6 or radius <= 0 or not 0 <= flux <= 1):
        raise ValueError("invalid sun_dir, tan_radius or visible_flux")
    sun_dir.normalize()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    device = setup_cycles(scene)
    lighting(scene, sun_dir, radius, flux)
    faces = import_tree(args.obj, args.textures)
    plane(scene, "ground", -5, 5, -5, 5, 0,
          diffuse_material("grass", (0.22, 0.30, 0.12)))
    plane(scene, "path", -1.8, 0.2, -5, 5, 0.001,
          diffuse_material("path", (0.50, 0.48, 0.44)))
    camera(scene, args.eye, args.target, args.fov)
    scene.render.resolution_x, scene.render.resolution_y = args.size
    scene.cycles.samples = args.samples
    scene.cycles.use_denoising = True
    for transform in ("AgX", "Filmic", "Standard"):
        try:
            scene.view_settings.view_transform = transform
            break
        except TypeError:
            continue
    scene.view_settings.look = "None"
    scene.view_settings.exposure = args.exposure
    scene.view_settings.gamma = 1
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGB"
    scene.render.image_settings.color_depth = "8"
    scene.render.filepath = str(Path(args.out).resolve())
    started = time.perf_counter()
    bpy.ops.render.render(write_still=True)
    print(f"{scene.render.filepath} | {time.perf_counter() - started:.2f} s render"
          f" | {faces} tree faces | {device}", flush=True)


if __name__ == "__main__":
    main()
