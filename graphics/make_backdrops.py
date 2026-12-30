"""Blender 4.5: blender -b -t 4 -P make_backdrops.py -- OUTPUT_DIRECTORY [abc]"""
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
scene.render.threads = 8
scene.cycles.samples = 12
scene.cycles.use_denoising = True
scene.cycles.max_bounces = 5
scene.render.film_transparent = True
scene.render.image_settings.file_format = "OPEN_EXR"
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



scene.render.resolution_x = 1600
scene.render.resolution_y = 800
scene.render.dither_intensity = 1.4
frame = [(0,0),(16,0),(16,8),(0,8)]


def atmosphere(key):
    # A continuous light field behind the glass and a matching veil for type.
    y,x = np.mgrid[0:800,0:1600]/100
    rgba = np.ones((800,1600,4), dtype=np.float32)
    rgba[:,:,:3] = linear("080e27")[:3]
    def pool(cx,cy,w,h,color):
        power = np.exp(-((x-cx)/w)**2-((y-cy)/h)**2)
        rgba[:,:,:3] += power[:,:,None]*linear(color)[:3]
    pool(2,8,6,5,"102344")
    pool(6,-1,5,3,"1b1852")
    pool(11,4,4,5,"143b99")
    pool(14,1,3.9,3.6,"4528c7")
    if key == "a":
        pool(10,6,2.6,2.6,"158ee6")
        pool(8,1,3,1.4,"1549aa")
    elif key == "b":
        pool(10,3,2.8,3.6,"0479c2")
        pool(14,6,2,3,"393acc")
    else:
        pool(12.8,4,2.6,2.6,"45bdff")
        pool(9.8,7,2.6,3,"135eaa")
    return rgba[:,:,:3]

def curve():
    anchors = [(-2,2.2),(2.8,.56),(7.98,1.71),(10.9,6.48),(13.7,3.2),(17.8,7)]
    p = []
    for (x,y),(u,v) in zip(anchors,anchors[1:]):
        for t in np.arange(160)/160:
            p.append((x+t*(u-x),y+(v-y)*t*t*(3-2*t)))
    p = np.array(p)
    normal = np.gradient(p,axis=0)[:,::-1]*[-1,1]
    normal /= np.linalg.norm(normal,axis=1)[:,None]
    for lo,hi,z,colors,g in [
        (-.42,.22,0,["3638c8","468afa","83e5ff"],.62),
        (.19,.22,.04,["809cff","d8ffff"],.12),
        (-.42,-.405,.04,["4444f5","a3dcff"],.2)]:
        plate("Ribbon",list(p+lo*normal)+list((p+hi*normal)[::-1]),z,.12,
              finish("Frost",colors,(-.25,.8,0),g,.28),.005)
    for x,y in anchors[2:4]:
        for r,z,colors,g in [(.57,.22,["5661ce","96baff","edffff"],.25),
                             (.48,.39,["214ae6","57baff","d4faff"],.32)]:
            plate("Point",arc(x,y,r,0,360)[:-1],z,.17,
                  finish("Lens",colors,(-.22,.92,0),g,.105),.075)


def bars():
    for i,h in enumerate([1.3,2.1,1.6,3.2,4.7,3.65,5.9,7.68,6.4,4.8,6,7.3,5.45,3.8]):
        x = 4.65+i*.875
        cold = i < 8
        colors = ["201992","225ae9","67eaff"] if cold else ["241060","4830ec","8faaff"]
        for r,z,g,tint in [(.346,0,.38,["3635ce","629aff","d6ffff"]),
                           (.324,.04,.29,colors)]:
            outline = [(x-r,-1),(x+r,-1)]+arc(x,h-.346,r,0,180)
            plate("Level",outline,z,.035,finish("Ice",tint,(-.15,.94,0),g,.32),.015)


def rings():
    for i in range(10):
        r = .86+i*.813
        for offset,width,z,colors,g in [
            (0,.117,0,["5145f1","5885ee","85edff"],.74),
            (.106,.012,.03,["7467ff","76caff","d3ffff"],.27)]:
            path = bpy.data.curves.new("Ripple","CURVE")
            path.dimensions = "3D"
            path.bevel_depth = width
            path.bevel_resolution = 5
            line = path.splines.new("POLY")
            line.points.add(719)
            for pt,a in zip(line.points,np.arange(720)*math.pi/360):
                pt.co = (12.8+(r+offset)*math.cos(a),3.84+(r+offset)*math.sin(a),z,1)
            line.use_cyclic_u = True
            path.materials.append(finish("Crystal",colors,(-.32,.8,0),g,.24))
            scene.collection.objects.link(bpy.data.objects.new("Ripple",path))



# Photograph all the glass in one pass. Leave room for the outer rings.
keys = (sys.argv[sys.argv.index("--")+2:] or ["abc"])[0]
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)
width = 1600 + 2300*(len(keys)-1)
scene.render.resolution_x = width
bpy.ops.object.camera_add(location=(width/200,4,20),rotation=(0,0,0))
scene.camera = bpy.context.object
scene.camera.data.type = "ORTHO"
scene.camera.data.ortho_scale = width/100
for i,key in enumerate(keys):
    existing = set(scene.objects)
    {"a":curve,"b":bars,"c":rings}[key]()
    for obj in set(scene.objects)-existing:
        obj.location.x += i*23
bpy.context.view_layer.update()
atlas = output / "glass_pass.exr"
scene.render.filepath = str(atlas)
bpy.ops.render.render(write_still=True)
source = bpy.data.images.load(str(atlas),check_existing=False)
pixels = np.empty((800,width,4),dtype=np.float32)
source.pixels.foreach_get(pixels.ravel())
bpy.data.images.remove(source)
atlas.unlink()
scene.render.image_settings.file_format = "PNG"
scene.render.image_settings.color_mode = "RGB"
for i,key in enumerate(keys):
    glass = pixels[:,2300*i:2300*i+1600]
    sky = atmosphere(key)
    x = np.arange(1600)
    fade = np.interp(x,[0,360,630,830,1130,1600],[.009,.014,.052,.32,.83,.68])
    if key == "c":
        fade *= .58
    rgb = sky + fade[None,:,None]*(glass[:,:,:3]-sky*glass[:,:,3:])
    canvas = np.ones((800,1600,4),dtype=np.float32)
    canvas[:,:,:3] = rgb
    img = bpy.data.images.new(key,1600,800,float_buffer=True)
    img.pixels.foreach_set(canvas.ravel())
    img.save_render(str(output / f"backdrop_{key}.png"))
    print(key, "alpha range",glass[:,:,3].min(),glass[:,:,3].max())
