#!/usr/bin/env python3
import json, pathlib, struct, subprocess, sys, tempfile, zlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
MODEL_DIR = ROOT / "assets/models/entities"
PLAYER_DIR = ROOT / "assets/models/player"
NAMES = {"cow", "pig", "sheep", "chicken", "zombie", "skeleton", "spider",
         "blastling", "villager", "zombie_villager", "iron_golem"}
CUBIC_HEADS = {"player", "zombie", "skeleton", "villager", "zombie_villager",
               "iron_golem", "piglin", "piglin_brute", "zombified_piglin",
               "wither_skeleton", "enderman", "blaze"}

def document(path):
    data = path.read_bytes()
    assert data[:4] == b"glTF" and struct.unpack_from("<I", data, 4)[0] == 2
    json_length, chunk_type = struct.unpack_from("<II", data, 12)
    assert chunk_type == 0x4E4F534A
    doc = json.loads(data[20:20 + json_length].decode("utf-8"))
    binary_offset = 20 + json_length + 8
    return doc, data[binary_offset:]

def float_accessor(doc, binary, index):
    accessor = doc["accessors"][index]
    view = doc["bufferViews"][accessor["bufferView"]]
    width = {"SCALAR":1,"VEC2":2,"VEC3":3,"VEC4":4,"MAT4":16}[accessor["type"]]
    offset = view.get("byteOffset",0) + accessor.get("byteOffset",0)
    return struct.unpack_from("<%df" % (accessor["count"]*width), binary, offset)

def vec2_accessor(doc,binary,index):
    accessor=doc["accessors"][index];view=doc["bufferViews"][accessor["bufferView"]]
    offset=view.get("byteOffset",0)+accessor.get("byteOffset",0)
    stride=view.get("byteStride",8)
    return tuple(struct.unpack_from("<2f",binary,offset+i*stride)
                 for i in range(accessor["count"]))

def vec3_accessor(doc,binary,index):
    accessor=doc["accessors"][index];view=doc["bufferViews"][accessor["bufferView"]]
    offset=view.get("byteOffset",0)+accessor.get("byteOffset",0)
    stride=view.get("byteStride",12)
    return tuple(struct.unpack_from("<3f",binary,offset+i*stride)
                 for i in range(accessor["count"]))

def index_accessor(doc,binary,index):
    accessor=doc["accessors"][index];view=doc["bufferViews"][accessor["bufferView"]]
    offset=view.get("byteOffset",0)+accessor.get("byteOffset",0)
    fmt={5121:"B",5123:"H",5125:"I"}[accessor["componentType"]]
    return struct.unpack_from("<%d%s"%(accessor["count"],fmt),binary,offset)

def u16vec4_accessor(doc,binary,index):
    accessor=doc["accessors"][index];view=doc["bufferViews"][accessor["bufferView"]]
    offset=view.get("byteOffset",0)+accessor.get("byteOffset",0)
    stride=view.get("byteStride",8)
    return tuple(struct.unpack_from("<4H",binary,offset+i*stride)
                 for i in range(accessor["count"]))

def png_dimensions(data):
    assert data.startswith(b"\x89PNG\r\n\x1a\n")
    return struct.unpack_from(">II",data,16)

def verify_appearance(doc,binary,species):
    material=doc["materials"][0]
    assert material["name"]=="mc_v7_"+species
    assert material["emissiveFactor"]==[1,1,1]
    for index in (material["pbrMetallicRoughness"]["baseColorTexture"]["index"],
                  material["emissiveTexture"]["index"]):
        view=doc["bufferViews"][doc["images"][doc["textures"][index]["source"]]["bufferView"]]
        start=view.get("byteOffset",0)
        data=binary[start:start+view["byteLength"]]
        assert png_dimensions(data)==(192,64)
        # The deterministic writer emits one unfiltered RGBA IDAT.
        assert data[37:41]==b"IDAT"
        rows=zlib.decompress(data[41:41+int.from_bytes(data[33:37],"big")])
        assert len(rows)==769*64
        lanes=[b"".join(rows[i+1+x:i+257+x] for i in range(0,len(rows),769))
               for x in (0,256,512)]
        if index==material["pbrMetallicRoughness"]["baseColorTexture"]["index"]:
            assert len(set(lanes))==3, species
        else:
            for lane in lanes:
                assert any(lane[3::4]), species
                lit=any(lane[0::4]) or any(lane[1::4]) or any(lane[2::4])
                assert lit==(species in {"blaze","magma_cube","enderman","ghast","spider"}),species
    nodes=doc["nodes"]
    parents={child:i for i,n in enumerate(nodes) for child in n.get("children",[])}
    rules=set()
    for i,n in enumerate(nodes):
        if n["name"].startswith("wear:"):
            assert nodes[parents[i]]["name"].startswith("socket:")
            if "mesh" in n:
                assert doc["meshes"][n["mesh"]]["primitives"]
            else:
                assert i in doc["skins"][0]["joints"]
            rules.add(n["name"])
    if species in ("villager","zombie_villager"):
        assert {"wear:job:"+str(job) for job in range(1,14)}<=rules
        assert {"wear:level:"+str(level) for level in range(1,6)}<=rules
    if species=="strider":
        assert "wear:saddle:1" in rules

def verify_joint_pivots(doc,binary,name):
    attributes=doc["meshes"][0]["primitives"][0]["attributes"]
    positions=vec3_accessor(doc,binary,attributes["POSITION"])
    vertex_joints=u16vec4_accessor(doc,binary,attributes["JOINTS_0"])
    skin=doc["skins"][0];nodes=doc["nodes"]
    inverse_bind=float_accessor(doc,binary,skin["inverseBindMatrices"])
    for joint_index,node_index in enumerate(skin["joints"]):
        part=nodes[node_index]["name"]
        pivot=nodes[node_index].get("translation",[0,0,0])
        parents={child:i for i,node in enumerate(nodes) for child in node.get("children",[])}
        current=node_index
        while current in parents:
            current=parents[current]
            pivot=[a+b for a,b in zip(pivot,nodes[current].get("translation",[0,0,0]))]
        inverse_translation=inverse_bind[joint_index*16+12:joint_index*16+15]
        assert all(abs(inverse_translation[axis]+pivot[axis])<1e-6 for axis in range(3)), \
            f"{name} {part} inverse bind matrix does not preserve its joint pivot"
        if not (part=="head" or part.startswith("arm_") or
                part.startswith("leg_") or part.startswith("wing_")):
            continue
        part_positions=[position for position,joints in zip(positions,vertex_joints)
                        if joints[0]==joint_index]
        # The original cuboid defines the joint, its additional trim can overhang.
        part_positions=part_positions[:24]
        assert len(part_positions)==24, f"{name} {part} has an incomplete base cuboid"
        if name=="blaze" and part.startswith("leg_"):
            for axis,values in enumerate(zip(*part_positions)):
                assert abs(pivot[axis]-(min(values)+max(values))/2)<1e-6, f"{part} rod pivot off center"
        elif (name=="spider" and part.startswith("leg_")) or part.startswith("wing_"):
            proximal=max(p[0] for p in part_positions) if "_l" in part else \
                     min(p[0] for p in part_positions)
            assert abs(pivot[0]-proximal)<1e-6, \
                f"{name} {part} does not pivot at its inner attachment"
        elif part=="head" and name in {"cow","pig","sheep","chicken","spider"}:
            assert abs(pivot[2]-max(p[2] for p in part_positions))<1e-6, \
                f"{name} head does not pivot at its neck attachment"
        elif part=="head":
            assert abs(pivot[1]-min(p[1] for p in part_positions))<1e-6, \
                f"{name} head does not pivot at its neck attachment"
            if name in CUBIC_HEADS:
                sides = [max(axis)-min(axis) for axis in zip(*part_positions)]
                assert min(sides)>0 and max(sides)-min(sides)<1e-6, f"{name} head dimensions {sides}"
                sockets = {nodes[i]["name"]:nodes[i] for i in nodes[node_index]["children"]}
                crown = sockets["socket:head"]["translation"]
                face = sockets["socket:face"]["translation"]
                assert abs(crown[1]-sides[1])<1e-6, f"{name} incorrect crown height"
                assert abs(face[1]-sides[1]/2)<1e-6 and abs(face[2]+sides[2]/2)<1e-6, \
                    f"{name} face socket off center"
                if name in {"villager","zombie_villager"}:
                    brim = next(mesh for mesh in doc["meshes"] if mesh["name"]=="head_job:1")
                    coords = vec3_accessor(doc,binary,brim["primitives"][0]["attributes"]["POSITION"])
                    assert 0<=min(p[1] for p in coords)<.002, f"{name} farmer hat off crown"
        else:
            assert abs(pivot[1]-max(p[1] for p in part_positions))<1e-6, \
                f"{name} {part} does not pivot at its upper joint"

def main():
    files = list(MODEL_DIR.glob("*.glb"))
    native={"ghast","blaze","wither_skeleton","magma_cube","piglin","piglin_brute","zombified_piglin","hoglin","zoglin","strider","enderman","ghast_fireball","blaze_fireball","thrown_potion","ender_pearl","slime"}
    assert NAMES|native <= {path.stem for path in files}, "required native entity GLB missing"
    graphs = list(MODEL_DIR.glob("*.anim.json"))
    assert {path.name[:-len(".anim.json")] for path in graphs} == {path.stem for path in files}, \
        "each entity model needs a matching action graph"
    native_files=[p for p in files if p.stem in native]
    files=[p for p in files if p.stem in NAMES]
    mobs = files + [p for p in native_files if p.stem not in
                    {"ghast_fireball","blaze_fireball","thrown_potion","ender_pearl"}]
    assert len(mobs)==23
    for path in mobs:
        doc,binary=document(path)
        verify_appearance(doc,binary,path.stem)
        assert "generator v7 " in doc["asset"]["generator"]
        clips={a["name"]:a for a in doc["animations"]}
        graph=json.loads(path.with_suffix(".anim.json").read_text())
        required={"idle","walk","idle_variant","sleep","hurt","death"}
        required.update({"hover","fly"} if path.stem in {"ghast","blaze"} else {"jump","airborne","land"})
        if path.stem in {"slime","magma_cube"}:
            required.add("crouch")
        assert required <= clips.keys() and required <= graph["bindings"].keys(), path.name
        assert all(a["clip"] in clips for a in graph["actions"].values())
        nodes=doc["nodes"]
        if path.stem=="blaze":
            pivots = {n["name"]: n["translation"] for n in nodes if n["name"].startswith("leg_")}
            for side in ("l", "r"):
                for i in range(4):
                    x, _, z = pivots[f"leg_{side}{i}"]
                    nx, _, nz = pivots[f"leg_{side}{(i+1)%4}"]
                    assert (nx, nz) == (-z, x), "blaze rod pivots must be exact quarter turns"
                    assert abs(x*x + z*z - .38**2) < 1e-9, "blaze rod orbit radius changed"
        head=next(n for n in nodes if n["name"]=="head")
        for index,n in enumerate(nodes):
            if n["name"].startswith(("tusk_","ear_","snout")):
                assert index in head["children"]
    for path in native_files:
        doc,binary=document(path)
        if path.stem in CUBIC_HEADS:
            verify_joint_pivots(doc,binary,path.stem)
        assert {a["name"] for a in doc["animations"]}>={"idle","walk","hurt","death","attack"}
        assert doc["skins"] and max(len(s["joints"]) for s in doc["skins"])<=256
        primitives=doc["meshes"][0]["primitives"]
        assert sum(doc["accessors"][p["attributes"]["POSITION"]]["count"] for p in primitives)<=4096
        if path.stem=="slime":
            assert len(primitives)==2,"slime needs gel shell and opaque core"
            assert {doc["materials"][p["material"]].get("alphaMode","OPAQUE") for p in primitives}=={"BLEND","OPAQUE"}
        assert doc["materials"][0].get("doubleSided") is True
        image_view=doc["bufferViews"][doc["images"][0]["bufferView"]]
        image=binary[image_view.get("byteOffset",0):image_view.get("byteOffset",0)+image_view["byteLength"]]
        assert png_dimensions(image)==(64,64)
        assert len(image)<20*1024,"native embedded skin exceeds budget"
        graph=json.loads((MODEL_DIR/(path.stem+".anim.json")).read_text())
        attack=graph["actions"]["attack"]
        events=attack["events"]
        assert any(event["name"]=="melee" for event in events), "native attack lacks its presentation event"
        assert all(0<=event["time"]<=attack["duration"] for event in events), "event outside attack duration"
        assert [event["time"] for event in events]==sorted(event["time"] for event in events)
        for primitive in primitives:
            assert {"POSITION","NORMAL","TEXCOORD_0","JOINTS_0","WEIGHTS_0"}<=set(primitive["attributes"])
            positions=vec3_accessor(doc,binary,primitive["attributes"]["POSITION"])
            normals=vec3_accessor(doc,binary,primitive["attributes"]["NORMAL"])
            indices=index_accessor(doc,binary,primitive["indices"])
            for offset in range(0,len(indices),3):
                ia,ib,ic=indices[offset:offset+3];a,b,c=positions[ia],positions[ib],positions[ic]
                ab=tuple(b[i]-a[i] for i in range(3));ac=tuple(c[i]-a[i] for i in range(3))
                cross=(ab[1]*ac[2]-ab[2]*ac[1],ab[2]*ac[0]-ab[0]*ac[2],ab[0]*ac[1]-ab[1]*ac[0])
                assert sum(cross[i]*normals[ia][i] for i in range(3))>0,f"{path.name} inward winding"
    for path in files:
        doc, binary = document(path)
        assert {a["name"] for a in doc["animations"]} >= {"idle", "walk", "hurt", "death"}
        animations = {a["name"]:a for a in doc["animations"]}
        walk = animations["walk"]
        assert len(walk["channels"]) >= 2, f"{path.name} walk has no articulated gait"
        for sampler in walk["samplers"]:
            times = float_accessor(doc,binary,sampler["input"])
            values = float_accessor(doc,binary,sampler["output"])
            width = len(values)//len(times)
            assert len(times) >= 3 and values[:width] == values[-width:], \
                f"{path.name} walk does not close its loop"
        assert doc["skins"] and max(len(s["joints"]) for s in doc["skins"]) <= 256
        attributes = doc["meshes"][0]["primitives"][0]["attributes"]
        assert {"POSITION","NORMAL","TEXCOORD_0","JOINTS_0","WEIGHTS_0"} <= set(attributes)
        assert doc["materials"][0].get("doubleSided") is True, \
            f"{path.name} must remain double-sided in both render backends"
        assert doc["images"][0].get("mimeType") == "image/png" and "bufferView" in doc["images"][0]
        image_view=doc["bufferViews"][doc["images"][0]["bufferView"]]
        image=binary[image_view.get("byteOffset",0):image_view.get("byteOffset",0)+image_view["byteLength"]]
        assert png_dimensions(image)==(64,64), f"{path.name} does not embed a 64x64 entity skin"
        skin_path=ROOT/"assets"/"textures"/"generated"/"entity_skins"/(path.stem+".png")
        assert image==skin_path.read_bytes(), f"{path.name} embedded skin differs from texture generator output"
        sampler = doc["samplers"][0]
        assert sampler["magFilter"] == 9728 and sampler["minFilter"] == 9728
        assert doc["accessors"][attributes["POSITION"]]["min"][1] == 0.0
        positions=vec3_accessor(doc,binary,attributes["POSITION"])
        normals=vec3_accessor(doc,binary,attributes["NORMAL"])
        mesh_indices=index_accessor(doc,binary,doc["meshes"][0]["primitives"][0]["indices"])
        for offset in range(0,len(mesh_indices),3):
            ia,ib,ic=mesh_indices[offset:offset+3]
            a,b,c=positions[ia],positions[ib],positions[ic]
            ab=tuple(b[i]-a[i] for i in range(3));ac=tuple(c[i]-a[i] for i in range(3))
            winding=(ab[1]*ac[2]-ab[2]*ac[1],ab[2]*ac[0]-ab[0]*ac[2],ab[0]*ac[1]-ab[1]*ac[0])
            assert sum(winding[i]*normals[ia][i] for i in range(3))>0, \
                f"{path.name} triangle winding faces inward and will be culled"
        all_uvs=vec2_accessor(doc,binary,attributes["TEXCOORD_0"])
        uv_pairs=set(all_uvs)
        assert len(uv_pairs)>16, f"{path.name} does not use face-specific atlas regions"
        assert min(v for pair in uv_pairs for v in pair)>0 and \
               max(v for pair in uv_pairs for v in pair)<1, \
               f"{path.name} UVs lack atlas inset"
        # Parts are emitted body then head; each cuboid contributes 24 vertices.
        def expected_tile(index):
            tx,ty=index%4,index//4
            u0,u1=(tx*16+.5)/64,(tx*16+15.5)/64
            v0,v1=(ty*16+.5)/64,(ty*16+15.5)/64
            return ((u0,v1),(u1,v1),(u1,v0),(u0,v0))
        assert all(abs(a-b)<1e-6 for pair,want in zip(all_uvs[:4],expected_tile(6))
                   for a,b in zip(pair,want)), f"{path.name} body front UV is incorrect"
        assert all(abs(a-b)<1e-6 for pair,want in zip(all_uvs[24:28],expected_tile(0))
                   for a,b in zip(pair,want)), f"{path.name} head front UV is incorrect or vertically flipped"
        verify_joint_pivots(doc,binary,path.stem)
        graph = json.loads((MODEL_DIR/(path.stem+".anim.json")).read_text())
        assert graph["version"] == 1 and {"idle","walk","hurt","death"} <= set(graph["actions"])
        if path.stem in {"zombie","skeleton","spider","blastling","zombie_villager", "iron_golem"}:
            assert "attack" in animations and graph["actions"]["attack"]["events"]
    player_path = PLAYER_DIR / "player.glb"
    player_doc, player_binary = document(player_path)
    view=player_doc["bufferViews"][player_doc["images"][0]["bufferView"]]
    embedded=player_binary[view.get("byteOffset",0):view.get("byteOffset",0)+view["byteLength"]]
    assert embedded==(ROOT/"assets/textures/generated/entity_skins/player.png").read_bytes(), \
        "player embedded skin differs from the generated skin"
    player_clips = {animation["name"] for animation in player_doc["animations"]}
    assert {"idle","walk","run","jump","fall","sneak_idle","sneak_walk",
            "swim","crawl","swing","hurt","death"} <= player_clips
    player_nodes = {node["name"] for node in player_doc["nodes"]}
    assert {"head","arm_r","arm_l","leg_r","leg_l"} <= player_nodes
    assert {"socket:"+key for key in ("head","face","chest","back","waist")} <= player_nodes
    for side in ("l","r"):
        arm = next(n for n in player_doc["nodes"] if n["name"]=="arm_"+side)
        anchors = {player_doc["nodes"][i]["name"]:player_doc["nodes"][i] for i in arm["children"]}
        assert anchors["socket:hand_"+side]["translation"] == [0,-.64,0]
        assert anchors["socket:view_arm_"+side]["scale"] == [.22,.72,.22]
    player_graph = json.loads((PLAYER_DIR / "player.anim.json").read_text())
    assert {"run","jump","fall","sneak_idle","sneak_walk","swim","crawl",
            "swing"} <= set(player_graph["actions"])
    assert player_doc["skins"] and len(player_doc["skins"][0]["joints"]) <= 256
    verify_joint_pivots(player_doc,player_binary,"player")
    with tempfile.TemporaryDirectory() as directory:
        generated = pathlib.Path(directory)
        generated_player = generated / "player"
        subprocess.run([sys.executable, str(ROOT / "tools/generate_entity_models.py"),
                        "--output", str(generated),
                        "--player-output", str(generated_player)], check=True)
        for path in files:
            assert path.read_bytes() == (generated / path.name).read_bytes(), \
                f"{path.name} was not reproduced byte-for-byte"
            graph_name = path.stem+".anim.json"
            assert (MODEL_DIR/graph_name).read_bytes() == (generated/graph_name).read_bytes(), \
                f"{graph_name} was not reproduced byte-for-byte"
        assert player_path.read_bytes() == (generated_player / "player.glb").read_bytes()
        assert (PLAYER_DIR / "player.anim.json").read_bytes() == \
               (generated_player / "player.anim.json").read_bytes()
    with tempfile.TemporaryDirectory() as directory:
        generated=pathlib.Path(directory)
        subprocess.run([sys.executable,str(ROOT/"tools/generate_nether_models.py"),"--output",str(generated)],check=True)
        for path in native_files:
            assert path.read_bytes()==(generated/path.name).read_bytes(),f"{path.name} not deterministic"
            graph=path.stem+".anim.json"
            assert (MODEL_DIR/graph).read_bytes()==(generated/graph).read_bytes(),f"{graph} not deterministic"
    print("original and native entity model asset contract passed")

if __name__ == "__main__":
    try: main()
    except (AssertionError, OSError, KeyError, ValueError) as error:
        print(f"FAILED: {error}", file=sys.stderr); raise SystemExit(1)
