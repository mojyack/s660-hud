#!/usr/bin/env python3
# usage: make-3mf.py OUT.3mf CONFIG.ini PART.stl...  (parts laid out left to right, centered on a 400x400 bed)
import struct, sys, zipfile

def read_stl(path):
    data = open(path, "rb").read()
    n = struct.unpack_from("<I", data, 80)[0]
    verts, index, tris = [], {}, []
    for i in range(n):
        f = struct.unpack_from("<12f", data, 84 + i * 50)
        t = []
        for k in range(3):
            v = tuple(round(c, 5) for c in f[3 + k * 3: 6 + k * 3])
            if v not in index: index[v] = len(verts); verts.append(v)
            t.append(index[v])
        tris.append(t)
    return verts, tris

out, cfg, parts = sys.argv[1], sys.argv[2], sys.argv[3:]
meshes = [(p.rsplit("/", 1)[-1].removesuffix(".stl"), *read_stl(p)) for p in parts]
gap = 10.0
sizes = []
for _, v, _ in meshes:
    xs, ys = [p[0] for p in v], [p[1] for p in v]
    sizes.append((min(xs), max(xs), min(ys), max(ys)))
total = sum(s[1] - s[0] for s in sizes) + gap * (len(meshes) - 1)
x = 200 - total / 2
objs, items, mcfg = [], [], []
for i, ((name, v, t), s) in enumerate(zip(meshes, sizes), 1):
    vx = "".join(f'<vertex x="{a}" y="{b}" z="{c}"/>' for a, b, c in v)
    tx = "".join(f'<triangle v1="{a}" v2="{b}" v3="{c}"/>' for a, b, c in t)
    objs.append(f'<object id="{i}" type="model"><mesh><vertices>{vx}</vertices><triangles>{tx}</triangles></mesh></object>')
    tx_, ty_ = x - s[0], 200 - (s[2] + s[3]) / 2
    items.append(f'<item objectid="{i}" transform="1 0 0 0 1 0 0 0 1 {tx_:.4f} {ty_:.4f} 0" printable="1"/>')
    mcfg.append(f' <object id="{i}" instances_count="1">\n  <metadata type="object" key="name" value="{name}"/>\n'
                f'  <volume firstid="0" lastid="{len(t) - 1}">\n   <metadata type="volume" key="name" value="{name}"/>\n  </volume>\n </object>')
    x += s[1] - s[0] + gap
model = ('<?xml version="1.0" encoding="UTF-8"?>\n<model unit="millimeter" xml:lang="en-US" '
         'xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02">'
         f'<resources>{"".join(objs)}</resources><build>{"".join(items)}</build></model>')
config = "".join(l if l.startswith(";") else "; " + l for l in open(cfg) if l.strip())
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("[Content_Types].xml", '<?xml version="1.0" encoding="UTF-8"?>\n<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
               '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
               '<Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/></Types>')
    z.writestr("_rels/.rels", '<?xml version="1.0" encoding="UTF-8"?>\n<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
               '<Relationship Target="/3D/3dmodel.model" Id="rel0" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>')
    z.writestr("3D/3dmodel.model", model)
    z.writestr("Metadata/Slic3r_PE.config", config)
    z.writestr("Metadata/Slic3r_PE_model.config", '<?xml version="1.0" encoding="utf-8"?>\n<config>\n' + "\n".join(mcfg) + "\n</config>\n")
print(out, [m[0] for m in meshes])
