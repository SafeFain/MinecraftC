#!/usr/bin/env python3
"""Deterministically generate MinecraftC's original block-style entity GLBs."""
import math, argparse, json, pathlib, struct, zlib
import texture_generator
import entity_appearance

VERSION = 5  # Player, fixture and projectile format.
MOB_VERSION = 7
SEED = 0x4D43474C

# Quaternion components are frozen as decimal constants instead of calling
# libm.  sin/cos can differ in the last bit between operating systems, and a
# one-ulp animation difference changes the byte-for-byte glTF output.
_HALF_PI = 1.5707963267948966
_QUAT_HALF = {
    0.0: (0.0, 1.0),
    0.10: (0.04997916927067833, 0.9987502603949663),
    -0.10: (-0.04997916927067833, 0.9987502603949663),
    0.15: (0.07492970727274234, 0.9971888181122075),
    -0.15: (-0.07492970727274234, 0.9971888181122075),
    0.20: (0.09983341664682815, 0.9950041652780258),
    -0.20: (-0.09983341664682815, 0.9950041652780258),
    0.25: (0.12467473338522769, 0.992197667229329),
    -0.25: (-0.12467473338522769, 0.992197667229329),
    0.28: (0.1395431146442365, 0.9902159962126371),
    -0.28: (-0.1395431146442365, 0.9902159962126371),
    0.30: (0.14943813247359922, 0.9887710779360422),
    -0.30: (-0.14943813247359922, 0.9887710779360422),
    0.35: (0.17410813759359595, 0.9847265389049334),
    -0.35: (-0.17410813759359595, 0.9847265389049334),
    0.38: (0.18885889497650057, 0.9820042351172703),
    -0.38: (-0.18885889497650057, 0.9820042351172703),
    0.42: (0.20845989984609956, 0.9780309147241483),
    -0.42: (-0.20845989984609956, 0.9780309147241483),
    0.48: (0.23770262642713458, 0.9713379748520297),
    -0.48: (-0.23770262642713458, 0.9713379748520297),
    0.55: (0.27154693695611287, 0.962425197628238),
    -0.55: (-0.27154693695611287, 0.962425197628238),
    0.72: (0.35227423327508994, 0.9358968236779348),
    -0.72: (-0.35227423327508994, 0.9358968236779348),
    1.05: (0.5012130046737979, 0.8653239416229412),
    -1.05: (-0.5012130046737979, 0.8653239416229412),
    1.15: (0.5438347906836426, 0.8391923024206541),
    -1.15: (-0.5438347906836426, 0.8391923024206541),
    1.35: (0.6248973167276999, 0.7807069511324468),
    -1.35: (-0.6248973167276999, 0.7807069511324468),
    _HALF_PI: (0.7071067811865475, 0.7071067811865476),
    -_HALF_PI: (-0.7071067811865475, 0.7071067811865476),
}
MODELS = {
    "cow": ((0.90,1.20,1.30),(112,72,48,255)),
    "pig": ((0.86,0.95,1.15),(225,132,151,255)),
    "sheep": ((0.96,1.20,1.25),(224,222,207,255)),
    "chicken": ((0.46,0.70,0.48),(236,229,190,255)),
    "zombie": ((0.62,1.78,0.42),(78,139,104,255)),
    "skeleton": ((0.48,1.78,0.34),(196,192,174,255)),
    "spider": ((1.25,0.58,1.20),(64,48,55,255)),
    "blastling": ((0.72,1.35,0.72),(105,170,102,255)),
    "villager": ((0.62,1.80,0.48),(162,111,72,255)),
    "zombie_villager": ((0.62,1.80,0.48),(78,132,80,255)),
    "iron_golem": ((1.35,2.70,1.0),(185,187,168,255)),
}

def png(color, accent):
    width=height=16; raw=bytearray()
    for y in range(height):
        raw.append(0)
        for x in range(width):
            raw.extend(accent if ((x//4+y//4)&1) else color)
    def chunk(kind,data):
        return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data)&0xffffffff)
    return b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",width,height,8,6,0,0,0))+chunk(b"IDAT",zlib.compress(bytes(raw),0))+chunk(b"IEND",b"")

class Buffer:
    def __init__(self): self.data=bytearray(); self.views=[]; self.accessors=[]
    def add(self,data,target=None):
        while len(self.data)%4:self.data.append(0)
        offset=len(self.data);self.data.extend(data)
        view={"buffer":0,"byteOffset":offset,"byteLength":len(data)}
        if target:view["target"]=target
        self.views.append(view);return len(self.views)-1
    def accessor(self,view,component,count,kind,offset=0,minimum=None,maximum=None,normalized=False):
        a={"bufferView":view,"byteOffset":offset,"componentType":component,"count":count,"type":kind}
        if minimum is not None:a["min"]=minimum
        if maximum is not None:a["max"]=maximum
        if normalized:a["normalized"]=True
        self.accessors.append(a);return len(self.accessors)-1

def build(name,size,color):
    sx,sy,sz=size; x=sx/2; z=sz/2
    faces=[((0,0,-1),[(-x,0,-z),(x,0,-z),(x,sy,-z),(-x,sy,-z)]),
           ((0,0,1),[(x,0,z),(-x,0,z),(-x,sy,z),(x,sy,z)]),
           ((-1,0,0),[(-x,0,z),(-x,0,-z),(-x,sy,-z),(-x,sy,z)]),
           ((1,0,0),[(x,0,-z),(x,0,z),(x,sy,z),(x,sy,-z)]),
           ((0,1,0),[(-x,sy,-z),(x,sy,-z),(x,sy,z),(-x,sy,z)]),
           ((0,-1,0),[(-x,0,z),(x,0,z),(x,0,-z),(-x,0,-z)])]
    vertices=bytearray();indices=[];uv=((0,0),(1,0),(1,1),(0,1))
    for normal,points in faces:
        base=len(indices)//6*4
        for point,tex in zip(points,uv):
            vertices.extend(struct.pack("<3f3f2f4H4f",*point,*normal,*tex,0,0,0,0,1,0,0,0))
        indices += [base,base+1,base+2,base,base+2,base+3]
    buf=Buffer(); vv=buf.add(vertices,34962);iv=buf.add(struct.pack("<36H",*indices),34963)
    pos=buf.accessor(vv,5126,24,"VEC3",0,[-x,0,-z],[x,sy,z]); normal=buf.accessor(vv,5126,24,"VEC3",12)
    tex=buf.accessor(vv,5126,24,"VEC2",24); joints=buf.accessor(vv,5123,24,"VEC4",32)
    weights=buf.accessor(vv,5126,24,"VEC4",40); inds=buf.accessor(iv,5123,36,"SCALAR")
    # Interleaved vertex attributes share one 64-byte-stride view.
    buf.views[vv]["byteStride"]=64
    inverse=buf.add(struct.pack("<16f",1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1)); iba=buf.accessor(inverse,5126,1,"MAT4")
    times=buf.add(struct.pack("<2f",0,1)); time_a=buf.accessor(times,5126,2,"SCALAR",0,[0],[1])
    animations=[]
    values={"idle":((0,0,0),(0,.025,0)),"walk":((-.04,0,0),(.04,.035,0)),
            "hurt":((0,0,0),(0,.12,.10)),"death":((0,0,0),(0,-sy*.55,.25))}
    for clip,(a,b) in values.items():
        view=buf.add(struct.pack("<6f",*a,*b)); output=buf.accessor(view,5126,2,"VEC3")
        animations.append({"name":clip,"samplers":[{"input":time_a,"output":output,"interpolation":"LINEAR"}],
                           "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]})
    accent=tuple(max(0,min(255,c+(22 if i<3 else 0))) for i,c in enumerate(color))
    image=png(color,accent); image_view=buf.add(image)
    doc={"asset":{"version":"2.0","generator":f"MinecraftC entity generator v{VERSION} seed {SEED}"},
         "scene":0,"scenes":[{"nodes":[0,1]}],
         "nodes":[{"name":"root_bone"},{"name":name,"mesh":0,"skin":0}],
         "skins":[{"name":name+"_skin","joints":[0],"skeleton":0,"inverseBindMatrices":iba}],
         "meshes":[{"name":name+"_block","primitives":[{"attributes":{"POSITION":pos,"NORMAL":normal,"TEXCOORD_0":tex,"JOINTS_0":joints,"WEIGHTS_0":weights},"indices":inds,"material":0}]}],
         "materials":[{"name":name+"_pixels","doubleSided":True,"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0,"roughnessFactor":1}}],
         "textures":[{"sampler":0,"source":0}],"samplers":[{"magFilter":9728,"minFilter":9728,"wrapS":33071,"wrapT":33071}],
         "images":[{"name":name+"_texture","mimeType":"image/png","bufferView":image_view}],
         "animations":animations,"accessors":buf.accessors,"bufferViews":buf.views,"buffers":[{"byteLength":len(buf.data)}]}
    encoded=json.dumps(doc,sort_keys=True,separators=(",",":"),ensure_ascii=True).encode()
    encoded+=b" "*((-len(encoded))%4); binary=bytes(buf.data)+b"\0"*((-len(buf.data))%4)
    total=12+8+len(encoded)+8+len(binary)
    return struct.pack("<4sII",b"glTF",2,total)+struct.pack("<II",len(encoded),0x4E4F534A)+encoded+struct.pack("<II",len(binary),0x004E4942)+binary

def parts_for(name):
    if name in {"cow","pig","sheep"}:
        return [("body",(0,.78,.10),(.9,.62,1.05)),("head",(0,.92,-.62),(.62,.55,.42)),
                ("leg_fl",(-.28,.26,-.30),(.18,.52,.18)),("leg_fr",(.28,.26,-.30),(.18,.52,.18)),
                ("leg_bl",(-.28,.26,.40),(.18,.52,.18)),("leg_br",(.28,.26,.40),(.18,.52,.18))]
    if name=="chicken":
        return [("body",(0,.38,0),(.46,.38,.46)),("head",(0,.68,-.18),(.34,.34,.34)),
                ("wing_l",(-.28,.40,0),(.10,.28,.32)),("wing_r",(.28,.40,0),(.10,.28,.32)),
                ("leg_l",(-.10,.12,0),(.08,.24,.08)),("leg_r",(.10,.12,0),(.08,.24,.08))]
    if name=="iron_golem":
        return [("body",(0,1.55,0),(.95,1.15,.60)),("head",(0,2.40,-.10),(.65,.65,.65)),
                ("arm_l",(-.62,1.38,0),(.32,1.55,.38)),("arm_r",(.62,1.38,0),(.32,1.55,.38)),
                ("leg_l",(-.28,.52,0),(.38,1.04,.40)),("leg_r",(.28,.52,0),(.38,1.04,.40))]
    if name in {"zombie","skeleton","player","villager","zombie_villager"}:
        thin=.14 if name=="skeleton" else .22
        return [("body",(0,1.03,0),(.52,.68,.34)),("head",(0,1.55,0),(.50,.50,.50)),
                ("arm_l",(-.36,1.03,0),(thin,.72,thin)),("arm_r",(.36,1.03,0),(thin,.72,thin)),
                ("leg_l",(-.15,.38,0),(thin,.76,thin)),("leg_r",(.15,.38,0),(thin,.76,thin))]
    if name=="spider":
        result=[("body",(0,.34,.15),(.80,.32,.72)),("head",(0,.32,-.40),(.58,.30,.34))]
        for i,z in enumerate((-.38,-.12,.14,.40)):
            result += [(f"leg_l{i}",(-.55,.05,z),(.46,.10,.12)),(f"leg_r{i}",(.55,.05,z),(.46,.10,.12))]
        return result
    return [("body",(0,.80,0),(.64,.70,.62)),("head",(0,1.28,0),(.58,.42,.56)),
            ("leg_fl",(-.22,.27,-.20),(.18,.54,.18)),("leg_fr",(.22,.27,-.20),(.18,.54,.18)),
            ("leg_bl",(-.22,.27,.20),(.18,.54,.18)),("leg_br",(.22,.27,.20),(.18,.54,.18))]

def joint_pivot(name, part, center, dims):
    """Return the attachment point that animated parts rotate around."""
    x,y,z=center; dx,dy,dz=(value/2 for value in dims)
    if part.startswith("leg_") or part.startswith("arm_"):
        if name == "spider":
            return (x + dx if part.startswith("leg_l") else x - dx, y, z)
        return (x, y + dy, z)
    if part.startswith("wing_"):
        return (x + dx if part.endswith("_l") else x - dx, y, z)
    if part == "head":
        if name in {"cow", "pig", "sheep", "chicken", "spider"}:
            return (x, y, z + dz)
        return (x, y - dy, z)
    return center

def motion_clips(species, nodes, joints, animation, native):
    # Round trig results before packing for identical keyframes across libm implementations.
    def wave(a):
        return round(math.sin(a), 9)

    def rotate(part, angles, axis=0):
        def quaternion(a):
            q = [0, 0, 0, round(math.cos(a/2), 9)]
            q[axis] = wave(a/2)
            return q
        return (0 if part=="root" else joints[part]), "rotation", [quaternion(a) for a in angles]

    def move(part, offsets):
        index = joints[part]
        origin = nodes[index]["translation"]
        return index, "translation", [tuple(x+y for x,y in zip(origin,d)) for d in offsets]

    def squash(values):
        return 0, "scale", [(1-(v-1)*.45, v, 1-(v-1)*.45) for v in values]

    for part in ("snout","ear_l","ear_r","tusk_l","tusk_r"):
        if part in joints:
            child = joints[part]
            head = nodes[joints["head"]]
            nodes[0]["children"].remove(child)
            head.setdefault("children", []).append(child)
            nodes[child]["translation"] = [a-b for a,b in zip(nodes[child]["translation"],head["translation"])]

    cube = species in ("slime","magma_cube")
    flying = species in ("ghast","blaze")
    flat = cube or flying or species=="strider"
    period = 2.5 + (sum(map(ord,species))%20)*.1
    breath = [(0,y,0) for y in (0,.012,0)]
    idle = [squash((1,1.012,1))] if flat else [move("body",breath),move("head",breath)]
    animation("idle",period,idle)
    dip = {"cow":.34,"sheep":.42,"pig":.23,"chicken":.5,"villager":.16,
           "piglin":.35,"hoglin":.29,"zoglin":.18,"enderman":.035}.get(species,.09)
    variant = [rotate("head",[0,-dip,0,-dip*.7,0] if species=="chicken" else [0,-dip,0])]
    if species in ("piglin","piglin_brute","zombified_piglin"):
        variant += [rotate("ear_l",[0,.14,0],2),rotate("ear_r",[0,-.14,0],2)]
    if species in ("zombie","zombie_villager","zombified_piglin"):
        variant = [rotate("head",[0,.11,0],2)]
    animation("idle_variant",1.4,idle if flat else variant)
    animation("sleep",4,idle if flat else [rotate("head",[-.08,-.11,-.08])])
    if cube:
        amount = .15 if species=="slime" else .12
        animation("crouch",.15,[squash([1,1-amount,1-amount])])
        animation("jump",.36,[squash([1+amount*.8,1.06,1+amount*.8])])
        animation("airborne",.45,[squash([1,1.035,1])])
        animation("land",.18,[squash([1,1-amount,1.025,1])])
        animation("walk",.7,[squash([1,1.04,1])])
    elif flying:
        for clip,amount in (("hover",.05),("fly",.09),("walk",.07)):
            frames = [i*math.pi/4 for i in range(9)]
            channels = [(0,"translation",[(0,amount*wave(a),0) for a in frames])]
            if clip=="fly":
                channels.append(rotate("root",[-.06]*9))
            for j,part in enumerate(k for k in joints if k.startswith("leg_")):
                if species=="blaze":
                    x,y,z = nodes[joints[part]]["translation"]
                    channels.append(move(part,[(x*(wave(a+math.pi/2)-1)-z*wave(a),
                        .04*wave(a+j),z*(wave(a+math.pi/2)-1)+x*wave(a)) for a in frames]))
                else:
                    channels.append(rotate(part,[.14*wave(a+j*.8) for a in frames]))
            animation(clip,3.6 if species=="ghast" else 2.4,channels)
    else:
        jump = [rotate("body",[0,-.08,0])]
        fall = [rotate("body",[0,.055,0])]
        if species=="chicken":
            fall = [rotate("wing_l",[.2,1.1,.2],2),rotate("wing_r",[-.2,-1.1,-.2],2)]
        animation("jump",.5,jump)
        animation("airborne",.24 if species=="chicken" else .7,fall)
        animation("land",.18,[squash([1,.97,1])])
        amplitude = {"iron_golem":.32,"enderman":.31,"piglin_brute":.36,
                     "strider":.55,"wither_skeleton":.52,"chicken":.56}.get(species,.42)
        walk = []
        for j,part in enumerate(k for k in joints if k.startswith(("leg_","arm_"))):
            phase = (1,-1,-1,1)[j%4]
            if species=="spider":
                walk.append(rotate(part,[.28*wave(i*math.pi/4+j*1.57) for i in range(9)],1))
                walk.append(move(part,[(0,.065*max(0,wave(i*math.pi/4+j*1.57)),0) for i in range(9)]))
                continue
            arm = part.startswith("arm")
            reach = -.72 if arm and species in ("zombie","zombie_villager") else 0
            swing = amplitude*phase*(.25 if arm and reach else .65 if arm else 1)
            if species in ("zombie","zoglin","zombified_piglin","zombie_villager") and j%2:
                swing *= .68
            walk.append(rotate(part,[reach+swing,reach-swing,reach+swing]))
        if species in ("iron_golem","strider","hoglin","zoglin"):
            walk.append(rotate("root",[.035,-.035,.035],2))
        duration = {"chicken":.57,"pig":.81,"iron_golem":1.35,"zombie":1.18,
                    "zoglin":.83,"enderman":1.23,"piglin_brute":1.13}.get(species,1.)
        animation("walk",duration,walk)
    if native:
        if cube or flying:
            action = [squash([1,1.07,1])]
        elif "arm_r" in joints:
            action = [rotate("arm_r",[0,-.95,.1]),rotate("arm_l",[0,-.35,0])]
        else:
            action = [rotate("head",[-.12,.29,0])]
        animation("attack",.55,action)


def build_v2(name,size,color,species=None):
    del size
    parts=parts_for(name);buf=Buffer()
    normals=((0,0,-1),(0,0,1),(-1,0,0),(1,0,0),(0,1,0),(0,-1,0))
    face_names=("front","back","left","right","top","bottom")
    def semantic(part,face):
        if part=="head": return "head_"+face
        if part=="body": return "body_"+face
        if part.startswith("wing_"): return "limb_secondary"
        if name in {"zombie","skeleton","player","villager","zombie_villager","iron_golem"} and part.startswith("leg_"): return "limb_secondary"
        return "limb_primary"
    def tile_uv(slot):
        index=texture_generator.ENTITY_SKIN_LAYOUT[slot];tx,ty=index%4,index//4
        u0=(tx*16+.5)/64;u1=(tx*16+15.5)/64
        v0=(ty*16+.5)/64;v1=(ty*16+15.5)/64
        # PNG row zero is the visual top; bottom vertices therefore use v1.
        return ((u0,v1),(u1,v1),(u1,v0),(u0,v0))
    boxes,sockets=entity_appearance.details(species,parts) if species else ([],{})
    if name=="player":
        sockets={"head":"head","face":"head","chest":"body","back":"body","waist":"body",
                 "hand_l":"arm_l","hand_r":"arm_r"}
    swatches=[]
    attachments={}
    bones={part:i for i,(part,_,_) in enumerate(parts,1)}
    geometry=[(i,part,center,dims,None) for i,(part,center,dims) in enumerate(parts,1)]
    for parent,center,dims,color,rule in boxes:
        if rule:
            joint=attachments.setdefault((parent,rule),len(parts)+1+len(attachments))
        else:
            joint=bones[parent]
        if color not in swatches: swatches.append(color)
        slot=swatches.index(color)
        assert slot<512
        uv=((32.5+slot%32)/64,(48.5+slot//32)/64)
        geometry.append((joint,parent,center,dims,[uv]*4))
    def primitive(group, rigid=False):
        vertices=bytearray()
        indices=[]
        for joint,part,center,dims,detail in group:
            cx,cy,cz=center;dx,dy,dz=(v/2 for v in dims)
            corners=[(cx-dx,cy-dy,cz-dz),(cx+dx,cy-dy,cz-dz),(cx+dx,cy+dy,cz-dz),(cx-dx,cy+dy,cz-dz),
                     (cx-dx,cy-dy,cz+dz),(cx+dx,cy-dy,cz+dz),(cx+dx,cy+dy,cz+dz),(cx-dx,cy+dy,cz+dz)]
            faces=((0,1,2,3),(5,4,7,6),(4,0,3,7),(1,5,6,2),(3,2,6,7),(4,5,1,0))
            for normal,face,face_name in zip(normals,faces,face_names):
                if detail and any(other_joint==joint and
                        all(abs(corners[k][axis]-c[axis]) < size[axis]*.5-1e-6
                            for k in face for axis in range(3))
                        for other_joint,_,c,size,_ in group):
                    # A face strictly inside a solid on the same bone stays hidden.
                    continue
                base=len(vertices)//64
                for corner,tex in zip(face,detail or tile_uv(semantic(part,face_name))):vertices.extend(struct.pack("<3f3f2f4H8x4f",*corners[corner],*normal,*tex,joint,0,0,0,1,0,0,0))
                # glTF uses counter-clockwise front faces. The cuboid corner
                # lists above are clockwise when viewed from the outward normal.
                indices += [base,base+2,base+1,base,base+3,base+2]
        vv=buf.add(vertices,34962);buf.views[vv]["byteStride"]=64
        iv=buf.add(struct.pack("<%dH"%len(indices),*indices),34963);count=len(vertices)//64
        all_points=[(c[0]+sx*d[0]/2,c[1]+sy*d[1]/2,c[2]+sz*d[2]/2) for _,_,c,d,_ in group for sx in (-1,1) for sy in (-1,1) for sz in (-1,1)]
        minimum=[min(p[i] for p in all_points) for i in range(3)];maximum=[max(p[i] for p in all_points) for i in range(3)]
        attrs={"POSITION":buf.accessor(vv,5126,count,"VEC3",0,minimum,maximum),"NORMAL":buf.accessor(vv,5126,count,"VEC3",12),
               "TEXCOORD_0":buf.accessor(vv,5126,count,"VEC2",24),"JOINTS_0":buf.accessor(vv,5123,count,"VEC4",32),"WEIGHTS_0":buf.accessor(vv,5126,count,"VEC4",48)}
        inds=buf.accessor(iv,5123,len(indices),"SCALAR")
        if rigid:
            del attrs["JOINTS_0"], attrs["WEIGHTS_0"]
        return {"attributes":attrs,"indices":inds,"material":0}

    # Large wardrobes use independent rigid meshes, so invisible outfits never
    # reach the vertex shader. Small accessories stay in the main skin.
    wardrobe=species in ("villager","zombie_villager")
    base=primitive([g for g in geometry if not wardrobe or g[0]<=len(parts)])
    meshes=[{"name":name+"_blocks","primitives":[base]}]
    # Floating rods pivot about their centers. Tentacles hang from their top.
    pivots=[(0,0,0)]+[center if species=="blaze" and part.startswith("leg_")
                       else joint_pivot(species if species in ("ghast","blaze") else name,part,center,dims)
                       for part,center,dims in parts]
    matrices=[]
    anchors={}
    for key,parent in sockets.items():
        _,(x,y,z),(w,h,d)=parts[bones[parent]-1]
        anchors[key]={"head":(x,y+h/2,z), "face":(x,y,z-d/2),
                      "chest":(x,y,z-d/2), "back":(x,y,z+d/2),
                      "waist":(x,y-h*.25,z), "saddle":(x,y+h/2,z)}.get(key,(x,y-h/2,z))
    if name=="player":
        for side in ("l","r"):
            anchors["hand_"+side]=tuple(a+b for a,b in zip(pivots[bones["arm_"+side]],(0,-.64,0)))
    bind_pivots=pivots if wardrobe else pivots+[anchors[key] for key,_ in attachments]
    for x,y,z in bind_pivots:
        matrices += [1,0,0,0,0,1,0,0,0,0,1,0,-x,-y,-z,1]
    ibv=buf.add(struct.pack("<%df"%len(matrices),*matrices));iba=buf.accessor(ibv,5126,len(bind_pivots),"MAT4")
    nodes=[{"name":"root","children":list(range(1,len(parts)+1))}]
    nodes += [{"name":part,"translation":list(pivots[index])}
              for index,(part,_,_) in enumerate(parts,1)]
    mesh_node=len(nodes);nodes.append({"name":name,"mesh":0,"skin":0})
    animations=[]
    def animation(clip,duration,channels):
        frame_count=len(channels[0][2]); times=[duration*i/(frame_count-1) for i in range(frame_count)]
        tv=buf.add(struct.pack("<%df"%frame_count,*times));ta=buf.accessor(tv,5126,frame_count,"SCALAR",0,[0],[duration])
        samplers=[];outputs=[]
        for node,path,values in channels:
            assert len(values)==frame_count
            view=buf.add(struct.pack("<%df"%sum(len(v) for v in values),*(x for v in values for x in v)))
            output=buf.accessor(view,5126,frame_count,"VEC4" if path=="rotation" else "VEC3")
            samplers.append({"input":ta,"output":output,"interpolation":"LINEAR"});outputs.append({"sampler":len(samplers)-1,"target":{"node":node,"path":path}})
        animations.append({"name":clip,"samplers":samplers,"channels":outputs})
    def qx(angle):
        sine,cosine=_QUAT_HALF[angle]; return (sine,0,0,cosine)
    def qy(angle):
        sine,cosine=_QUAT_HALF[angle]; return (0,sine,0,cosine)
    def qz(angle):
        sine,cosine=_QUAT_HALF[angle]; return (0,0,sine,cosine)
    node={part:index for index,(part,_,_) in enumerate(parts,1)}
    if species:
        motion_clips(species,nodes,node,animation,species!=name)
    else:
        animation("idle",1.6,[(0,"translation",((0,0,0),(0,.025,0),(0,0,0)))])
        walk=[]
        if name in {"cow","pig","sheep","blastling"}:
            for part in ("leg_fl","leg_br"):
                walk.append((node[part],"rotation",(qx(.38),qx(-.38),qx(.38))))
            for part in ("leg_fr","leg_bl"):
                walk.append((node[part],"rotation",(qx(-.38),qx(.38),qx(-.38))))
            walk.append((0,"translation",((0,0,0),(0,.035,0),(0,0,0))))
        elif name in {"zombie","skeleton","player","villager","zombie_villager","iron_golem"}:
            for part,phase in (("leg_l",1),("leg_r",-1),("arm_l",-1),("arm_r",1)):
                walk.append((node[part],"rotation",(qx(.48*phase),qx(-.48*phase),qx(.48*phase))))
        elif name=="chicken":
            walk += [(node["leg_l"],"rotation",(qx(.42),qx(-.42),qx(.42))),
                     (node["leg_r"],"rotation",(qx(-.42),qx(.42),qx(-.42))),
                     (node["wing_l"],"rotation",(qz(-.10),qz(-.28),qz(-.10))),
                     (node["wing_r"],"rotation",(qz(.10),qz(.28),qz(.10))),
                     (0,"translation",((0,0,0),(0,.045,0),(0,0,0)))]
        else:
            for i in range(4):
                phase=1 if i%2==0 else -1
                walk += [(node[f"leg_l{i}"],"rotation",(qy(.30*phase),qy(-.30*phase),qy(.30*phase))),
                         (node[f"leg_r{i}"],"rotation",(qy(-.30*phase),qy(.30*phase),qy(-.30*phase)))]
            walk.append((0,"translation",((0,0,0),(0,.025,0),(0,0,0))))
        animation("walk",1.0,walk)
    if name=="player":
        run=[]
        for part,phase in (("leg_l",1),("leg_r",-1),("arm_l",-1),("arm_r",1)):
            run.append((node[part],"rotation",(qx(.72*phase),qx(-.72*phase),qx(.72*phase))))
        animation("run",.72,run)
        animation("jump",.45,[(node["leg_l"],"rotation",(qx(0),qx(-.55),qx(-.55))),
                               (node["leg_r"],"rotation",(qx(0),qx(.25),qx(.25))),
                               (node["arm_l"],"rotation",(qx(0),qx(-.35),qx(-.35)))])
        animation("fall",.45,[(node["leg_l"],"rotation",(qx(-.55),qx(.15),qx(.15))),
                               (node["leg_r"],"rotation",(qx(.25),qx(-.25),qx(-.25))),
                               (node["arm_l"],"rotation",(qx(-.35),qx(.2),qx(.2)))])
        sneak_pose=[
            (0,"translation",((0,0,0),(0,.02,0),(0,0,0))),
            (node["body"],"translation",((0,.81,.08),(0,.81,.10),(0,.81,.08))),
            (node["head"],"translation",((0,1.05,.08),(0,1.05,.10),(0,1.05,.08))),
            (node["arm_l"],"translation",((-.36,1.17,.08),(-.36,1.17,.10),(-.36,1.17,.08))),
            (node["arm_r"],"translation",((.36,1.17,.08),(.36,1.17,.10),(.36,1.17,.08))),
            (node["body"],"rotation",(qx(.35),qx(.38),qx(.35))),
            (node["leg_l"],"rotation",(qx(-.48),qx(-.42),qx(-.48))),
            (node["leg_r"],"rotation",(qx(-.42),qx(-.48),qx(-.42)))]
        animation("sneak_idle",1.6,sneak_pose)
        sneak_walk=sneak_pose[:-2]+[
            (node["leg_l"],"rotation",(qx(.25),qx(-.55),qx(.25))),
            (node["leg_r"],"rotation",(qx(-.55),qx(.25),qx(-.55))),
            (node["arm_l"],"rotation",(qx(-.25),qx(.25),qx(-.25))),
            (node["arm_r"],"rotation",(qx(.25),qx(-.25),qx(.25)))]
        animation("sneak_walk",1.15,sneak_walk)
        prone=[
            (0,"translation",((0,.60,.48),(0,.62,.52),(0,.60,.48))),
            (0,"rotation",(qx(-_HALF_PI),qx(-_HALF_PI),qx(-_HALF_PI))),
            # Counter the torso tilt and keep the face centered on the swim axis.
            (node["head"],"rotation",(qx(_HALF_PI),)*3),
            (node["head"],"translation",((0,1.55,-.25),)*3),
            (node["leg_l"],"rotation",(qx(.25),qx(-.25),qx(.25))),
            (node["leg_r"],"rotation",(qx(-.25),qx(.25),qx(-.25)))]
        animation("crawl",1.0,prone+[
            (node["arm_l"],"rotation",(qx(-.48),qx(.48),qx(-.48))),
            (node["arm_r"],"rotation",(qx(.48),qx(-.48),qx(.48)))])
        animation("swim",.9,prone+[
            (node["arm_l"],"rotation",(qx(-1.05),qx(.15),qx(-1.05))),
            (node["arm_r"],"rotation",(qx(.15),qx(-1.05),qx(.15)))])
        animation("swing",.32,[(node["arm_r"],"rotation",(qx(0),qx(-1.35),qx(0)))])
    animation("hurt",.35,[(0,"translation",((0,0,0),(0,.12,.10),(0,0,0)))])
    animation("death",1.0,[(0,"rotation",(qz(0),qz(_HALF_PI),qz(_HALF_PI)))])
    if (not species or species==name) and name in {"zombie","zombie_villager","iron_golem"}:
        animation("attack",.55,[(node["arm_l"],"rotation",(qx(-.2),qx(-1.15),qx(.35))),
                                 (node["arm_r"],"rotation",(qx(-.2),qx(-1.15),qx(.35)))])
    elif name=="skeleton":
        animation("attack",.75,[(node["arm_l"],"rotation",(qx(-.25),qx(-1.05),qx(-.15))),
                                 (node["arm_r"],"rotation",(qy(-.20),qy(.55),qy(0)))])
    elif name=="spider" and (not species or species==name):
        animation("attack",.50,[(0,"translation",((0,0,0),(0,.12,-.28),(0,0,0))),
                                 (node["leg_l0"],"rotation",(qy(0),qy(.55),qy(0))),
                                 (node["leg_r0"],"rotation",(qy(0),qy(-.55),qy(0)))])
    elif name=="blastling":
        animation("attack",1.20,[(0,"scale",((1,1,1),(1.18,1.18,1.18),(1,1,1))),
                                  (0,"translation",((0,0,0),(0,.08,0),(0,0,0)))])
    joints=list(range(len(parts)+1))
    socket_nodes={}
    for key,parent in sockets.items():
        socket_nodes[key]=len(nodes)
        nodes[bones[parent]].setdefault("children",[]).append(len(nodes))
        offset=[a-b for a,b in zip(anchors[key],pivots[bones[parent]])]
        nodes.append({"name":"socket:"+key,"translation":offset})
    if name=="player":
        # Map the held-item unit frame (+Y toward the wrist) to the authored arm.
        for side in ("l","r"):
            parent=bones["arm_"+side]
            _,_,dims=parts[parent-1]
            nodes[parent]["children"].append(len(nodes))
            nodes.append({"name":"socket:view_arm_"+side, "translation":[0,-dims[1]/2,0],
                          "rotation":[1,0,0,0], "scale":list(dims)})
    for key,rule in attachments:
        nodes[socket_nodes[key]].setdefault("children",[]).append(len(nodes))
        attachment={"name":"wear:"+rule}
        if wardrobe:
            local=[(0,parent,tuple(a-b for a,b in zip(c,anchors[key])),d,uv)
                   for joint,parent,c,d,uv in geometry if joint==attachments[key,rule]]
            attachment["mesh"]=len(meshes)
            meshes.append({"name":key+"_"+rule,"primitives":[primitive(local,True)]})
        else:
            joints.append(len(nodes))
        nodes.append(attachment)
    del color
    skin=texture_generator.generate_entity_skin(name,texture_generator.DEFAULT_SEED)
    image_view=buf.add(texture_generator.png_bytes(64,64,skin,0))
    doc={"asset":{"version":"2.0","generator":f"MinecraftC entity generator v{MOB_VERSION if species else VERSION} seed {SEED}"},"scene":0,"scenes":[{"nodes":[0,mesh_node]}],"nodes":nodes,
         "skins":[{"name":name+"_skin","joints":joints,"skeleton":0,"inverseBindMatrices":iba}],
         "meshes":meshes,
         "materials":[{"name":name+"_pixels","doubleSided":True,"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0,"roughnessFactor":1}}],
         "textures":[{"sampler":0,"source":0}],"samplers":[{"magFilter":9728,"minFilter":9728,"wrapS":33071,"wrapT":33071}],"images":[{"mimeType":"image/png","bufferView":image_view}],
         "animations":animations,"accessors":buf.accessors,"bufferViews":buf.views,"buffers":[{"byteLength":len(buf.data)}]}
    if species: entity_appearance.atlas(species,skin,swatches,doc,buf)
    encoded=json.dumps(doc,sort_keys=True,separators=(",",":")).encode();encoded+=b" "*((-len(encoded))%4);binary=bytes(buf.data)+b"\0"*((-len(buf.data))%4);total=28+len(encoded)+len(binary)
    return struct.pack("<4sII",b"glTF",2,total)+struct.pack("<II",len(encoded),0x4E4F534A)+encoded+struct.pack("<II",len(binary),0x004E4942)+binary

def write_action_graph(path,name,species=None):
    action_nodes={
        "zombie":{"body":1,"head":1,"arm_l":1,"arm_r":1},
        "zombie_villager":{"body":1,"head":1,"arm_l":1,"arm_r":1},
        "iron_golem":{"arm_l":1,"arm_r":1},
        "skeleton":{"body":1,"head":1,"arm_l":1,"arm_r":1},
        "player":{"arm_r":1},
    }
    layers=[{"name":"base","order":0,"blend":"override"},
            {"name":"action","order":100,"blend":"override"},
            {"name":"reaction","order":200,"blend":"additive"},
            {"name":"death","order":300,"blend":"override"}]
    if name in action_nodes:
        layers[1]["mask"]={"nodes":action_nodes[name],"include_descendants":True}
    actions={
        "idle":{"clip":"idle","layer":"base","loop":True,"fade_in":.15,"fade_out":.15},
        "walk":{"clip":"walk","layer":"base","loop":True,"fade_in":.15,"fade_out":.15},
        "hurt":{"clip":"hurt","layer":"reaction","loop":False,"priority":200,"fade_in":.04,"fade_out":.10},
        "death":{"clip":"death","layer":"death","loop":False,"priority":300,"fade_in":.08,"fade_out":0},
    }
    if name=="player":
        actions.update({
            "run":{"clip":"run","layer":"base","loop":True,"fade_in":.10,"fade_out":.10},
            "jump":{"clip":"jump","layer":"base","loop":True,"fade_in":.08,"fade_out":.10},
            "fall":{"clip":"fall","layer":"base","loop":True,"fade_in":.08,"fade_out":.10},
            "sneak_idle":{"clip":"sneak_idle","layer":"base","loop":True,"fade_in":.12,"fade_out":.12},
            "sneak_walk":{"clip":"sneak_walk","layer":"base","loop":True,"fade_in":.12,"fade_out":.12},
            "swim":{"clip":"swim","layer":"base","loop":True,"fade_in":.10,"fade_out":.10},
            "crawl":{"clip":"crawl","layer":"base","loop":True,"fade_in":.10,"fade_out":.10},
            "swing":{"clip":"swing","layer":"action","loop":False,"priority":100,"fade_in":.03,"fade_out":.06},
        })
    attack={
        "zombie":(.55,.30,"melee"),"zombie_villager":(.55,.30,"melee"),
        "iron_golem":(.55,.30,"melee"),"spider":(.50,.30,"melee"),
        "skeleton":(.75,.45,"shoot"),"blastling":(1.20,1.00,"explode")}
    if name in attack:
        duration,event_time,event=attack[name]
        actions["attack"]={"clip":"attack","layer":"action","loop":False,
                           "duration":duration,"priority":100,"fade_in":.08,
                           "fade_out":.12,"events":[{"name":event,"time":event_time}]}
    if species:
        clips=["idle_variant","sleep"]
        if species in ("blaze","ghast"):
            clips += ["hover","fly"]
        else:
            clips += ["jump","airborne","land"]
        if species in ("slime","magma_cube"):
            clips.append("crouch")
        for clip in clips:
            actions[clip]={"clip":clip,"layer":"base","loop":clip not in ("land","crouch"),
                           "fade_in":.035 if clip in ("jump","land","crouch") else .12,"fade_out":.05}
        if species!=name:
            layers[1].pop("mask",None)
            layers[1]["blend"]="additive"
    graph={"version":1,"bindings":{key:key for key in actions},
           "layers":layers,"actions":actions}
    # Generated assets must retain identical UTF-8/LF bytes on every platform.
    path.write_bytes((json.dumps(graph,sort_keys=True,indent=2)+"\n").encode("utf-8"))

def main():
    parser=argparse.ArgumentParser();parser.add_argument("--output",type=pathlib.Path,required=True);parser.add_argument("--fixtures",type=pathlib.Path);parser.add_argument("--player-output",type=pathlib.Path)
    args=parser.parse_args();args.output.mkdir(parents=True,exist_ok=True)
    for name,(size,color) in MODELS.items():
        (args.output/(name+".glb")).write_bytes(build_v2(name,size,color,name))
        write_action_graph(args.output/(name+".anim.json"),name,name)
    if args.player_output:
        args.player_output.mkdir(parents=True,exist_ok=True)
        (args.player_output/"player.glb").write_bytes(build_v2("player",(.62,1.8,.42),(61,93,126,255)))
        write_action_graph(args.player_output/"player.anim.json","player")

if __name__=="__main__":main()
