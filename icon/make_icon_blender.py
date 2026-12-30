"""Blender 4.5: blender -b -t 4 -P make_icon_blender.py -- OUTPUT_DIRECTORY"""
import math
import sys
from pathlib import Path

import bpy
import numpy as np

output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
output.mkdir(parents=True, exist_ok=True)
scene = bpy.context.scene
scene.render.engine = "CYCLES"
scene.render.threads_mode = "FIXED"
scene.render.threads = 4
scene.cycles.samples = 24
scene.cycles.use_denoising = True
scene.cycles.max_bounces = 5
scene.render.film_transparent = True
scene.render.image_settings.file_format = "PNG"
scene.render.image_settings.color_mode = "RGBA"
scene.render.resolution_percentage = 100
scene.view_settings.view_transform = "Standard"
scene.world.use_nodes = True
scene.world.node_tree.nodes["Background"].inputs[0].default_value = (.58,.74,1,1)


def linear(hex_color):
    rgb = bytes.fromhex(hex_color)
    return (*[((c / 255 + .055) / 1.055) ** 2.4 for c in rgb], 1)


def finish(name, colors, direction=(-.48,.57,0), glass=0, rough=.2, shadow=False):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nodes = mat.node_tree.nodes
    nodes.clear()
    link = mat.node_tree.links.new
    position = nodes.new("ShaderNodeTexCoord").outputs["Generated"]
    dot = nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    link(position, dot.inputs[0])
    dot.inputs[1].default_value = direction
    offset = nodes.new("ShaderNodeMath")
    offset.operation = "ADD"
    link(dot.outputs["Value"], offset.inputs[0])
    offset.inputs[1].default_value = .5 - sum(direction)/2
    ramp = nodes.new("ShaderNodeValToRGB")
    link(offset.outputs[0], ramp.inputs[0])
    stops = ramp.color_ramp.elements
    stops.remove(stops[1])
    for i, color in enumerate(colors):
        stop = stops[0] if i == 0 else stops.new(i/(len(colors)-1))
        stop.color = linear(color)
    tint = ramp.outputs[0]
    if shadow:
        ao = nodes.new("ShaderNodeAmbientOcclusion")
        ao.samples = 3
        ao.inputs["Distance"].default_value = .43
        mix = nodes.new("ShaderNodeMixRGB")
        mix.blend_type = "MULTIPLY"
        mix.inputs[0].default_value = .65
        link(tint, mix.inputs[1])
        link(ao.outputs[0], mix.inputs[2])
        tint = mix.outputs[0]
    glow = nodes.new("ShaderNodeEmission")
    link(tint, glow.inputs[0])
    result = glow.outputs[0]
    if glass:
        pane = nodes.new("ShaderNodeBsdfGlass")
        pane.inputs["Roughness"].default_value = rough
        pane.inputs["IOR"].default_value = 1.38
        blend = nodes.new("ShaderNodeMixShader")
        blend.inputs[0].default_value = glass
        link(result, blend.inputs[1])
        link(pane.outputs[0], blend.inputs[2])
        result = blend.outputs[0]
    link(result, nodes.new("ShaderNodeOutputMaterial").inputs[0])
    return mat


def plate(name, outline, z, depth, mat, bevel=0):
    n = len(outline)
    vertices = [(x,y,h) for h in (z-depth,z) for x,y in outline]
    faces = [tuple(reversed(range(n))), tuple(range(n,2*n))]
    for i in range(n):
        j = (i+1)%n
        faces.append((i,j,j+n,i+n))
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(vertices, [], faces)
    mesh.materials.append(mat)
    obj = bpy.data.objects.new(name, mesh)
    scene.collection.objects.link(obj)
    if bevel:
        edge = obj.modifiers.new("Polish","BEVEL")
        edge.width = bevel
        edge.segments = 5
        edge.limit_method = "ANGLE"
        edge.angle_limit = .6
        edge.harden_normals = True
    return obj


def arc(x,y,r,start,end):
    return [(x+r*math.cos(a),y+r*math.sin(a))
            for a in np.linspace(math.radians(start),math.radians(end),49)]


def tile(h):
    return sum((arc(x,y,h-2.47,a,a+90) for x,y,a in
                [(2.47,2.47,0),(-2.47,2.47,90),(-2.47,-2.47,180),(2.47,-2.47,270)]),[])


def spline(h):
    anchors = [(-h,-1.08),(-1.52,1.56),(1.52,-1.56),(h,.78)]
    points, normals = [], []
    for (x,y),(u,v) in zip(anchors,anchors[1:]):
        # Cubic Bezier, with horizontal handles at both ends.
        for t in np.arange(128)/128:
            s = 1-t
            px = x+(u-x)*(3*s*s*t*.32+3*s*t*t*.68+t**3)
            py = y+(v-y)*t*t*(3-2*t)
            dx = (u-x)*3*(.32*s*s+.72*s*t+.32*t*t)
            dy = (v-y)*6*s*t
            length = math.hypot(dx,dy)
            points.append((px,py))
            normals.append((-dy/length,dx/length))
    return np.array(points+[anchors[-1]]), np.array(normals+[(0,1)])


def render(small):
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    bpy.ops.object.camera_add(location=(0,0,16))
    scene.camera = bpy.context.object
    scene.camera.data.type = "ORTHO"
    scene.camera.data.ortho_scale = 10
    bpy.ops.object.light_add(type="AREA", location=(-4,5,7))
    light = bpy.context.object
    light.data.energy = 410
    light.data.shape = "DISK"
    light.data.size = 5
    light.rotation_euler = (-light.location).to_track_quat("-Z","Y").to_euler()
    h = 4.6 if small else 4.49
    if not small:
        rim = finish("Edge",["5661ce","96baff","edffff"],(-.38,.69,0),.24,.12)
        plate("Crystal rim",tile(4.6),0,.22,rim,.09)
    blue = finish("Sky",["3936c7","415bf0","287ffa","27b2ff","61e2ff"],
                  (-.48,.57,0),shadow=not small)
    plate("Enamel",tile(h),.09,.12,blue,.036 if not small else 0)
    path, normal = spline(h)
    bottom = arc(-2.47,-2.47,h-2.47,180,270)+arc(2.47,-2.47,h-2.47,270,360)
    frost = finish("Frost",["615cf7","72a0ff","89dfff"],(-.62,.42,0),
                   0 if small else .26,.32,not small)
    plate("Lower pane",bottom+list(reversed(path)),.16,.064,frost,.018 if not small else 0)
    white = finish("Porcelain",["eef6ff","ffffff"],(0,1,0))
    width = .44 if small else .255
    curve = list(path-width*normal)+list(reversed(path+width*normal))
    plate("Response",curve,.23,.065,white,.02 if not small else 0)
    if not small:
        for x,y,colors in [(-1.52,1.56,["2686fc","77caff","d4faff"]),
                           (1.52,-1.56,["4254e6","8daaff","d6ecff"])]:
            def disk(r):
                return arc(x,y,r,0,360)[:-1]
            plate("Collar",disk(.97),.35,.115,white,.05)
            core = finish("Backing",colors,(-.18,.9,0))
            plate("Backing",disk(.722),.365,.014,core)
            lens = finish("Lens",colors,(-.22,.92,0),.82,.105)
            plate("Lens",disk(.725),.56,.193,lens,.094)
    size = 256 if small else 1024
    scene.render.resolution_x = scene.render.resolution_y = size
    filename = output / ("icon_small_256.png" if small else "icon_1024.png")
    scene.render.filepath = str(filename)
    bpy.ops.render.render(write_still=True)
    return bpy.data.images.load(str(filename),check_existing=False)


def preview(large, small):
    canvas = np.ones((344,672,4),dtype=np.float32)
    for start,bg in [(0,"1c2028"),(336,"edf1f8")]:
        canvas[:,start:start+336] = linear(bg)
        for source,size,cx,cy in [(large,256,168,198),(large,48,104,36),
                                  (small,32,176,36),(small,16,232,36)]:
            thumb = source.copy()
            thumb.scale(size,size)
            pixels = np.array(thumb.pixels[:]).reshape(size,size,4)
            rgb = pixels[:,:,:3]
            rgb[:] = np.where(rgb <= .04045, rgb/12.92, ((rgb+.055)/1.055)**2.4)
            x,y = start+cx-size//2,cy-size//2
            target = canvas[y:y+size,x:x+size,:3]
            target[:] += (pixels[:,:,:3]-target)*pixels[:,:,3:]
            bpy.data.images.remove(thumb)
    img = bpy.data.images.new("Sizes",672,344,float_buffer=True)
    img.pixels.foreach_set(canvas.ravel())
    img.save_render(str(output/"preview.png"))


preview(render(False),render(True))

