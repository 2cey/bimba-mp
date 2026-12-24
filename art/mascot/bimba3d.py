# The dancing Bimba: a realistic MakeHuman (MPFB, CC0 assets) character, dressed like the reference art,
# rendered as one dance loop (4 beats). Needs the MPFB extension and the MakeHuman system asset pack:
#   BLENDER_USER_RESOURCES=<a folder with both installed>
#   blender --background --python bimba3d.py -- <out dir> [--size N] [frame numbers...]
# Then: py sheet.py <out dir>  ->  fl2025/client/launcher/mascot.png
import bpy, bmesh, addon_utils, math, sys, os, glob, random
from mathutils import Vector, Matrix
from mathutils.bvhtree import BVHTree

args = sys.argv[sys.argv.index("--") + 1:]
OUT = args.pop(0)
FRAMES, SIZE = 48, 320
if args[:1] == ["--size"]:
    SIZE, args = int(args[1]), args[2:]
ONLY = [int(a) for a in args] or range(FRAMES)
HERE = os.path.dirname(os.path.abspath(__file__))

addon_utils.enable("bl_ext.user_default.mpfb", default_set=True, persistent=True)
from bl_ext.user_default.mpfb.services.humanservice import HumanService
from bl_ext.user_default.mpfb.services.targetservice import TargetService
from bl_ext.user_default.mpfb.services.locationservice import LocationService

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene
DATA = LocationService.get_user_data()
random.seed(7)

# ---- the man ----
macro = TargetService.get_default_macro_info_dict()
macro.update(gender=1.0, age=0.5, muscle=1.0, weight=0.62, proportions=1.0, height=0.75)
macro["race"] = {"asian": 0.0, "caucasian": 1.0, "african": 0.0}
body = HumanService.create_human(macro_detail_dict=macro)

def target(pattern, weight):
    found = glob.glob(os.path.join(LocationService.get_mpfb_data("targets"), "*", pattern + ".target.gz"))
    for f in found:
        key = os.path.basename(f)[:-10]
        TargetService.load_target(body, f, weight=weight, name=key)
        block = body.data.shape_keys.key_blocks[key]
        block.slider_max, block.value = 3.0, weight
    print("TARGET", pattern, len(found))

for name, w in (("torso-muscle-pectoral-incr", 1.6), ("torso-muscle-dorsi-incr", 1.0), ("torso-scale-horiz-incr", 0.8),
                ("torso-scale-depth-incr", 0.55), ("measure-shoulder-dist-incr", 1.3), ("measure-waist-circ-decr", 0.6),
                ("?-upperarm-muscle-incr", 1.8), ("?-upperarm-scale-horiz-incr", 1.0), ("?-upperarm-scale-depth-incr", 1.0),
                ("?-lowerarm-muscle-incr", 1.6), ("?-lowerarm-scale-horiz-incr", 0.6), ("?-lowerarm-scale-depth-incr", 0.5),
                ("neck-scale-horiz-incr", 1.4), ("neck-scale-depth-incr", 1.0), ("chin-width-incr", 1.0),
                ("chin-prominent-incr", 0.4)):
    target(name, w)

rig = HumanService.add_builtin_rig(body, "game_engine")

def asset(kind, folder, asset_type="Clothes"):
    path = glob.glob(os.path.join(DATA, kind, folder, "*.mhclo"))[0]
    before = set(bpy.data.objects)
    HumanService.add_mhclo_asset(path, body, asset_type=asset_type, material_type="MAKESKIN", subdiv_levels=1)
    return [o for o in bpy.data.objects if o not in before and o.type == "MESH"][0]

suit = asset("clothes", "male_casualsuit04")
shoes = asset("clothes", "shoes05")
eyes = asset("eyes", "high-poly", "Eyes")
brows = asset("eyebrows", "eyebrow006", "Eyebrows")
hair = asset("hair", "short04", "Hair")
HumanService.set_character_skin(glob.glob(os.path.join(DATA, "skins", "young_caucasian_male2", "*.mhmat"))[0], body,
                                skin_type="MAKESKIN")
bpy.context.view_layer.update()

def rest_points(o):
    """World positions of the object as it is now (modifiers applied)."""
    dg = bpy.context.evaluated_depsgraph_get()
    ev = o.evaluated_get(dg)
    me = ev.to_mesh()
    pts = [ev.matrix_world @ v.co for v in me.vertices]
    faces = [tuple(p.vertices) for p in me.polygons]
    ev.to_mesh_clear()
    return pts, faces

def bone(name):
    return rig.matrix_world @ rig.data.bones[name].head_local

SHOULDER = bone("upperarm_l")
NECK = bone("neck_01")
HEAD = bone("head")
WAIST = bone("spine_01").z + 0.04
CHEST_Z = NECK.z - 0.23

# ---- materials ----
def srgb(h):
    c = [int(h[i:i + 2], 16) / 255 for i in (0, 2, 4)]
    return tuple(v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in c) + (1.0,)

def principled(name, color="888888", rough=0.6, emit=None, strength=0.0, metal=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = srgb(color)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    if emit:
        b.inputs["Emission Color"].default_value = srgb(emit)
        b.inputs["Emission Strength"].default_value = strength
    return m

def image_node(nt, path, uv, data=False, clip=False):
    tex = nt.nodes.new("ShaderNodeTexImage")
    tex.image = bpy.data.images.load(path, check_existing=True)
    if data:
        tex.image.colorspace_settings.name = "Non-Color"
    if clip:
        tex.extension = "CLIP"
    if uv:
        m = nt.nodes.new("ShaderNodeUVMap")
        m.uv_map = uv
        nt.links.new(m.outputs[0], tex.inputs[0])
    return tex

def printed(name, color, rough, print_path, normal_path=None, normal_uv=None):
    """A fabric with a decal on the UV map "print"."""
    m = principled(name, color, rough)
    nt = m.node_tree
    b = nt.nodes["Principled BSDF"]
    tex = image_node(nt, print_path, "print", clip=True)
    mix = nt.nodes.new("ShaderNodeMix")
    mix.data_type = "RGBA"
    mix.inputs[6].default_value = srgb(color)
    nt.links.new(tex.outputs["Alpha"], mix.inputs[0])
    nt.links.new(tex.outputs["Color"], mix.inputs[7])
    nt.links.new(mix.outputs[2], b.inputs["Base Color"])
    if normal_path:
        n = image_node(nt, normal_path, normal_uv, data=True)
        nm = nt.nodes.new("ShaderNodeNormalMap")
        nm.uv_map = normal_uv
        nt.links.new(n.outputs["Color"], nm.inputs["Color"])
        nt.links.new(nm.outputs[0], b.inputs["Normal"])
    return m

def tinted(name, path, tint, rough=0.7):
    m = principled(name, "ffffff", rough)
    nt = m.node_tree
    tex = image_node(nt, path, None)
    mul = nt.nodes.new("ShaderNodeMix")
    mul.data_type, mul.blend_type = "RGBA", "MULTIPLY"
    mul.inputs[0].default_value = 1.0
    nt.links.new(tex.outputs["Color"], mul.inputs[6])
    mul.inputs[7].default_value = srgb(tint)
    nt.links.new(mul.outputs[2], nt.nodes["Principled BSDF"].inputs["Base Color"])
    return m

def planar_uv(o, faces_wanted, center, width, height):
    """UV map "print": the chosen faces get a straight-on projection, all others land outside the image."""
    me = o.data
    layer = me.uv_layers.new(name="print", do_init=False)
    for p in me.polygons:
        use = p.index in faces_wanted
        for li in p.loop_indices:
            co = o.matrix_world @ me.vertices[me.loops[li].vertex_index].co
            layer.data[li].uv = ((co.x - center[0]) / width + 0.5, (co.z - center[1]) / height + 0.5) if use else (-9, -9)

def islands(me):
    parent = list(range(len(me.vertices)))
    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a
    for e in me.edges:
        parent[find(e.vertices[0])] = find(e.vertices[1])
    groups = {}
    for v in me.vertices:
        groups.setdefault(find(v.index), []).append(v.index)
    return list(groups.values())

# the tee (purple, with the reference art's print) and the jeans are separate pieces of one suit
suit_dir = os.path.join(DATA, "clothes", "male_casualsuit04")
upper = set()
for g in islands(suit.data):
    z = sum((suit.matrix_world @ suit.data.vertices[i].co).z for i in g) / len(g)
    print("PIECE", len(g), round(z, 2), "shirt" if z > WAIST else "jeans")
    if z > WAIST:
        upper.update(g)
uv_name = suit.data.uv_layers[0].name
shirt_faces = {p.index for p in suit.data.polygons if all(v in upper for v in p.vertices)}
suit.data.materials.clear()
suit.data.materials.append(printed("tee", "8f68c4", 0.85, os.path.join(HERE, "shirt_print.png"),
                                   os.path.join(suit_dir, "male_casualsuit04_normal.png"), uv_name))
suit.data.materials.append(tinted("jeans", os.path.join(suit_dir, "male_casualsuit04_diffuse.png"), "5a3f86"))
for p in suit.data.polygons:
    p.material_index = 0 if p.index in shirt_faces else 1
front = {p.index for p in suit.data.polygons if p.index in shirt_faces and p.normal.y < -0.15
         and (suit.matrix_world @ p.center).y < NECK.y}
planar_uv(suit, front, (0.0, CHEST_Z - 0.03), 0.33, 0.33 * 690 / 720)

for m in shoes.data.materials:
    b = next((n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
    if b:
        b.inputs["Roughness"].default_value = 0.5
def darken(o, color):
    for m in o.data.materials:
        for b in [n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED"]:
            for link in list(b.inputs["Base Color"].links):
                m.node_tree.links.remove(link)
            b.inputs["Base Color"].default_value = srgb(color)
            b.inputs["Roughness"].default_value = 0.7

darken(hair, "24150f")
darken(brows, "150b08")
eyes.data.materials.clear()
eyes.data.materials.append(principled("glow", "ffffff", 0.3, emit="e9dcff", strength=7.0))

# ---- things we add, skinned to the same skeleton ----
def mesh_obj(name, verts, faces, mats, weights):
    """weights: per vertex {bone: weight}."""
    me = bpy.data.meshes.new(name)
    me.from_pydata([tuple(v) for v in verts], [], faces)
    me.update()
    o = bpy.data.objects.new(name, me)
    scene.collection.objects.link(o)
    for m in mats:
        me.materials.append(m)
    for p in me.polygons:
        p.use_smooth = True
    groups = {}
    for i, w in enumerate(weights):
        for b, v in w.items():
            groups.setdefault((b, v), []).append(i)
    for (b, v), members in groups.items():               # one group per bone, filled in bulk
        (o.vertex_groups.get(b) or o.vertex_groups.new(name=b)).add(members, v, "REPLACE")
    o.modifiers.new("rig", "ARMATURE").object = rig
    return o

def from_bm(name, bm, mats, bone_name):
    bm.verts.ensure_lookup_table()
    bm.verts.index_update()
    verts = [v.co.copy() for v in bm.verts]
    faces = [[v.index for v in f.verts] for f in bm.faces]
    idx = [f.material_index for f in bm.faces]
    bm.free()
    o = mesh_obj(name, verts, faces, mats, [{bone_name: 1.0}] * len(verts))
    for p, i in zip(o.data.polygons, idx):
        p.material_index = i
    return o

def ellipsoid(bm, c, radii, mat=0, sub=4):
    before = set(bm.faces)
    bmesh.ops.create_icosphere(bm, subdivisions=sub, radius=1.0,
                               matrix=Matrix.Translation(c) @ Matrix.Diagonal((radii[0], radii[1], radii[2], 1)))
    for f in set(bm.faces) - before:
        f.material_index = mat

def tube(bm, pts, r, mat=0, sides=8):
    rings = []
    for i, p in enumerate(pts):
        d = (pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]).normalized()
        a = d.orthogonal().normalized() if i == 0 else (a - d * a.dot(d)).normalized()
        b = d.cross(a)
        rings.append([bm.verts.new(p + (a * math.cos(t) + b * math.sin(t)) * r) for t in
                      (k * math.tau / sides for k in range(sides))])
    for r0, r1 in zip(rings, rings[1:]):
        for k in range(sides):
            bm.faces.new((r0[k], r0[(k + 1) % sides], r1[(k + 1) % sides], r1[k])).material_index = mat

# the cap, sized to this head
body_pts, _ = rest_points(body)
head_pts = [p for p in body_pts if p.z > HEAD.z + 0.02 and abs(p.x) < 0.16]
top = max(p.z for p in head_pts)
brow_z = (bpy.context.view_layer.update() or max((brows.matrix_world @ v.co).z for v in brows.data.vertices))
crown = [p for p in head_pts if p.z > brow_z + 0.01]
cx = 0.0
cy = (min(p.y for p in crown) + max(p.y for p in crown)) / 2
rx = max(abs(p.x) for p in crown) + 0.021
ry = (max(p.y for p in crown) - min(p.y for p in crown)) / 2 + 0.019
base = brow_z + 0.022
rz = top - base + 0.026
CAP = principled("cap", "6d4a9e", 0.8)
CAPBAND = principled("capband", "2b1a46", 0.8)
bm = bmesh.new()
seg, rows = 48, []
for k in range(13):
    a = k / 12 * math.pi / 2
    rows.append([bm.verts.new((cx + rx * math.cos(a) * math.cos(t), cy + ry * math.cos(a) * math.sin(t),
                               base + rz * math.sin(a) + max(0.0, math.sin(t)) * -0.02 * math.cos(a)))
                 for t in (i * math.tau / seg for i in range(seg))])
for r0, r1 in zip(rows, rows[1:]):
    for i in range(seg):
        bm.faces.new((r0[i], r0[(i + 1) % seg], r1[(i + 1) % seg], r1[i]))
bmesh.ops.remove_doubles(bm, verts=rows[-1], dist=0.004)
cap = from_bm("cap", bm, [CAP], "head")
cap.data.materials[0] = printed("capfront", "6d4a9e", 0.8, os.path.join(HERE, "cap_logo.png"))
bpy.context.view_layer.update()
planar_uv(cap, {p.index for p in cap.data.polygons if p.center.y < cy - ry * 0.55}, (0.0, base + rz * 0.47), rx * 1.05, rz * 0.62)

bm = bmesh.new()
grid = []
for i in range(25):
    t = math.pi * (1.17 + 0.66 * i / 24)
    reach = math.sin(math.pi * i / 24) ** 0.7
    grid.append([bm.verts.new((cx + (rx - 0.004 + 0.018 * reach * k / 6) * math.cos(t),
                               cy + (ry - 0.004 + 0.105 * reach * k / 6) * math.sin(t),
                               base + 0.006 - 0.02 * reach * k / 6 - 0.022 * math.cos(t) ** 2)) for k in range(7)])
for i in range(24):
    for k in range(6):
        bm.faces.new((grid[i][k], grid[i][k + 1], grid[i + 1][k + 1], grid[i + 1][k]))
bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
bill = from_bm("bill", bm, [CAPBAND], "head")
s = bill.modifiers.new("thick", "SOLIDIFY")
s.thickness, s.offset = 0.012, 0
bm = bmesh.new()
tube(bm, [Vector((cx + rx * 1.01 * math.cos(t), cy + ry * 1.01 * math.sin(t), base - 0.02 * max(0.0, math.sin(t)) + 0.004))
          for t in (i * math.tau / 48 for i in range(49))], 0.006)
ellipsoid(bm, (cx, cy, base + rz + 0.004), (0.014, 0.014, 0.008))
from_bm("capband", bm, [CAPBAND], "head")

# backpack straps lying on the shirt
suit_pts, suit_faces = rest_points(suit)
tree = BVHTree.FromPolygons(suit_pts, suit_faces)
rest_suit = [(suit.matrix_world @ v.co, {suit.vertex_groups[g.group].name: g.weight for g in v.groups
              if suit.vertex_groups[g.group].name in rig.data.bones}) for v in suit.data.vertices]
rest_suit = [(p, w) for p, w in rest_suit if w]

def onto_shirt(origin, direction, lift=0.011):
    hit, normal, _, _ = tree.ray_cast(origin, direction)
    return None if hit is None else (hit - direction * lift, -direction)

STRAP = principled("strap", "17111f", 0.6)
METAL = principled("metal", "b9a7d8", 0.35, metal=1.0)

for s in (-1, 1):
    path = []
    for i in range(14):                                   # down the back, over the shoulder
        y = NECK.y + 0.14 - i * 0.02
        h = onto_shirt(Vector((s * 0.15, y, 3.0)), Vector((0, 0, -1)))
        if h:
            path.append(h)
    z = min(h[0].z for h in path[-3:]) - 0.02
    while z > CHEST_Z - 0.2:                              # down the chest, outside the print
        x = s * (0.15 + 0.045 * min(1.0, (NECK.z - z) / 0.3))
        h = onto_shirt(Vector((x, -1.5, z)), Vector((0, 1, 0)))
        if h:
            path.append(h)
        z -= 0.018
    pts = [h[0] for h in path]
    for _ in range(3):                                    # smooth the path
        pts = [pts[0]] + [(pts[i - 1] + pts[i] * 2 + pts[i + 1]) / 4 for i in range(1, len(pts) - 1)] + [pts[-1]]
    verts, faces, weights = [], [], []
    for i, (p, (_, n)) in enumerate(zip(pts, path)):
        along = (pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]).normalized()
        side = along.cross(n).normalized() * 0.022
        w = min(rest_suit, key=lambda q: (q[0] - p).length_squared)[1]
        verts += [p - side, p + side]
        weights += [w, w]
    faces = [(2 * i, 2 * i + 1, 2 * i + 3, 2 * i + 2) for i in range(len(pts) - 1)]
    strap = mesh_obj("strap%d" % s, verts, faces, [STRAP], weights)
    m = strap.modifiers.new("thick", "SOLIDIFY")
    m.thickness, m.offset = 0.008, 0
    i = min(range(len(pts)), key=lambda i: abs(pts[i].z - (CHEST_Z - 0.07)) + (0 if pts[i].y < NECK.y else 9))
    w = min(rest_suit, key=lambda q: (q[0] - pts[i]).length_squared)[1]
    bm = bmesh.new()
    ellipsoid(bm, pts[i] + Vector((0, -0.008, 0)), (0.03, 0.01, 0.019), sub=2)
    bm.verts.index_update()
    mesh_obj("buckle%d" % s, [v.co.copy() for v in bm.verts], [[v.index for v in f.verts] for f in bm.faces], [METAL],
             [w] * len(bm.verts))
    bm.free()

# two little furry buddies of our own, one awake and one asleep
def fur(bm, c, radii, count, length, mat):
    for _ in range(count):
        d = Vector((random.gauss(0, 1), random.gauss(0, 1), random.gauss(0, 1))).normalized()
        p = Vector(c) + Vector((d.x * radii[0], d.y * radii[1], d.z * radii[2])) * 0.96
        n = Vector((d.x / radii[0], d.y / radii[1], d.z / radii[2])).normalized()
        face = n.y < -0.55 and abs(d.x) < 0.75 and -0.35 < d.z < 0.55          # keep the face clear
        tip = p + (n + Vector((random.uniform(-.5, .5), random.uniform(-.5, .5), -0.55))).normalized() * length * (0.35 if face else 1.0)
        side = n.orthogonal().normalized() * 0.0013
        try:
            bm.faces.new((bm.verts.new(p - side), bm.verts.new(p + side), bm.verts.new(tip))).material_index = mat
        except ValueError:
            pass

EYE = principled("beye", "0a0610", 0.08)
GLINT = principled("glint", "ffffff", 0.3, emit="ffffff", strength=4.0)
NOSE = principled("nose", "a8486e", 0.45)
NOTE = principled("note", "d53cf0", 0.3, emit="d53cf0", strength=0.8)

def buddy(name, at, on, color, pale, awake):
    coat = principled(name + "coat", color, 0.75)
    light = principled(name + "light", pale, 0.75)
    bm = bmesh.new()
    x, y, z = at
    for c, radii, n, ln, mat in (((x, y + 0.015, z), (0.082, 0.075, 0.072), 2600, 0.032, 0),
                                 ((x, y - 0.02, z + 0.092), (0.072, 0.064, 0.062), 2200, 0.026, 0),
                                 ((x, y - 0.045, z + 0.012), (0.05, 0.04, 0.047), 700, 0.028, 1)):
        ellipsoid(bm, c, radii, mat)
        fur(bm, c, radii, n, ln, mat)
    hz, hy = z + 0.098, y - 0.02
    for s in (-1, 1):
        ear = (x + s * 0.06, hy + 0.006, hz + 0.064)
        ellipsoid(bm, ear, (0.028, 0.017, 0.032), 0)
        fur(bm, ear, (0.028, 0.017, 0.032), 260, 0.016, 0)
        paw = (x + s * 0.038, y - 0.062, z - 0.05)
        ellipsoid(bm, paw, (0.022, 0.032, 0.017), 1)
        fur(bm, paw, (0.022, 0.032, 0.017), 140, 0.01, 1)
        e = Vector((x + s * 0.029, hy - 0.062, hz + 0.006))
        if awake:
            ellipsoid(bm, e, (0.017, 0.012, 0.019), 2, 3)
            ellipsoid(bm, e + Vector((-0.005, -0.012, 0.006)), (0.0045, 0.003, 0.0045), 3, 2)
        else:
            tube(bm, [e + Vector((0.015 * u, -0.006 - 0.004 * (1 - u * u), -0.007 * (1 - u * u))) for u in (-1, -0.5, 0, 0.5, 1)], 0.0032, 2)
    ellipsoid(bm, (x, hy - 0.071, hz - 0.017), (0.009, 0.007, 0.006), 4, 2)
    tube(bm, [Vector((x + 0.008, hy, hz + 0.055)), Vector((x + 0.008, hy, hz + 0.135)), Vector((x + 0.04, hy, hz + 0.118))], 0.0055, 5)
    ellipsoid(bm, (x - 0.008, hy, hz + 0.072), (0.019, 0.015, 0.014), 5, 3)
    o = from_bm(name, bm, [coat, light, EYE, GLINT, NOSE, NOTE], on)
    return o

trap = max(p.z for p in suit_pts if 0.19 < abs(p.x) < 0.25)
buddies = [buddy("budA", (-0.265, NECK.y - 0.01, trap + 0.06), "clavicle_r", "8b6cc0", "e6dcf5", True),
           buddy("budB", (0.265, NECK.y - 0.01, trap + 0.06), "clavicle_l", "c4729f", "f7dcea", False)]

# ---- the dance: periodic in the 4 beats, so the loop has no seam ----
L = 1 if bone("upperarm_l").x > 0 else -1
rest3 = {b.name: (rig.matrix_world @ b.matrix_local).to_3x3().normalized() for b in rig.data.bones}
for pb in rig.pose.bones:
    pb.rotation_mode = "QUATERNION"

def turn(name, x=0.0, y=0.0, z=0.0):
    """Rotate a bone about the world's axes (degrees), relative to its parent."""
    world = Matrix.Rotation(math.radians(z), 3, "Z") @ Matrix.Rotation(math.radians(y), 3, "Y") @ Matrix.Rotation(math.radians(x), 3, "X")
    rig.pose.bones[name].rotation_quaternion = (rest3[name].inverted() @ world @ rest3[name]).to_quaternion()

def pose(beat):
    tau = math.tau
    hit = (0.5 + 0.5 * math.cos(tau * beat)) ** 2
    sway = math.sin(math.pi * beat)
    both = 0.5 - 0.5 * math.cos(math.pi * beat / 2)
    drop = 0.045 * hit
    rig.pose.bones["pelvis"].location = rest3["pelvis"].inverted() @ Vector((0.05 * sway, 0, -drop))
    turn("pelvis", 0, 3 * sway, 5 * sway)
    turn("spine_01", 2.5 * hit, 2 * sway, 3 * sway)
    turn("spine_02", 2.0 * hit, 2 * sway, 3 * sway)
    turn("spine_03", 1.5 * hit, 1 * sway, 2 * sway)
    turn("neck_01", 4 * hit - 1, -4 * sway, -6 * sway)
    turn("head", 9 * hit - 5, -5 * sway, -8 * sway)
    bend = math.degrees(math.acos(max(-1.0, min(1.0, 1 - drop / 0.9))))
    for side, s, tag in (("l", L, 1), ("r", -L, -1)):
        pump = 0.5 + 0.5 * tag * math.sin(math.pi * beat)
        up = pump * (1 - both) + (0.85 + 0.15 * math.sin(tau * beat)) * both
        turn("clavicle_" + side, 0, -s * 9 * up, 0)
        turn("upperarm_" + side, -34 - 10 * hit, -s * (-24 + 40 * up), s * 4 * sway)
        turn("lowerarm_" + side, -52 * (1 - both) - 18, -s * (38 + 86 * up + 7 * both * math.sin(tau * beat)), 0)
        turn("hand_" + side, -10, -s * 8 * up, 0)
        for finger, joints in (("index", (70, 85, 60)), ("middle", (75, 90, 60)), ("ring", (75, 90, 60)),
                               ("pinky", (70, 85, 60)), ("thumb", (15, 35, 40))):
            for k, a in enumerate(joints):
                pb = rig.pose.bones["%s_0%d_%s" % (finger, k + 1, side)]
                pb.rotation_quaternion = Matrix.Rotation(math.radians(a), 3, "X").to_quaternion()
        lift = max(0.0, tag * sway) * math.sin(tau * beat) ** 2
        knee = bend + 16 * lift
        turn("thigh_" + side, -knee, -s * 3, 0)
        turn("calf_" + side, 2 * knee, 0, 0)
        turn("foot_" + side, -knee, s * 3, 0)

# ---- camera, lights, render ----
cam_data = bpy.data.cameras.new("cam")
cam_data.lens = 110
cam = bpy.data.objects.new("cam", cam_data)
scene.collection.objects.link(cam)
tall = (top + 0.16 - (WAIST - 0.4)) * 1.27
look = Vector((0, 0, (top + 0.16 + WAIST - 0.4) / 2))
dist = tall * cam_data.lens / cam_data.sensor_width
cam.location = look + Vector((0, -dist, -0.3))
cam.rotation_euler = (look - cam.location).to_track_quat("-Z", "Y").to_euler()
scene.camera = cam

def area(name, at, color, power, size):
    d = bpy.data.lights.new(name, "AREA")
    d.color, d.energy, d.size = srgb(color)[:3], power, size
    o = bpy.data.objects.new(name, d)
    scene.collection.objects.link(o)
    o.location = Vector(at)
    o.rotation_euler = (look - o.location).to_track_quat("-Z", "Y").to_euler()

area("key", (-1.6, -2.2, 2.6), "fff1e6", 85, 1.2)
area("fill", (2.0, -1.8, 1.2), "b59cff", 25, 2.0)
area("rimL", (-1.5, 1.3, 2.3), "c04bff", 130, 0.7)
area("rimR", (1.5, 1.2, 1.9), "ff5fd2", 110, 0.7)
world = bpy.data.worlds.new("w")
scene.world = world
world.use_nodes = True
world.node_tree.nodes["Background"].inputs[0].default_value = srgb("2a1a45")
world.node_tree.nodes["Background"].inputs[1].default_value = 0.6

scene.render.engine = "CYCLES"
prefs = bpy.context.preferences.addons["cycles"].preferences
for kind in ("OPTIX", "CUDA", "HIP", "ONEAPI"):
    try:
        prefs.compute_device_type = kind
        prefs.get_devices()
        if any(d.type == kind for d in prefs.devices):
            for d in prefs.devices:
                d.use = d.type == kind
            scene.cycles.device = "GPU"
            print("DEVICE", kind)
            break
    except TypeError:
        pass
scene.cycles.samples = 64
scene.cycles.use_denoising = True
scene.render.use_persistent_data = True
scene.render.resolution_x = scene.render.resolution_y = SIZE
scene.render.film_transparent = True
scene.render.image_settings.file_format = "PNG"
scene.render.image_settings.color_mode = "RGBA"

os.makedirs(OUT, exist_ok=True)
for f in ONLY:
    pose(f * 4.0 / FRAMES)
    scene.render.filepath = os.path.join(OUT, "f%02d.png" % f)
    bpy.ops.render.render(write_still=True)
    print("FRAME", f, flush=True)
