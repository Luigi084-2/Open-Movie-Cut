# Draws the small animated models used by the tests. Written for Open-Movie-Cut, GPL-3.0-or-later.
import json, math, struct, zlib, pathlib

def png(w, h, px):
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    raw = b''.join(b'\0' + b''.join(bytes(px(x, y)) for x in range(w)) for y in range(h))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')

class Glb:
    def __init__(self): self.bin = b''; self.views = []; self.acc = []
    def view(self, d):
        self.bin += b'\0' * (-len(self.bin) % 4)
        self.views.append({'buffer': 0, 'byteOffset': len(self.bin), 'byteLength': len(d)}); self.bin += d
        return len(self.views) - 1
    def add(self, rows, kind, code='f', comp=5126):
        flat = [v for r in rows for v in (r if isinstance(r, (list, tuple)) else [r])]
        a = {'bufferView': self.view(struct.pack('<%d%s' % (len(flat), code), *flat)), 'componentType': comp, 'count': len(rows), 'type': kind}
        if kind in ('VEC3', 'SCALAR') and code == 'f':
            cols = list(zip(*[r if isinstance(r, (list, tuple)) else [r] for r in rows])); a['min'] = [min(c) for c in cols]; a['max'] = [max(c) for c in cols]
        self.acc.append(a); return len(self.acc) - 1
    def save(self, path, j):
        j.update({'asset': {'version': '2.0', 'generator': 'Open-Movie-Cut tests'}, 'buffers': [{'byteLength': len(self.bin)}], 'bufferViews': self.views, 'accessors': self.acc})
        t = json.dumps(j, separators=(',', ':')).encode(); t += b' ' * (-len(t) % 4); b = self.bin + b'\0' * (-len(self.bin) % 4)
        pathlib.Path(path).write_bytes(struct.pack('<III', 0x46546C67, 2, 28 + len(t) + len(b)) + struct.pack('<II', len(t), 0x4E4F534A) + t + struct.pack('<II', len(b), 0x004E4942) + b)

def rot(deg): a = math.radians(deg) / 2; return [0, 0, math.sin(a), math.cos(a)]

BONES = [{'name': 'Hips', 'translation': [0, 0, 0], 'children': [1]}, {'name': 'Spine', 'translation': [0, 1, 0], 'children': [2]}, {'name': 'Head', 'translation': [0, 1, 0]}]

def body(g):
    """A square post three units high, with a bone at each unit: left half red, right half blue."""
    pos, nor, uv, jo, we, idx = [], [], [], [], [], []
    for nx, nz in ((0, 1), (1, 0), (0, -1), (-1, 0)):
        base = len(pos)
        for k in range(13):
            y = k / 4
            j = min(2, int(y)); f = max(0, min(1, (y - j) * 2 - 1)) if j < 2 else 0    # the upper half of each unit leans on the next bone
            for s in (-1, 1):
                pos.append([.3 * nx + .3 * s * nz, y, .3 * nz - .3 * s * nx]); nor.append([nx, 0, nz]); uv.append([(s + 1) / 2, 1 - y / 3])
                jo.append([j, min(2, j + 1), 0, 0]); we.append([1 - f / 2, f / 2, 0, 0])
        for k in range(12): a = base + k * 2; idx += [a, a + 1, a + 3, a, a + 3, a + 2]
    img = g.view(png(8, 8, lambda x, y: (220, 30, 30, 255) if x < 4 else (30, 60, 220, 255)))
    prim = {'attributes': {'POSITION': g.add(pos, 'VEC3'), 'NORMAL': g.add(nor, 'VEC3'), 'TEXCOORD_0': g.add(uv, 'VEC2'), 'JOINTS_0': g.add(jo, 'VEC4', 'B', 5121), 'WEIGHTS_0': g.add(we, 'VEC4')},
            'indices': g.add(idx, 'SCALAR', 'H', 5123), 'material': 0}
    inv = [[1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -k, 0, 1] for k in range(3)]
    return img, prim, g.add(inv, 'MAT4')

def action(g, name, channels):
    s, c = [], []
    for node, path, times, values in channels:
        s.append({'input': g.add(times, 'SCALAR'), 'output': g.add(values, 'VEC4' if path == 'rotation' else 'VEC3')})
        c.append({'sampler': len(s) - 1, 'target': {'node': node, 'path': path}})
    return {'name': name, 'samplers': s, 'channels': c}

here = pathlib.Path(__file__).parent / 'data'
g = Glb()
img, prim, inv = body(g)
g.save(here / 'post.glb', {
    'scene': 0, 'scenes': [{'nodes': [3, 0]}], 'nodes': BONES + [{'name': 'Body', 'mesh': 0, 'skin': 0}],
    'meshes': [{'primitives': [prim]}], 'skins': [{'joints': [0, 1, 2], 'inverseBindMatrices': inv}],
    'materials': [{'pbrMetallicRoughness': {'baseColorTexture': {'index': 0}, 'metallicFactor': 0, 'roughnessFactor': .8}}], 'textures': [{'source': 0}], 'images': [{'bufferView': img, 'mimeType': 'image/png'}],
    'animations': [action(g, 'Bend', [(1, 'rotation', [0, 1, 2], [rot(0), rot(90), rot(0)])]),
                   action(g, 'Walk', [(0, 'translation', [0, 1], [[0, 0, 0], [0, 0, 2]]), (1, 'rotation', [0, .5, 1], [rot(0), rot(10), rot(0)])])]})
g = Glb()
g.save(here / 'moves.glb', {'scene': 0, 'scenes': [{'nodes': [0]}], 'nodes': [dict(b, name='rig:' + b['name']) for b in BONES], 'animations': [action(g, 'mixamo.com', [(1, 'rotation', [0, 1], [rot(0), rot(-90)])])]})

(here / 'mover.fbx').write_text('''; FBX 7.5.0 project file
FBXHeaderExtension:  {
	FBXHeaderVersion: 1003
	FBXVersion: 7500
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",2
		P: "UpAxisSign", "int", "Integer", "",1
		P: "FrontAxis", "int", "Integer", "",1
		P: "FrontAxisSign", "int", "Integer", "",-1
		P: "CoordAxis", "int", "Integer", "",0
		P: "CoordAxisSign", "int", "Integer", "",1
		P: "UnitScaleFactor", "double", "Number", "",1
	}
}
Objects:  {
	Geometry: 100, "Geometry::Block", "Mesh" {
		Vertices: *24 {
			a: 0,0,0,100,0,0,100,50,0,0,50,0,0,0,200,100,0,200,100,50,200,0,50,200
		}
		PolygonVertexIndex: *24 {
			a: 0,3,2,-2,4,5,6,-8,0,1,5,-5,1,2,6,-6,2,3,7,-7,3,0,4,-8
		}
		GeometryVersion: 124
	}
	Model: 200, "Model::Block", "Mesh" {
		Version: 232
		Properties70:  {
			P: "Lcl Translation", "Lcl Translation", "", "A",0,0,0
		}
	}
	Material: 300, "Material::Green", "" {
		Version: 102
		ShadingModel: "lambert"
		Properties70:  {
			P: "DiffuseColor", "Color", "", "A",0.1,0.7,0.1
		}
	}
	AnimationStack: 400, "AnimStack::Slide", "" {
		Properties70:  {
			P: "LocalStop", "KTime", "Time", "",46186158000
			P: "ReferenceStop", "KTime", "Time", "",46186158000
		}
	}
	AnimationLayer: 401, "AnimLayer::Base", "" {
	}
	AnimationCurveNode: 402, "AnimCurveNode::T", "" {
		Properties70:  {
			P: "d|X", "Number", "", "A",0
			P: "d|Y", "Number", "", "A",0
			P: "d|Z", "Number", "", "A",0
		}
	}
	AnimationCurve: 403, "AnimCurve::", "" {
		Default: 0
		KeyVer: 4008
		KeyTime: *2 {
			a: 0,46186158000
		}
		KeyValueFloat: *2 {
			a: 0,200
		}
		KeyAttrFlags: *1 {
			a: 4
		}
		KeyAttrDataFloat: *4 {
			a: 0,0,0,0
		}
		KeyAttrRefCount: *1 {
			a: 2
		}
	}
}
Connections:  {
	C: "OO",200,0
	C: "OO",100,200
	C: "OO",300,200
	C: "OO",401,400
	C: "OO",402,401
	C: "OP",402,200, "Lcl Translation"
	C: "OP",403,402, "d|X"
}
''')
