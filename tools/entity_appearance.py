"""Original v7 cuboid details. Positions use bind space, lengths are in metres."""
import texture_generator as textures


def details(species, parts):
    boxes = []
    sockets = {}
    bones = {part: (c, d) for part, c, d in parts}
    for key, bone in (("head", "head"), ("face", "head"), ("chest", "body"),
                      ("back", "body"), ("waist", "body"), ("hand_l", "arm_l"),
                      ("hand_r", "arm_r"), ("saddle", "body")):
        if bone in bones and (key != "saddle" or species == "strider"):
            sockets[key] = bone

    def box(parent, center, size, color, rule=None):
        assert parent in (sockets if rule else bones)
        boxes.append((parent, center, size, color, rule))

    dark, bone, hide, gold = "39262a", "ecd9ae", "815035", "f5b944"
    s = species
    if s in ("cow", "pig", "sheep", "hoglin", "zoglin"):
        large = s in ("hoglin", "zoglin")
        skin = {"pig": "ec9589", "sheep": "eadfd0", "cow": "704436",
                "hoglin": "995641", "zoglin": "90796b"}[s]
        (_, y, z), (w, h, d) = bones["head"]
        for sign in (-1, 1):
            box("head", (sign*w*.56, y+h*.25, z), (.15, .115, .11), skin)
            if s == "cow":
                box("head", (sign*.235, 1.24, z), (.09, .16, .095), bone)
        if s != "sheep":
            box("head", (0, y-.12, z-d/2-.043), (.34, .175, .11), "cb8c7c")
            for sign in (-1, 1):
                box("head", (sign*.09, y-.115, z-d/2-.101), (.055, .06, .015), dark)
        else:
            box("body", (0,.84,.1), (.99,.62,1.115), "wool")
            box("head", (0,1.16,-.585), (.69,.16,.47), "wool")
        for leg, ((x,y,z), (w,h,d)) in bones.items():
            if leg.startswith("leg_"):
                box(leg, (x,.062,z), (w+.02,.124,d+.02), dark)
        if large:
            for j in range(5 if s=="hoglin" else 3):
                box("body", (0,1.22,-.28+j*.21), (.14,.24-j*.021,.18), dark)
            if s=="zoglin":
                for j in range(3):
                    box("body", (.608,.88,-.23+j*.17), (.04,.39,.09), bone)
        else:
            box("body", (0,.83,.667), (.078,.16 if s=="pig" else .41,.1), skin)
            if s=="pig":
                box("body", (.049,.89,.73), (.16,.055,.06), skin)
            if s=="cow":
                box("chest", (0,.667,-.46), (.125,.14,.12), gold, "variant:2")
    elif s=="chicken":
        box("head", (0,.888,-.18), (.08,.11,.26), "d53432")
        box("head", (0,.644,-.404), (.19,.09,.122), gold)
        box("head", (0,.554,-.355), (.092,.118,.086), "c92e27")
        box("body", (0,.539,.281), (.24,.19,.154), "ebe4cd")
        for side, sign in (("l",-1),("r",1)):
            box("wing_"+side, (.288*sign,.348,.18), (.085,.194,.12), "dad8cf")
    elif s in ("villager","zombie_villager"):
        infected = s=="zombie_villager"
        skin = "59835a" if infected else "ac7053"
        box("head", (0,1.483,-.305), (.108,.181,.127), skin)
        box("head", (0,1.655,-.256), (.36,.038,.02), dark)
        for sign in (-1,1):
            box("head", (sign*.263,1.54,.026), (.05,.116,.084), skin)
        box("body", (0,.768,0), (.554,.265,.375), "594339" if infected else "765340")
        center, size = bones["head"]
        outfit(box, infected, center[1] + size[1]/2)
    elif s in ("skeleton","wither_skeleton"):
        t = 1.3 if s=="wither_skeleton" else 1
        k = .7 if t>1 else 1
        c = "473f43" if t>1 else "ded8bd"
        for j in range(4):
            box("body", (0,(1.27-j*.116)*t,0), (.54*k,.062*t,.368*k), c)
        box("body", (0,.72*t,0), (.55*k,.128*t,.372*k), c)
        for sign in (-1,1):
            box("head", (.113*sign,bones["head"][0][1]+.04,-.254), (.106,.083,.02), "18171d")
            box("arm_l" if sign<0 else "arm_r", (sign*.36*k,1.02*t,0), (.167*k,.12,.16*k), c)
    elif s in ("zombie","iron_golem","enderman"):
        for side, sign in (("l",-1),("r",1)):
            arm="arm_"+side
            if s=="iron_golem":
                box(arm, (.62*sign,1.99,0), (.39,.39,.476), "bdb59c")
                box(arm, (.62*sign,.705,0), (.363,.31,.411), "827c70")
            elif s=="zombie":
                box(arm, (.36*sign,.715,0), (.236,.151,.234), "557c47")
                box("leg_"+side, (.15*sign,.061,-.03), (.237,.122,.29), "3f3649")
            else:
                for j in range(3):
                    box(arm, (.31*sign,.553,(j-1)*.043), (.082,.144-j*.021,.031), "221b2b")
        if s=="iron_golem":
            for j in range(5):
                box("body", (.25-.042*j,2-j*.153,-.308), (.087,.157,.026), "567334")
            box("head", (0,2.238,-.474), (.125,.257,.139), "aaa28d")
        elif s=="zombie":
            box("body", (-.129,.71,-.002), (.197,.143,.351), "336566")
            box("head", (0,1.664,-.253), (.38,.033,.012), "375931")
    elif s=="spider":
        box("body", (0,.367,.416), (.74,.408,.421), "412c32")
        for leg, ((x,y,z), _) in bones.items():
            if leg.startswith("leg_"):
                box(leg, (x*.81,.145,z), (.134,.215,.104), "34252c")
        for sign in (-1,1):
            box("head", (sign*.106,.172,-.579), (.081,.167,.093), bone)
    elif s=="blastling":
        box("head", (0,1.189,-.283), (.269,.131,.042), "283c31")
        for leg, ((x,y,z), _) in bones.items():
            if leg.startswith("leg_"):
                box(leg, (x,.067,z), (.204,.134,.205), "405a39")
    else:
        nether(box, bones, s)
    return boxes, sockets


def atlas(species, skin, swatches, doc, buf):
    # Atlas lanes retain the canonical face layout. The last two unused tiles
    # contain accessory colors. Emission alpha is an independent dye mask.
    colors, masks = [], []
    for y in range(64):
        for variant in range(3):
            for x in range(64):
                slot = x//16 + 4*(y//16)
                u,v = x%16, y%16
                r,g,b,a = skin[64*y+x]
                glow = (0,0,0)
                dye = 0
                eyes = slot==0 and v in (5,6) and u in (3,4,10,11)
                if slot>=14:
                    index = (y-48)*32+x-32
                    key = swatches[index] if index<len(swatches) else "ffffff"
                    if key=="wool":
                        key=("ece5d9","99836f","565158")[variant]
                    if species=="magma_cube":
                        if key=="45171c":
                            key=("45171c","231e36","67251b")[variant]
                        if key=="+f77712":
                            key=("+f77712","+ff4321","+ffae23")[variant]
                    r,g,b = bytes.fromhex(key[-6:])
                    if key.startswith("+"):
                        glow = (r,g,b)
                    if key.startswith("*"):
                        dye = 255
                elif eyes and species in ("enderman","spider","blaze","magma_cube"):
                    glow = ((215,61,255),(161,83,242),(248,72,181))[variant] if species=="enderman" else (
                        (245,43,24) if species=="spider" else (255,136,22))
                    r,g,b = glow
                elif species=="magma_cube" and v%5==0:
                    glow = (255,95,13)
                elif not eyes:
                    # Broad patterned patches remain legible at a distance.
                    patch = ((u//4)*7+(v//4)*5+slot*3+variant*11)%13
                    gain = (1,.89,1.07)[variant]
                    if slot>=6 and patch < (1,4,3)[variant]:
                        gain *= (.78,.59,1.24)[variant]
                    if species in ("iron_golem","zombie_villager","zombie","zoglin","zombified_piglin") and slot>=6 and u==((v//3+slot)*3)%13:
                        gain *= .58
                    if species=="cow" and 6<=slot<12 and patch<4:
                        r,g,b = (231,218,195)
                    if species=="sheep" and slot>=6:
                        r,g,b = ((224,220,206),(142,130,112),(87,80,79))[variant]
                    if species in ("villager","zombie_villager") and slot>=6:
                        r,g,b = (97,70,58) if species=="villager" else (79,72,60)
                        if slot==12 and v>12:
                            r,g,b = (173,114,78) if species=="villager" else (82,132,76)
                    if species in ("piglin","piglin_brute","zombified_piglin") and 6<=slot<12:
                        r,g,b = (106,57,39) if species=="piglin" else (67,44,38)
                        if u in (4,5) and species!="zombified_piglin":
                            r,g,b = (189,133,51)
                    if species=="enderman" and slot==0 and v in (5,6) and u in (2,5,9,12):
                        glow=((212,89,253),(166,83,245),(244,93,191))[variant]
                    if slot in (7,12,13) and patch<5:
                        dye = 188
                    tint = ((1,1,1),(.79,1.02,1.18),(1.14,.85,.70))[variant]
                    r,g,b = (min(255,int(c*gain*t)) for c,t in zip((r,g,b),tint))
                colors.append((r,g,b,a))
                masks.append((*glow,dye))
    # Keep the canonical source image for verification without uploading it.
    doc["textures"].clear()
    for pixels in (colors,masks):
        view = buf.add(textures.png_bytes(192,64,pixels,0))
        doc["images"].append({"mimeType":"image/png","bufferView":view})
        doc["textures"].append({"sampler":0,"source":len(doc["images"])-1})
    material = doc["materials"][0]
    material["name"] = "mc_v7_"+species
    material["pbrMetallicRoughness"]["baseColorTexture"]["index"] = 0
    material.update(emissiveFactor=[1,1,1],emissiveTexture={"index":1})
    doc["buffers"][0]["byteLength"] = len(buf.data)


def outfit(box, infected, crown):
    # VillagerProfession wire order; stitching and trim stay legible at 16 px.
    fabrics = ["", "967142", "754335", "438494", "824128", "393946", "5b4434",
               "41312f", "33707b", "a63837", "b58c57", "773a97", "eee2ce", "756f67"]
    for job, cloth in enumerate(fabrics[1:],1):
        def wear(socket, center, dims, color):
            box(socket, center, dims, color, "job:"+str(job))
        def hat(width, height, color):
            wear("head", (0,crown+.001+height/2,0), (width,height,width), color)
        def stripe(x, y, w, h, color):
            wear("chest", (x,y,-.226), (w,h,.017), color)
        def lens(x):
            wear("face",(x,1.59,-.266),(.134,.108,.03),"452e2b")
            wear("face",(x,1.59,-.286),(.093,.068,.014),"c0dadd")
        wear("chest",(0,1.049,-.192),(.476,.566,.052),cloth)
        if infected:
            stripe(-.14,.814,.117,.136,"42342f")
            stripe(.115,1.206,.054,.124,"546542")
        if job in (1,8):
            hat(.76 if job==1 else .69,.048,"e6b34c" if job==1 else "ae8652")
            wear("head",(0,crown+.089,0),(.462,.113,.454),"cf9632" if job==1 else "826347")
            if job==8:
                stripe(0,1.12,.183,.076,"a6c6bc")
                stripe(-.116,1.12,.048,.122,"a6c6bc")
            else:
                stripe(0,.99,.295,.151,"ca9953")
        elif job==2:
            hat(.535,.078,"48644b")
            wear("head",(.221,crown+.109,.081),(.054,.194,.078),"f6eada")
            stripe(.14,1.117,.075,.38,"bd7948")
        elif job==3:
            hat(.562,.134,"e6ddcf")
            stripe(0,1.198,.48,.069,"e2a549")
            stripe(0,1.107,.48,.062,"bc5537")
        elif job in (4,6,13):
            stripe(0,1.031,.472,.078,"633623" if job!=13 else "bcb8ae")
            if job==6:
                for x in (-.16,0,.16):
                    wear("waist",(x,1.004,-.247),(.085,.155,.053),"a97649")
            if job==13:
                stripe(-.086,1.229,.17,.074,"98968f")
                stripe(.09,1.148,.159,.072,"514f4e")
        elif job==5:
            hat(.573,.092,"888b8b")
            wear("head",(0,crown-.049,-.268),(.545,.096,.055),"a3a8a5")
            for sign in (-1,1):
                wear("face",(sign*.212,1.57,-.268),(.092,.21,.063),"686e73")
        elif job==7:
            wear("face",(.119,1.59,-.271),(.137,.114,.042),"2f2321")
            stripe(.173,1.137,.043,.311,"a08056")
        elif job==9:
            hat(.535,.082,"9e3333")
            wear("head",(0,crown+.10,0),(.397,.059,.313),"ede4c5")
            lens(-.119)
            lens(.119)
        elif job==10:
            lens(.119)
            stripe(-.091,1.12,.174,.2,"e4ce94")
            wear("chest",(-.081,1.116,-.241),(.083,.052,.021),"689174")
        elif job==11:
            stripe(0,1.152,.05,.298,"f0be58")
            stripe(0,1.171,.18,.047,"f0be58")
        elif job==12:
            wear("head",(0,crown-.036,0),(.548,.103,.544),"ede3d4")
            stripe(0,1.258,.34,.04,"af4740")
    for i,color in enumerate(("87837c","d4d8dd","ffbd26","26df86","4ceaf5"),1):
        box("waist",(0,.889,-.251),(.119,.109,.061),color,"level:"+str(i))


def nether(box, bones, s):
    if s=="ghast":
        for part, ((x,y,z), _) in bones.items():
            if part.startswith("leg_"):
                box(part, (x,.42,z), (.329,.36,.329), "d8cec5")
        for sign in (-1,1):
            box("head", (sign*.825,2.5,-2.017), (.128,.543,.043), "a29c9c")
            box("face", (sign*.825,3.09,-2.04), (.49,.276,.04), "+fa4627", "attack:1")
        box("face",(0,2.267,-2.016),(1.81,.624,.042),"+c32619","attack:1")
    elif s=="blaze":
        box("body",(0,1,0),(.302,.498,.31),"+ffb62c")
        for part, ((x,y,z), _) in bones.items():
            if part.startswith("leg_"):
                box(part, (x,y-.1,z), (.133,.088,.133), "+ff9021")
    elif s=="magma_cube":
        for sign in (-1,1):
            box("head",(.109*sign,.31,-.272),(.102,.059,.019),"+ffcd37")
            box("head",(.109*sign,.351,-.273),(.125,.025,.022),"251719")
        for j in range(4):
            box("body",(0,.065+j*.125,0),(.53,.091,.53),"45171c")
            if j<3:
                box("body",(0,.127+j*.125,0),(.517,.037,.517),"+f77712")
    elif s=="slime":
        for sign in (-1,1):
            box("core",(.102*sign,.321,-.202),(.068,.069,.081),"225834")
        box("core",(0,.193,-.179),(.119,.052,.062),"377b39")
    elif s=="strider":
        for side,sign in (("l",-1),("r",1)):
            for j in range(3):
                box("arm_"+side,(sign*(.59+j*.066),1.245,j*.131-.131),(.047,.193+j*.04,.042),"d9c7ba")
            box("leg_"+side,(sign*.24,.082,0),(.24,.164,.252),"533535")
        box("saddle",(0,1.634,0),(.76,.114,.626),"72392b","saddle:1")
        for sign in (-1,1):
            box("saddle",(sign*.448,1.45,0),(.043,.339,.124),"c28844","saddle:1")
    elif s in ("piglin","piglin_brute","zombified_piglin"):
        for sign in (-1,1):
            box("head",(sign*.169,1.622,-.33),(.062,.169,.068),"ebdbac")
            if s=="piglin_brute":
                box("arm_l" if sign<0 else "arm_r",(sign*.36,1.424,0),(.273,.178,.304),"51383a")
        box("body",(0,.882,0),(.548,.131,.357),"422824")
        box("waist",(0,.882,-.194),(.137,.106,.042),"efb949","always:0")
        box("head",(.367,1.688,0),(.056,.12,.096),"f6c352","variant:1")
        if s=="zombified_piglin":
            for j in range(3):
                box("body",(-.14,1.08+j*.105,-.174),(.204,.048,.023),"e0c896")
    else:
        raise ValueError(s)
