"""Randează iconița PQC Wallet: un seif de oțel cu roată de alamă.

blender --background --factory-startup --python assets/render_icon.py -- IEȘIRE.png [small]

"small" este varianta pentru 16 și 32 px: văzută din față, fără cifru, cu roata mai mare.
"""
import math
import sys

import bpy
from mathutils import Vector

ARGS = sys.argv[sys.argv.index("--") + 1:]
OUTPUT, SMALL = ARGS[0], "small" in ARGS[1:]

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def material(name, color, metallic, roughness, grain=0.0):
    result = bpy.data.materials.new(name)
    result.use_nodes = True
    nodes, links = result.node_tree.nodes, result.node_tree.links
    shader = nodes["Principled BSDF"]
    shader.inputs["Base Color"].default_value = (*color, 1)
    shader.inputs["Metallic"].default_value = metallic
    shader.inputs["Roughness"].default_value = roughness
    if grain:  # urme fine de periere, orizontale
        coordinates = nodes.new("ShaderNodeTexCoord")
        mapping = nodes.new("ShaderNodeMapping")
        mapping.inputs["Scale"].default_value = (1.5, 1.5, 90)
        noise = nodes.new("ShaderNodeTexNoise")
        noise.inputs["Scale"].default_value = 3
        bump = nodes.new("ShaderNodeBump")
        bump.inputs["Strength"].default_value = grain
        bump.inputs["Distance"].default_value = 0.02
        links.new(coordinates.outputs["Object"], mapping.inputs["Vector"])
        links.new(mapping.outputs["Vector"], noise.inputs["Vector"])
        links.new(noise.outputs["Fac"], bump.inputs["Height"])
        links.new(bump.outputs["Normal"], shader.inputs["Normal"])
    return result


PAINT = material("vopsea", (0.035, 0.085, 0.16), 0.55, 0.34)
DOOR = material("usa", (0.42, 0.50, 0.58), 1.0, 0.33, 0.12)
DARK = material("rost", (0.008, 0.012, 0.02), 0.3, 0.5)
STEEL = material("otel", (0.72, 0.75, 0.78), 1.0, 0.2)
BRASS = material("alama", (0.95, 0.60, 0.16), 1.0, 0.2)
WHITE = material("marcaj", (0.9, 0.9, 0.9), 0.0, 0.5)


def finish(item, surface, bevel=0.0):
    item.data.materials.append(surface)
    for face in item.data.polygons:
        face.use_smooth = True
    item.data.use_auto_smooth = True
    item.data.auto_smooth_angle = math.radians(35)
    if bevel:
        modifier = item.modifiers.new("margine", "BEVEL")
        modifier.width, modifier.segments = bevel, 5
        modifier.limit_method = "ANGLE"
        modifier.harden_normals = True
    return item


def box(size, place, surface, bevel):
    bpy.ops.mesh.primitive_cube_add(size=1, location=place)
    item = bpy.context.object
    item.scale = size
    bpy.ops.object.transform_apply(location=False, scale=True)
    return finish(item, surface, bevel)


def rod(start, end, radius, surface, bevel=0.0):
    start, end = Vector(start), Vector(end)
    bpy.ops.mesh.primitive_cylinder_add(vertices=96, radius=radius, depth=(end - start).length,
                                        location=(start + end) / 2)
    item = bpy.context.object
    item.rotation_mode = "QUATERNION"
    item.rotation_quaternion = (end - start).to_track_quat("Z", "Y")
    return finish(item, surface, bevel)


def ring(radius, thickness, place, surface):
    bpy.ops.mesh.primitive_torus_add(major_radius=radius, minor_radius=thickness, location=place,
                                     rotation=(math.pi / 2, 0, 0), major_segments=128,
                                     minor_segments=32)
    return finish(bpy.context.object, surface)


def ball(radius, place, surface):
    bpy.ops.mesh.primitive_uv_sphere_add(radius=radius, location=place, segments=48, ring_count=24)
    return finish(bpy.context.object, surface)


# Corpul: față la y = -0.8, ramă în relief, rost întunecat, ușă.
box((2.0, 1.6, 2.0), (0, 0, 0), PAINT, 0.11)
box((1.66, 0.05, 1.66), (0, -0.79, 0), DARK, 0.05)
box((1.56, 0.16, 1.56), (0, -0.82, 0), DOOR, 0.05)
FRONT = -0.90
if not SMALL:
    box((1.28, 0.03, 1.28), (0, FRONT, 0), DOOR, 0.014)
    FRONT -= 0.015
    for x in (-0.71, 0.71):
        for z in (-0.71, 0.71):
            ball(0.032, (x, -0.90, z), STEEL)
for z in (-0.5, 0.5):  # balamale
    rod((-0.86, -0.87, z - 0.17), (-0.86, -0.87, z + 0.17), 0.07, STEEL, 0.02)
for x in (-0.7, 0.7):  # picioare
    for y in (-0.5, 0.5):
        rod((x, y, -1.13), (x, y, -0.95), 0.17, DARK, 0.03)

# Roata
center, radius, arm = ((0, 0.57, 0.085) if SMALL else (-0.25, 0.37, 0.045))
level = FRONT - 0.17
rod((0, FRONT + 0.02, center), (0, FRONT - 0.05, center), radius * 0.42, STEEL, 0.02)
rod((0, FRONT, center), (0, level - 0.05, center), radius * 0.24, BRASS, 0.03)
ring(radius, arm, (0, level, center), BRASS)
SPOKES = 4 if SMALL else 5
for index in range(SPOKES):
    angle = math.radians(90 + (45 if SMALL else 0)) + index * math.tau / SPOKES
    direction = Vector((math.cos(angle), 0, math.sin(angle)))
    hub = Vector((0, level, center))
    reach = radius if SMALL else radius + 0.13
    rod(hub, hub + direction * reach, arm * 0.8, BRASS)
    if not SMALL:
        ball(arm * 1.5, hub + direction * reach, BRASS)

# Cifrul
if not SMALL:
    z = 0.5
    rod((0, FRONT + 0.01, z), (0, FRONT - 0.04, z), 0.185, STEEL, 0.015)
    rod((0, FRONT, z), (0, FRONT - 0.07, z), 0.16, DARK, 0.012)
    rod((0, FRONT, z), (0, FRONT - 0.14, z), 0.075, STEEL, 0.015)
    for index in range(20):
        angle = index * math.tau / 20
        direction = Vector((math.sin(angle), 0, math.cos(angle)))
        base = Vector((0, FRONT - 0.071, z))
        rod(base + direction * (0.105 if index % 5 == 0 else 0.122), base + direction * 0.145,
            0.0055, WHITE)

# Lumina: mediu cu degrade, pentru reflexii în metal, și trei softbox-uri.
world = bpy.data.worlds.new("studio")
scene.world = world
world.use_nodes = True
nodes, links = world.node_tree.nodes, world.node_tree.links
coordinates = nodes.new("ShaderNodeTexCoord")
split = nodes.new("ShaderNodeSeparateXYZ")
ramp = nodes.new("ShaderNodeValToRGB")
shift = nodes.new("ShaderNodeMapRange")
shift.inputs["From Min"].default_value = -1
links.new(coordinates.outputs["Generated"], split.inputs["Vector"])
links.new(split.outputs["Z"], shift.inputs["Value"])
links.new(shift.outputs["Result"], ramp.inputs["Fac"])
links.new(ramp.outputs["Color"], nodes["Background"].inputs["Color"])
ramp.color_ramp.elements[0].color = (0.05, 0.07, 0.10, 1)
ramp.color_ramp.elements[1].color = (0.95, 0.98, 1.0, 1)
ramp.color_ramp.elements[0].position = 0.35
ramp.color_ramp.elements[1].position = 0.75


def lamp(place, size, power, color):
    light = bpy.data.lights.new("lampa", "AREA")
    light.size, light.energy, light.color = size, power, color
    item = bpy.data.objects.new("lampa", light)
    item.location = place
    item.rotation_euler = (-Vector(place)).to_track_quat("-Z", "Y").to_euler()
    scene.collection.objects.link(item)


lamp((-3.5, -4.5, 4.5), 2.5, 420, (1, 0.97, 0.92))
lamp((4.5, -3.0, 1.5), 2.0, 160, (0.75, 0.87, 1))
lamp((0.5, -6.0, -1.5), 3.0, 60, (1, 1, 1))

camera = bpy.data.objects.new("camera", bpy.data.cameras.new("camera"))
scene.collection.objects.link(camera)
scene.camera = camera
target = Vector((0, -0.1, -0.06)) if SMALL else Vector((0.0, 0, -0.06))
camera.location = Vector((0, -12, 0.0)) if SMALL else Vector((3.5, -11.0, 2.7))
camera.rotation_euler = (target - camera.location).to_track_quat("-Z", "Y").to_euler()
camera.data.type = "ORTHO"
camera.data.ortho_scale = 2.2 if SMALL else 2.82

scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = 200
scene.cycles.use_denoising = False  # lipsește din pachetul Debian/Ubuntu
scene.cycles.seed = 1
scene.render.film_transparent = True
scene.render.threads_mode = "FIXED"
scene.render.threads = 8
scene.render.resolution_x = scene.render.resolution_y = 768
scene.render.image_settings.color_mode = "RGBA"
scene.view_settings.view_transform = "Standard"
scene.render.filepath = OUTPUT
bpy.ops.render.render(write_still=True)
