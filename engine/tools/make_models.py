"""Makes the showcase's 3D models: the engine's own, and a face from Microsoft's Rocketbox people.

Needs numpy, and Pillow for the face. The results are kept in the repository: run this only to change them.

    python tools/make_models.py
"""
import json
import math
import os
import struct

import numpy as np

MEDIA = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'NexgenRedux-Media', 'media', 'showcase', 'shared', 'model')


# --- Geometry: lists of places, normals, colours, uvs and triangles ---

class Mesh:
    def __init__(self):
        self.p, self.n, self.c, self.j, self.w, self.t = [], [], [], [], [], []

    def add(self, p, n, color, tris, bones=None):
        base = len(self.p)
        for i in range(len(p)):
            self.p.append([float(x) for x in p[i]])
            length = math.sqrt(sum(x * x for x in n[i])) or 1
            self.n.append([float(x) / length for x in n[i]])
            self.c.append(list(color[i]) if isinstance(color[0], (list, tuple)) else list(color))
            weights = bones(p[i]) if callable(bones) else [(bones or 0, 1.0)]
            weights = (list(weights) + [(0, 0.0)] * 4)[:4]
            self.j.append([int(b) for b, _ in weights])
            self.w.append([float(w) for _, w in weights])
        self.t += [[base + a for a in tri] for tri in tris]

    def flat(self):
        # Each triangle its own colour and direction, for a faceted look.
        out = Mesh()
        for a, b, c in self.t:
            pa, pb, pc = (np.array(self.p[i]) for i in (a, b, c))
            n = np.cross(pb - pa, pc - pa)
            if np.linalg.norm(n) < 1e-9:
                continue
            for i in (a, b, c):
                out.p.append(self.p[i])
                out.n.append((n / np.linalg.norm(n)).tolist())
                out.c.append(self.c[a])
                out.j.append(self.j[i])
                out.w.append(self.w[i])
            out.t.append([len(out.p) - 3, len(out.p) - 2, len(out.p) - 1])
        return out


def rotation(x=0, y=0, z=0):
    x, y, z = (math.radians(v) for v in (x, y, z))
    rx = np.array([[1, 0, 0], [0, math.cos(x), -math.sin(x)], [0, math.sin(x), math.cos(x)]])
    ry = np.array([[math.cos(y), 0, math.sin(y)], [0, 1, 0], [-math.sin(y), 0, math.cos(y)]])
    rz = np.array([[math.cos(z), -math.sin(z), 0], [math.sin(z), math.cos(z), 0], [0, 0, 1]])
    return ry @ rx @ rz


def lathe(profile, around):
    """Turned about y: (radius, height) from the bottom up, outside to the right."""
    p, n, t = [], [], []
    for k, (r, y) in enumerate(profile):
        before, after = profile[max(k - 1, 0)], profile[min(k + 1, len(profile) - 1)]
        dr, dy = after[0] - before[0], after[1] - before[1]
        for i in range(around + 1):
            a = i / around * 2 * math.pi
            p.append((math.sin(a) * r, y, math.cos(a) * r))
            n.append((math.sin(a) * dy, -dr, math.cos(a) * dy))
    for k in range(len(profile) - 1):
        for i in range(around):
            a, b = k * (around + 1) + i, (k + 1) * (around + 1) + i
            t += [[a, a + 1, b + 1], [a, b + 1, b]]
    return p, n, t


def ball(radius, around=12, squash=1.0):
    rows = max(4, around // 2)
    profile = []
    for i in range(rows + 1):
        a = -math.pi / 2 + math.pi * i / rows
        profile.append((max(math.cos(a), 1e-4) * radius, math.sin(a) * radius * squash))
    p, _, t = lathe(profile, around)
    return p, [(x, y / (squash * squash), z) for x, y, z in p], t


def box(w, h, d, bevel=0.0):
    p, n, t = [], [], []
    if bevel <= 0:
        for axis in range(3):
            for sign in (-1, 1):
                u, v = (axis + 1) % 3, (axis + 2) % 3
                half = [w / 2, h / 2, d / 2]
                base = len(p)
                for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                    q = [0, 0, 0]
                    q[axis], q[u], q[v] = sign * half[axis], a * half[u], b * half[v]
                    p.append(q)
                    m = [0, 0, 0]
                    m[axis] = sign
                    n.append(m)
                t += [[base, base + 1, base + 2], [base, base + 2, base + 3]] if sign > 0 else [[base, base + 2, base + 1], [base, base + 3, base + 2]]
        return p, n, t
    # A ball's directions pushed out to a smaller box, so the edges are round.
    q, m, t = ball(1, 12)
    inner = (w / 2 - bevel, h / 2 - bevel, d / 2 - bevel)
    sign = lambda x: 1 if x >= 0 else -1
    for (x, y, z) in q:
        p.append((sign(x) * inner[0] + x * bevel, sign(y) * inner[1] + y * bevel, sign(z) * inner[2] + z * bevel))
    q, t = list(q), list(t)
    for up in (-1, 1):
        # The poles have come apart: the flat between them.
        base = len(p)
        for x, z in ((-1, -1), (-1, 1), (1, 1), (1, -1)):
            p.append((x * inner[0], up * h / 2, z * inner[2]))
            q.append((0, up, 0))
        t += [[base, base + 1, base + 2], [base, base + 2, base + 3]] if up > 0 else [[base, base + 2, base + 1], [base, base + 3, base + 2]]
    return p, q, t


def smooth(p, tris, weld=False):
    n = np.zeros((len(p), 3))
    q = np.array(p, float)
    t = np.array(tris, int).reshape(-1, 3)
    f = np.cross(q[t[:, 1]] - q[t[:, 0]], q[t[:, 2]] - q[t[:, 0]])
    for k in range(3):
        np.add.at(n, t[:, k], f)
    if weld:
        # Vertices at the same place (a lathe's seam, its poles) share one direction, so no line shows.
        _, group = np.unique(np.round(q, 6), axis=0, return_inverse=True)
        group = group.reshape(-1)
        summed = np.zeros((group.max() + 1, 3))
        np.add.at(summed, group, n)
        n = summed[group]
    return n.tolist()


def placed(shape, at=(0, 0, 0), turn=None, size=(1, 1, 1)):
    p, n, t = shape
    m = turn if turn is not None else np.eye(3)
    s = np.array(size, float)
    return [(m @ (np.array(q) * s) + np.array(at)).tolist() for q in p], [(m @ (np.array(q) / s)).tolist() for q in n], t


def put(mesh, shape, color, at=(0, 0, 0), turn=None, size=(1, 1, 1), bones=None):
    p, n, t = placed(shape, at, turn, size)
    mesh.add(p, n, color, t, bones)


# --- Files ---

class Writer:
    def __init__(self):
        self.data, self.views, self.accessors = b'', [], []

    def put(self, array, kind, component, target=None, limits=False):
        raw = array.tobytes()
        self.data += b'\0' * (-len(self.data) % 4)
        view = {'buffer': 0, 'byteOffset': len(self.data), 'byteLength': len(raw)}
        if target:
            view['target'] = target
        self.data += raw
        self.views.append(view)
        acc = {'bufferView': len(self.views) - 1, 'componentType': component, 'count': len(array), 'type': kind}
        if component == 5121 and kind == 'VEC4' and target and array.dtype == np.uint8 and limits == 'unit':
            acc['normalized'] = True
        if limits is True:
            acc['min'], acc['max'] = array.min(0).tolist() if array.ndim > 1 else [float(array.min())], array.max(0).tolist() if array.ndim > 1 else [float(array.max())]
        self.accessors.append(acc)
        return len(self.accessors) - 1


def _sparse(self, array, limits=False):
    """Zeros but where a row isn't: only those rows are kept, as a sparse accessor over nothing."""
    rows = np.nonzero(np.abs(array).max(1) > 0)[0].astype(np.uint32)
    acc = {'componentType': 5126, 'count': len(array), 'type': 'VEC3'}
    if limits:
        acc['min'], acc['max'] = array.min(0).tolist(), array.max(0).tolist()
    if len(rows):
        views = []
        for raw in (rows.tobytes(), np.ascontiguousarray(array[rows], np.float32).tobytes()):
            self.data += b'\0' * (-len(self.data) % 4)
            self.views.append({'buffer': 0, 'byteOffset': len(self.data), 'byteLength': len(raw)})
            self.data += raw
            views.append(len(self.views) - 1)
        acc['sparse'] = {'count': int(len(rows)), 'indices': {'bufferView': views[0], 'componentType': 5125}, 'values': {'bufferView': views[1]}}
    self.accessors.append(acc)
    return len(self.accessors) - 1


Writer.sparse = _sparse


def save(name, parts, bones=None, animations=None):
    """parts: (mesh, material). bones: (name, parent, place[, turn as x, y, z, w]), from the parent. animations: name -> (length, {bone: {'rotation'|'translation': [(time, value)]}})."""
    w = Writer()
    materials, primitives = [], []
    for mesh, material in parts:
        attributes = {
            'POSITION': w.put(np.array(mesh.p, np.float32), 'VEC3', 5126, 34962, True),
            'NORMAL': w.put(np.array(mesh.n, np.float32), 'VEC3', 5126, 34962),
            'COLOR_0': w.put((np.clip(np.array(mesh.c), 0, 1) * 255 + 0.5).astype(np.uint8), 'VEC4', 5121, 34962, 'unit'),
        }
        if bones:
            attributes['JOINTS_0'] = w.put(np.array(mesh.j, np.uint8), 'VEC4', 5121, 34962)
            attributes['WEIGHTS_0'] = w.put(np.array(mesh.w, np.float32), 'VEC4', 5126, 34962)
        index = w.put(np.array(mesh.t, np.uint16).reshape(-1), 'SCALAR', 5123, 34963)
        primitives.append({'attributes': attributes, 'indices': index, 'material': len(materials)})
        materials.append(material)
    doc = {'asset': {'version': '2.0', 'generator': 'Nexgen make_models.py'}, 'scene': 0, 'scenes': [{'nodes': [0]}], 'meshes': [{'name': name, 'primitives': primitives}], 'materials': materials}
    if bones:
        nodes = [{'name': name, 'mesh': 0, 'skin': 0}]
        worlds = []
        for i, bone in enumerate(bones):
            name_, parent, place = bone[:3]
            turn = bone[3] if len(bone) > 3 else None
            node = {'name': name_, 'translation': list(map(float, place))}
            if turn is not None:
                node['rotation'] = list(map(float, turn))
            kids = [k + 1 for k, b in enumerate(bones) if b[1] == i]
            if kids:
                node['children'] = kids
            nodes.append(node)
            local = np.eye(4)
            local[:3, :3] = matrix(turn) if turn is not None else np.eye(3)
            local[:3, 3] = place
            worlds.append((worlds[parent] if parent >= 0 else np.eye(4)) @ local)
        doc['scenes'][0]['nodes'] = [0, 1]
        # Each inverse, written by columns as glTF has them.
        inverse = [np.linalg.inv(m).T.astype(np.float32) for m in worlds]
        doc['skins'] = [{'joints': list(range(1, len(bones) + 1)), 'inverseBindMatrices': w.put(np.array(inverse).reshape(-1, 16), 'MAT4', 5126), 'skeleton': 1}]
        doc['nodes'] = nodes
        doc['animations'] = []
        names = [b[0] for b in bones]
        for title, tracks in (animations or {}).items():
            samplers, channels = [], []
            for bone, paths in tracks.items():
                for path, keys in paths.items():
                    times = w.put(np.array([k[0] for k in keys], np.float32), 'SCALAR', 5126, None, True)
                    values = w.put(np.array([k[1] for k in keys], np.float32), 'VEC4' if path == 'rotation' else 'VEC3', 5126)
                    channels.append({'sampler': len(samplers), 'target': {'node': names.index(bone) + 1, 'path': path}})
                    samplers.append({'input': times, 'output': values, 'interpolation': 'LINEAR'})
            doc['animations'].append({'name': title, 'samplers': samplers, 'channels': channels})
    else:
        doc['nodes'] = [{'name': name, 'mesh': 0}]
    w.data += b'\0' * (-len(w.data) % 4)
    doc['buffers'] = [{'byteLength': len(w.data)}]
    doc['bufferViews'], doc['accessors'] = w.views, w.accessors
    text = json.dumps(doc, separators=(',', ':')).encode()
    text += b' ' * (-len(text) % 4)
    os.makedirs(MEDIA, exist_ok=True)
    path = os.path.join(MEDIA, name + '.glb')
    with open(path, 'wb') as f:
        f.write(struct.pack('<III', 0x46546C67, 2, 28 + len(text) + len(w.data)))
        f.write(struct.pack('<II', len(text), 0x4E4F534A) + text)
        f.write(struct.pack('<II', len(w.data), 0x004E4942) + w.data)
    print(name, sum(len(m.p) for m, _ in parts), 'vertices', sum(len(m.t) for m, _ in parts), 'triangles', os.path.getsize(path), 'bytes')


def matter(glow=False, two_sided=False, see=False, alpha=1.0):
    m = {'pbrMetallicRoughness': {'baseColorFactor': [1, 1, 1, alpha], 'metallicFactor': 0}}
    if glow:
        m['emissiveFactor'] = [1, 1, 1]
    if two_sided:
        m['doubleSided'] = True
    if see:
        m['alphaMode'] = 'BLEND'
    return m


# --- Things that grow ---

def rough(shape, amount, rng):
    """Pushes each place in or out; places that are the same stay the same."""
    p, _, t = shape
    moved = {}
    out = []
    for q in p:
        key = tuple(round(v, 3) for v in q)
        if key not in moved:
            moved[key] = 1 + rng.uniform(-amount, amount)
        out.append([v * moved[key] for v in q])
    return out, smooth(out, t), t


def pine(rng):
    m = Mesh()
    put(m, lathe([(0.24, -0.4), (0.17, 1.0), (0.12, 2.4)], 7), (0.36, 0.25, 0.16, 1))
    for i in range(4):
        low, size = 0.9 + i * 1.05, 1.75 - i * 0.36
        green = (0.12 + i * 0.03, 0.32 + i * 0.045, 0.16 + i * 0.02, 1)
        put(m, rough(lathe([(0.02, low + 0.22), (size, low), (size * 0.5, low + 0.75), (0.01, low + 1.7)], 10), 0.05, rng), green)
    return m.flat()


def oak(rng):
    m = Mesh()
    put(m, lathe([(0.42, -0.4), (0.25, 0.5), (0.2, 1.6), (0.14, 2.6)], 8), (0.4, 0.29, 0.19, 1))
    for at, size, shade in (((0, 3.2, 0), 1.5, 0.0), ((0.95, 2.7, 0.35), 1.05, -0.03), ((-0.85, 2.8, -0.35), 1.1, 0.02), ((0.1, 2.6, -0.95), 0.95, -0.02), ((-0.2, 3.0, 0.95), 1.0, 0.04), ((0.1, 4.3, 0.1), 0.95, 0.07)):
        put(m, rough(ball(size, 9, 0.85), 0.09, rng), (0.26 + shade, 0.46 + shade * 1.4, 0.16 + shade, 1), at)
    return m.flat()


def bush(rng):
    m = Mesh()
    for at, size in (((0, 0.35, 0), 0.6), ((0.5, 0.25, 0.2), 0.42), ((-0.45, 0.25, 0.1), 0.45), ((0.05, 0.25, -0.45), 0.4)):
        put(m, rough(ball(size, 8, 0.8), 0.1, rng), (0.24 + rng.uniform(0, 0.05), 0.42, 0.18, 1), at)
    return m.flat()


def grass(rng):
    # Thin blades from one spot, each bending outwards: dark at the root, light at the tip. Their normals
    # point up, so a tuft is lit as the land under it is.
    m = Mesh()
    for i in range(18):
        a = rng.uniform(0, math.tau)
        out = rng.uniform(0.02, 0.12)
        tall = rng.uniform(0.3, 0.6)
        lean = rng.uniform(0.08, 0.22)
        wide = rng.uniform(0.025, 0.04)
        bx, bz = math.cos(a) * out, math.sin(a) * out
        sx, sz = -math.sin(a) * wide, math.cos(a) * wide
        dx, dz = math.cos(a), math.sin(a)
        mid = (bx + dx * lean * 0.35, tall * 0.55, bz + dz * lean * 0.35)
        tip = (bx + dx * lean, tall, bz + dz * lean)
        pts = [(bx - sx, 0, bz - sz), (bx + sx, 0, bz + sz), (mid[0] + sx * 0.6, mid[1], mid[2] + sz * 0.6), (mid[0] - sx * 0.6, mid[1], mid[2] - sz * 0.6), tip]
        g = rng.uniform(-0.04, 0.04)
        root, middle, top = (0.17, 0.3 + g, 0.1, 1), (0.3, 0.48 + g, 0.17, 1), (0.52, 0.7 + g, 0.3, 1)
        m.add(pts, [(0, 1, 0)] * 5, [root, root, middle, middle, top], [[0, 1, 2], [0, 2, 3], [3, 2, 4]])
    return m


def rock(rng):
    m = Mesh()
    put(m, rough(ball(1, 9, 0.72), 0.2, rng), (0.45, 0.44, 0.43, 1), (0, 0.35, 0))
    out = m.flat()
    for i in range(0, len(out.p), 3):
        # Moss where it faces up.
        c = (0.36, 0.45, 0.27, 1) if out.n[i][1] > 0.75 else tuple(0.44 + rng.uniform(-0.04, 0.04) for _ in range(1))[0:1] * 3 + (1,)
        for k in range(3):
            out.c[i + k] = list(c)
    return out


def crystal(rng):
    m = Mesh()
    for at, size, lean in (((0, 0, 0), 1.0, (0, 0, 0)), ((0.35, 0, 0.15), 0.6, (12, 40, -24)), ((-0.32, 0, 0.1), 0.7, (8, 0, 20)), ((0.02, 0, -0.35), 0.5, (-24, 0, 4))):
        put(m, lathe([(0.17, -0.1), (0.24, 0.75), (0.001, 1.25)], 6), (0.3, 0.85, 1, 1), at, rotation(*lean), (size, size, size))
    return m.flat()


def mushroom(rng):
    m = Mesh()
    put(m, lathe([(0.12, -0.1), (0.08, 0.2), (0.07, 0.4)], 8), (0.92, 0.88, 0.8, 1))
    put(m, lathe([(0.06, 0.38), (0.34, 0.36), (0.28, 0.52), (0.12, 0.62), (0.001, 0.64)], 12), (0.85, 0.22, 0.16, 1))
    for a in range(5):
        x, z = math.sin(a * 1.256) * 0.2, math.cos(a * 1.256) * 0.2
        put(m, ball(0.05, 6, 0.6), (1, 0.97, 0.9, 1), (x, 0.555, z))
    return m


# --- Things that are built ---

def house():
    m, glass = Mesh(), Mesh()
    wall, wood, roof, stone = (0.88, 0.82, 0.7, 1), (0.36, 0.24, 0.15, 1), (0.62, 0.24, 0.18, 1), (0.5, 0.49, 0.47, 1)
    put(m, box(6.3, 0.9, 5.3), stone, (0, 0, 0))
    put(m, box(6, 2.6, 5), wall, (0, 1.7, 0))
    for x in (-3, 3):
        for z in (-2.5, 2.5):
            put(m, box(0.3, 2.7, 0.3), wood, (x, 1.75, z))
    for z in (-2.52, 2.52):
        put(m, box(6, 0.22, 0.12), wood, (0, 2.95, z))
    # The gables and the roof.
    for x, sign in ((-3, -1), (3, 1)):
        p = [(x, 3.0, -2.5), (x, 3.0, 2.5), (x, 5.0, 0)]
        m.add(p, [(sign, 0, 0)] * 3, wall, [[0, 1, 2]] if sign < 0 else [[0, 2, 1]])
    for z, tip in ((-1, 38.66), (1, -38.66)):
        put(m, box(7, 0.22, 3.9), roof, (0, 3.98, z * 1.47), rotation(x=-tip * 1.0 if z > 0 else -tip))
    put(m, box(0.8, 2.2, 0.8), stone, (1.8, 4.9, -0.9))
    put(m, box(1.1, 2.0, 0.14), wood, (0, 1.4, 2.55))
    put(m, ball(0.07, 8), (0.9, 0.75, 0.3, 1), (0.38, 1.4, 2.66))
    put(m, box(1.8, 0.5, 1.0), stone, (0, 0.1, 3.0))
    put(m, box(1.8, 0.25, 0.8), stone, (0, 0.0, 3.8))
    lit = (1, 0.82, 0.45, 1)
    for x, z, turned in ((-1.9, 2.53, 0), (1.9, 2.53, 0), (-1.5, -2.53, 0), (1.5, -2.53, 0), (-3.03, 0, 90), (3.03, 0, 90)):
        put(m, box(1.15, 1.15, 0.1), wood, (x, 1.8, z), rotation(y=turned))
        put(glass, box(0.95, 0.95, 0.14), lit, (x, 1.8, z), rotation(y=turned))
        put(m, box(0.08, 0.95, 0.17), wood, (x, 1.8, z), rotation(y=turned))
        put(m, box(0.95, 0.08, 0.17), wood, (x, 1.8, z), rotation(y=turned))
    return [(m, matter()), (glass, matter(glow=True))]


def lantern():
    m, lamp = Mesh(), Mesh()
    iron = (0.16, 0.17, 0.2, 1)
    put(m, lathe([(0.22, -0.2), (0.2, 0.15), (0.09, 0.3), (0.06, 2.4), (0.1, 2.5), (0.2, 2.6), (0.21, 2.64)], 8), iron)
    put(m, lathe([(0.26, 3.1), (0.28, 3.12), (0.001, 3.42)], 8), iron)
    for a in range(4):
        x, z = math.sin(a * math.pi / 2 + 0.785) * 0.2, math.cos(a * math.pi / 2 + 0.785) * 0.2
        put(m, box(0.035, 0.5, 0.035), iron, (x, 2.86, z))
    put(lamp, lathe([(0.001, 2.63), (0.15, 2.64), (0.18, 2.9), (0.13, 3.1), (0.001, 3.11)], 10), (1, 0.85, 0.5, 1))
    return [(m, matter()), (lamp, matter(glow=True))]


def well():
    m = Mesh()
    stone, wood = (0.52, 0.51, 0.5, 1), (0.42, 0.28, 0.17, 1)
    put(m, lathe([(1.0, -0.4), (1.0, 0.8), (0.75, 0.8), (0.75, -0.2)], 14), stone)
    put(m, lathe([(0.76, 0.1), (0.001, 0.1)], 14), (0.15, 0.3, 0.42, 1))
    for x in (-0.85, 0.85):
        put(m, box(0.16, 2.2, 0.16), wood, (x, 1.5, 0))
    put(m, lathe([(0.09, -1), (0.09, 1)], 8), wood, (0, 1.9, 0), rotation(z=90))
    for z, tip in ((-0.5, -40), (0.5, 40)):
        put(m, box(2.4, 0.1, 1.35), (0.6, 0.25, 0.19, 1), (0, 2.75, z), rotation(x=tip))
    put(m, lathe([(0.16, 1.15), (0.2, 1.45), (0.17, 1.45), (0.13, 1.17)], 10), wood)
    return m


def skimmer():
    """Something to race: pointed, with fins, and engines that glow. It faces +z."""
    hull, glow = Mesh(), Mesh()
    white, dark = (1, 1, 1, 1), (0.16, 0.17, 0.22, 1)
    # A body of rings along z: how wide, how tall, how high.
    rings = [(-1.5, 0.42, 0.2, 0.06), (-1.2, 0.62, 0.3, 0.08), (-0.4, 0.6, 0.36, 0.12), (0.5, 0.44, 0.27, 0.06), (1.5, 0.2, 0.12, 0.0), (2.0, 0.03, 0.02, -0.04)]
    n = 14
    p, t = [], []
    for z, w, h, up in rings:
        for i in range(n):
            a = i / n * 2 * math.pi
            c, s = math.cos(a), math.sin(a)
            p.append((c * w, up + s * h * (1 if s > 0 else 0.55), z))
    for k in range(len(rings) - 1):
        for i in range(n):
            a, b, c, d = k * n + i, k * n + (i + 1) % n, (k + 1) * n + i, (k + 1) * n + (i + 1) % n
            t += [[a, b, d], [a, d, c]]
    hull.add(p, smooth(p, t), white, t)
    back = len(p)
    put(hull, ball(0.36, 14, 0.75), (0.1, 0.16, 0.26, 1), (0, 0.32, 0.25), None, (0.8, 1, 1.5))
    for side in (-1, 1):
        # Wings, swept back, and what hangs from them.
        a = [(side * 0.4, 0.06, 0.7), (side * 1.35, -0.08, -0.5), (side * 1.4, -0.1, -1.25), (side * 0.5, 0.04, -1.1)]
        for y, up in ((0.045, 1), (-0.045, -1)):
            q = [(x, yy + y, z) for x, yy, z in a]
            face = [[0, 2, 1], [0, 3, 2]] if side * up > 0 else [[0, 1, 2], [0, 2, 3]]
            hull.add(q, [(0, up, 0)] * 4, (0.95, 0.95, 1, 1), face)
        put(hull, lathe([(0.02, -0.75), (0.2, -0.55), (0.22, 0.35), (0.12, 0.75), (0.001, 0.8)], 10), dark, (side * 1.3, -0.08, -0.65), rotation(x=90))
        put(glow, lathe([(0.001, -0.005), (0.16, 0), (0.001, 0.02)], 10), (0.4, 0.85, 1, 1), (side * 1.3, -0.08, -1.4), rotation(x=-90))
        # A fin.
        f = [(side * 0.38, 0.15, -0.55), (side * 0.55, 0.85, -1.45), (side * 0.5, 0.8, -1.75), (side * 0.42, 0.12, -1.4)]
        hull.add(f, [(side, 0.2, 0)] * 4, (0.9, 0.9, 0.95, 1), [[0, 1, 2], [0, 2, 3]] if side < 0 else [[0, 2, 1], [0, 3, 2]])
    put(glow, lathe([(0.001, 0), (0.3, 0.01), (0.001, 0.03)], 12), (0.4, 0.85, 1, 1), (0, 0.1, -1.53), rotation(x=-90), (1, 1, 0.6))
    return [(hull, matter(two_sided=True)), (glow, matter(glow=True, two_sided=True))]


def boat():
    """A small sailing boat, 6 metres long, its waterline at y 0: a hull, a deck, a cabin, a mast and two sails. It
    faces +z."""
    hull, sail = Mesh(), Mesh()
    # Rings along z: half its width, how deep below the waterline, the deck's height.
    rings = [(-2.9, 0.75, 0.35, 0.75), (-2.2, 1.05, 0.55, 0.72), (-0.8, 1.2, 0.7, 0.7), (0.8, 1.1, 0.68, 0.74), (2.0, 0.7, 0.55, 0.85), (2.9, 0.06, 0.4, 0.95)]
    n = 16
    white, red = (0.92, 0.92, 0.88, 1), (0.62, 0.1, 0.08, 1)
    p, t, colors = [], [], []
    # Each ring from one side's deck, down to a line just above the water, round under it and up the other side. The
    # line is two points in one place, white above and red below, so the colours change there, not across the side.
    line = 0.06
    for z, w, deep, deck in rings:
        ring = [((-w, deck), white), ((-w, line), white), ((-w, line), red)]
        ring += [((-math.cos(math.pi * i / n) * w, -math.sin(math.pi * i / n) * deep), red) for i in range(n + 1)]
        ring += [((w, line), red), ((w, line), white), ((w, deck), white)]
        for (x, y), color in ring:
            p.append((x, y, z))
            colors.append(color)
    m = n + 7
    for k in range(len(rings) - 1):
        for i in range(m - 1):
            a, b, c, d = k * m + i, k * m + i + 1, (k + 1) * m + i, (k + 1) * m + i + 1
            t += [[a, b, d], [a, d, c]]   # counter-clockwise from outside
    hull.add(p, smooth(p, t, weld=True), colors, t)
    # Its ends closed, the stern's transom and the bow's tip: white above the line and red below, as the sides are.
    for (z, w, deep, deck), facing in ((rings[0], -1), (rings[-1], 1)):
        curve = [(-math.cos(math.pi * i / n) * w, -math.sin(math.pi * i / n) * deep, z) for i in range(n + 1)]
        for points, color in (([(-w, deck, z), (-w, line, z), (w, line, z), (w, deck, z)], white), ([(0, line, z), (-w, line, z)] + curve + [(w, line, z)], red)):
            fan = [[0, i, i + 1] for i in range(1, len(points) - 1)]
            if points[0][1] == deck:
                fan = [[0, 1, 2], [0, 2, 3]]
            q = np.array(points, float)
            fan = [f if np.cross(q[f[1]] - q[f[0]], q[f[2]] - q[f[0]])[2] * facing >= 0 else [f[0], f[2], f[1]] for f in fan]
            hull.add(points, [(0, 0, facing)] * len(points), color, fan)
    # The deck: a lid over the top, wood.
    top = [(x, y, z) for k, (z, w, deep, deck) in enumerate(rings) for x, y in ((-w, deck), (w, deck))]
    dt = []
    for k in range(len(rings) - 1):
        a, b, c, d = 2 * k, 2 * k + 1, 2 * k + 2, 2 * k + 3
        dt += [[a, d, b], [a, c, d]]   # facing up
    hull.add(top, [(0, 1, 0)] * len(top), (0.62, 0.45, 0.28, 1), dt)
    put(hull, box(1.1, 0.5, 1.6, 0.06), (0.9, 0.9, 0.86, 1), (0, 0.98, -0.9))
    put(hull, lathe([(0.07, 0), (0.06, 6.5), (0.001, 6.55)], 8), (0.75, 0.7, 0.62, 1), (0, 0.72, 0.4))
    put(hull, lathe([(0.05, 0), (0.05, 2.6), (0.001, 2.62)], 8), (0.75, 0.7, 0.62, 1), (0, 1.5, 0.4), rotation(x=-90))
    # The mainsail behind the mast, the jib before it.
    for corners in (((0, 1.55, 0.35), (0, 7.0, 0.35), (0, 1.55, -2.15)), ((0, 1.0, 0.5), (0, 6.6, 0.5), (0, 0.95, 2.8))):
        sail.add(list(corners), [(1, 0, 0)] * 3, (0.8, 0.79, 0.75, 1), [[0, 1, 2]])
    return [(hull, matter()), (sail, matter(two_sided=True))]


def gate():
    """A ring to go through, 9 metres across, standing up and facing +z."""
    frame, light = Mesh(), Mesh()
    n = 28
    for mesh, ring, tube, color in ((frame, 4.6, 0.34, (0.3, 0.32, 0.4, 1)), (light, 4.28, 0.11, (1, 1, 1, 1))):
        p, q, t = [], [], []
        for i in range(n + 1):
            a = i / n * 2 * math.pi
            for k in range(9):
                b = k / 8 * 2 * math.pi
                d = (math.cos(a) * math.cos(b), math.sin(a) * math.cos(b), math.sin(b))
                p.append((math.cos(a) * ring + d[0] * tube, math.sin(a) * ring + d[1] * tube, d[2] * tube))
                q.append(d)
        for i in range(n):
            for k in range(8):
                a, b = i * 9 + k, (i + 1) * 9 + k
                t += [[a, b, b + 1], [a, b + 1, a + 1]]
        mesh.add(p, q, color, t)
    for i in range(4):
        a = math.pi / 4 + i * math.pi / 2
        put(frame, box(0.9, 0.9, 0.9, 0.2), (0.22, 0.23, 0.3, 1), (math.cos(a) * 4.6, math.sin(a) * 4.6, 0), rotation(z=math.degrees(a)))
    return [(frame, matter()), (light, matter(glow=True))]


def campfire():
    m = Mesh()
    for i in range(9):
        a = i / 9 * 2 * math.pi
        put(m, ball(0.2, 7, 0.8), (0.42, 0.41, 0.4, 1), (math.sin(a) * 0.75, 0.06, math.cos(a) * 0.75))
    for i in range(4):
        put(m, lathe([(0.08, -0.5), (0.08, 0.5)], 6), (0.3, 0.2, 0.13, 1), (0, 0.17, 0), rotation(x=62, y=i * 45))
    return m


# --- Someone to walk about ---

def quat(x=0, y=0, z=0):
    x, y, z = (math.radians(v) / 2 for v in (x, y, z))
    q = lambda ax, ay, az, aw: np.array([ax, ay, az, aw])
    def mul(a, b):
        return np.array([a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                         a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]])
    return mul(mul(q(0, math.sin(y), 0, math.cos(y)), q(math.sin(x), 0, 0, math.cos(x))), q(0, 0, math.sin(z), math.cos(z))).tolist()


def matrix(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def mannequin():
    """An artist's wooden mannequin, with no animations of its own: bones named as Mixamo names them, of other lengths
    than the robot's and each turned its own way at rest (along the limb, as most rigs have them), so that it shows
    animations borrowed from another model. It faces +z, its arms down as the robot's are."""
    # name, parent, where in the model, and how turned there (degrees about x, y, z).
    down, up = (0, 0, 180), (0, 0, 0)
    spec = [('Hips', -1, (0, 1.0, 0), (0, 0, 0)), ('Spine', 0, (0, 1.1, 0), (8, 0, 0)), ('Spine1', 1, (0, 1.25, 0), (-4, 0, 0)), ('Spine2', 2, (0, 1.4, 0), (-6, 0, 0)),
            ('Neck', 3, (0, 1.55, 0), (10, 0, 0)), ('Head', 4, (0, 1.64, 0), (-12, 0, 0))]
    for side, x, zr in (('Left', 1, -90), ('Right', -1, 90)):
        s0 = len(spec)
        spec += [(side + 'Shoulder', 3, (0.05 * x, 1.49, 0), (0, 0, zr)), (side + 'Arm', s0, (0.19 * x, 1.49, 0), (0, 90 * x, 180)),
                 (side + 'ForeArm', s0 + 1, (0.2 * x, 1.2, 0), (0, 90 * x, 180)), (side + 'Hand', s0 + 2, (0.2 * x, 0.94, 0), (0, 0, 180))]
    for side, x in (('Left', 1), ('Right', -1)):
        s0 = len(spec)
        spec += [(side + 'UpLeg', 0, (0.1 * x, 0.95, 0), (0, 0, 180)), (side + 'Leg', s0, (0.1 * x, 0.52, 0), (0, 0, 180)),
                 (side + 'Foot', s0 + 1, (0.1 * x, 0.1, 0), (-120, 0, 0)), (side + 'ToeBase', s0 + 2, (0.1 * x, 0.025, 0.12), (-90, 0, 0))]
    worlds = []
    bones = []
    for name, parent, at, angles in spec:
        q = quat(*angles)
        m = np.eye(4)
        m[:3, :3] = matrix(q)
        m[:3, 3] = at
        local = np.linalg.inv(worlds[parent]) @ m if parent >= 0 else m
        worlds.append(m)
        # The local turn, back from the local matrix.
        r = local[:3, :3]
        w = math.sqrt(max(0, 1 + r[0, 0] + r[1, 1] + r[2, 2])) / 2
        if w > 1e-4:
            lq = ((r[2, 1] - r[1, 2]) / (4 * w), (r[0, 2] - r[2, 0]) / (4 * w), (r[1, 0] - r[0, 1]) / (4 * w), w)
        else:
            lq = q
        bones.append(('mixamorig:' + name, parent, local[:3, 3].tolist(), lq))
    at = [np.array(a) for _, _, a, _ in spec]
    wood, joint = (0.82, 0.62, 0.4, 1), (0.6, 0.42, 0.26, 1)
    body = Mesh()

    def segment(a, b, r1, r2, bone):
        top, bottom = at[a], at[b]
        length = float(np.linalg.norm(top - bottom))
        way = (bottom - top) / length
        axis = np.cross((0, -1, 0), way)
        turn = rotation() if np.linalg.norm(axis) < 1e-6 else axis_turn(axis / np.linalg.norm(axis), math.acos(np.clip(np.dot((0, -1, 0), way), -1, 1)))
        put(body, lathe([(0.001, -length + 0.02), (r2, -length + 0.05), (r1, -0.06), (0.001, -0.02)], 14), wood, top, turn, bones=bone)

    put(body, ball(0.13, 16, 0.8), wood, at[0] + (0, 0.02, 0), None, (1.25, 1, 0.9), bones=0)
    put(body, ball(0.15, 16), wood, at[2] + (0, 0.08, 0), None, (1.25, 1.1, 0.75), bones=2)
    put(body, ball(0.065, 12), joint, at[1] + (0, 0.04, 0), bones=1)
    put(body, lathe([(0.04, 0), (0.04, 0.12)], 10), wood, at[4] - (0, 0.03, 0), bones=4)
    put(body, ball(0.11, 16), wood, at[5] + (0, 0.1, 0.01), None, (0.9, 1.2, 1), bones=5)
    for s0 in (6, 10):
        put(body, ball(0.05, 12), joint, at[s0 + 1], bones=s0 + 1)
        segment(s0 + 1, s0 + 2, 0.045, 0.035, s0 + 1)
        put(body, ball(0.04, 12), joint, at[s0 + 2], bones=s0 + 2)
        segment(s0 + 2, s0 + 3, 0.038, 0.03, s0 + 2)
        put(body, box(0.05, 0.14, 0.09, 0.02), wood, at[s0 + 3] + (0, -0.08, 0), bones=s0 + 3)
    for s0 in (14, 18):
        put(body, ball(0.065, 12), joint, at[s0], bones=s0)
        segment(s0, s0 + 1, 0.065, 0.05, s0)
        put(body, ball(0.052, 12), joint, at[s0 + 1], bones=s0 + 1)
        segment(s0 + 1, s0 + 2, 0.05, 0.038, s0 + 1)
        put(body, box(0.09, 0.07, 0.17, 0.025), wood, at[s0 + 2] + (0, -0.06, 0.05), bones=s0 + 2)
        put(body, box(0.085, 0.045, 0.08, 0.02), wood, at[s0 + 3] + (0, -0.002, 0.03), bones=s0 + 3)
    save('mannequin', [(body, matter())], bones)


def axis_turn(axis, angle):
    x, y, z = axis
    c, s, t = math.cos(angle), math.sin(angle), 1 - math.cos(angle)
    return np.array([[t * x * x + c, t * x * y - s * z, t * x * z + s * y], [t * x * y + s * z, t * y * y + c, t * y * z - s * x], [t * x * z - s * y, t * y * z + s * x, t * z * z + c]])


def robot(far=False):
    """far: the same bones and animations, plainer, for a crowd's distant ones: boxes square, rounds of few sides."""
    sides = (lambda n: max(5, n // 2)) if far else (lambda n: n)
    bevel = (lambda b: 0) if far else (lambda b: b)
    # name, parent, place from the parent. It faces +z, its feet on the ground.
    bones = [('hips', -1, (0, 0.78, 0)), ('chest', 0, (0, 0.2, 0)), ('head', 1, (0, 0.46, 0)),
             ('arm.l', 1, (0.36, 0.3, 0)), ('hand.l', 3, (0.02, -0.3, 0)), ('arm.r', 1, (-0.36, 0.3, 0)), ('hand.r', 5, (-0.02, -0.3, 0)),
             ('leg.l', 0, (0.16, -0.06, 0)), ('foot.l', 7, (0, -0.34, 0)), ('leg.r', 0, (-0.16, -0.06, 0)), ('foot.r', 9, (0, -0.34, 0)), ('aerial', 2, (0, 0.36, 0))]
    at = []
    for _, parent, place in bones:
        at.append(np.array(place) + (at[parent] if parent >= 0 else 0))
    body, glow = Mesh(), Mesh()
    shell, dark, accent = (0.93, 0.94, 0.96, 1), (0.22, 0.25, 0.31, 1), (0.98, 0.52, 0.16, 1)

    def limb(top, bottom, r1, r2, color):
        # Bends smoothly where the two bones meet.
        a, b = at[top], at[bottom]
        length = float(a[1] - b[1])
        tail = 0.16
        profile = [(0.001, -length - tail), (r2, -length - tail + 0.04), (r2, -length - 0.03), (r2, -length + 0.04), (r1, -length * 0.45), (r1, -0.03), (0.001, 0.06)]
        def weights(q):
            t = min(max((a[1] - q[1] - length + 0.09) / 0.18, 0), 1)
            return [(top, 1 - t), (bottom, t)]
        put(body, lathe(profile, sides(12)), color, (b[0], a[1], a[2]), bones=weights)

    put(body, box(0.4, 0.22, 0.3, bevel(0.09)), dark, at[0] + (0, 0, 0), bones=0)
    put(body, lathe([(0.001, -0.08), (0.2, -0.06), (0.3, 0.1), (0.31, 0.28), (0.22, 0.4), (0.001, 0.43)], sides(18)), shell, at[1], None, (1, 1, 0.8), bones=1)
    put(body, lathe([(0.302, 0.08), (0.325, 0.12), (0.312, 0.16)], sides(18)), accent, at[1], None, (1, 1, 0.8), bones=1)
    put(body, lathe([(0.09, 0.38), (0.09, 0.5)], sides(10)), dark, at[1], bones=1)
    put(body, box(0.3, 0.32, 0.14, bevel(0.06)), accent, at[1] + (0, 0.2, -0.27), bones=1)
    put(body, box(0.58, 0.42, 0.46, bevel(0.16)), shell, at[2] + (0, 0.18, 0), bones=2)
    put(body, box(0.48, 0.28, 0.12, bevel(0.055)), dark, at[2] + (0, 0.17, 0.2), bones=2)
    for x in (-0.31, 0.31):
        put(body, lathe([(0.001, -0.04), (0.1, -0.03), (0.1, 0.03), (0.001, 0.04)], sides(12)), accent, at[2] + (x, 0.18, 0), rotation(z=90), bones=2)
    put(body, lathe([(0.02, 0), (0.014, 0.2)], sides(6)), dark, at[11] + (0, 0.02, 0), bones=11)
    put(glow, ball(0.055, sides(10)), (1, 0.45, 0.2, 1), at[11] + (0, 0.25, 0), bones=11)
    for x in (-0.11, 0.11):
        put(glow, ball(0.062, sides(10)), (0.35, 0.95, 1, 1), at[2] + (x, 0.18, 0.25), None, (1, 1.25, 0.5), bones=2)
    put(glow, ball(0.05, sides(10)), (0.35, 0.95, 1, 1), at[1] + (0, 0.22, 0.24), None, (1, 1, 0.5), bones=1)
    for top, bottom in ((3, 4), (5, 6)):
        put(body, ball(0.115, sides(12)), accent, at[top], bones=top)
        limb(top, bottom, 0.075, 0.085, dark)
        put(body, ball(0.1, sides(12)), shell, at[bottom] + (0, -0.2, 0), bones=bottom)
    for top, bottom in ((7, 8), (9, 10)):
        limb(top, bottom, 0.1, 0.1, dark)
        put(body, box(0.2, 0.16, 0.34, bevel(0.07)), shell, at[bottom] + (0, -0.3, 0.05), bones=bottom)
        put(body, box(0.205, 0.05, 0.345, bevel(0.02)), accent, at[bottom] + (0, -0.355, 0.05), bones=bottom)

    def cycle(length, count, fn):
        return [(length * i / count, quat(**fn(2 * math.pi * i / count))) for i in range(count + 1)]

    def rise(length, count, fn):
        return [(length * i / count, (0, 0.78 + fn(2 * math.pi * i / count), 0)) for i in range(count + 1)]

    def gait(length, leg, knee, arm, elbow, lean, bob, sway):
        k = 16
        tracks = {
            'hips': {'translation': rise(length, k, lambda a: bob * (math.cos(2 * a) - 1) * 0.5), 'rotation': cycle(length, k, lambda a: dict(x=lean, y=sway * math.sin(a), z=sway * 0.4 * math.cos(a)))},
            'chest': {'rotation': cycle(length, k, lambda a: dict(x=lean * 0.4, y=-sway * 1.8 * math.sin(a)))},
            'head': {'rotation': cycle(length, k, lambda a: dict(x=-lean * 1.2, y=sway * math.sin(a), z=sway * 0.3 * math.cos(a)))},
            'aerial': {'rotation': cycle(length, k, lambda a: dict(x=-10 * math.sin(2 * a + 1) - lean))},
        }
        for side, phase in (('l', 0), ('r', math.pi)):
            tracks['leg.' + side] = {'rotation': cycle(length, k, lambda a, p=phase: dict(x=-leg * math.sin(a + p) - lean))}
            tracks['foot.' + side] = {'rotation': cycle(length, k, lambda a, p=phase: dict(x=knee * max(0, math.sin(a + p + 1.9)) ** 1.3 + 4))}
            tracks['arm.' + side] = {'rotation': cycle(length, k, lambda a, p=phase: dict(x=arm * math.sin(a + p), z=(7 if side == 'l' else -7)))}
            tracks['hand.' + side] = {'rotation': cycle(length, k, lambda a, p=phase: dict(x=-elbow - elbow * 0.4 * math.sin(a + p)))}
        return tracks

    def rest(length, extra=None):
        tracks = {
            'hips': {'translation': rise(length, 12, lambda a: 0.012 * math.sin(a) - 0.012)},
            'chest': {'rotation': cycle(length, 12, lambda a: dict(x=1.5 * math.sin(a)))},
            'head': {'rotation': cycle(length, 12, lambda a: dict(x=-2 * math.sin(a + 0.6), y=7 * math.sin(a)))},
            'aerial': {'rotation': cycle(length, 12, lambda a: dict(x=5 * math.sin(2 * a), z=5 * math.cos(a)))},
            'arm.l': {'rotation': cycle(length, 12, lambda a: dict(x=3 * math.sin(a), z=9 + 2 * math.sin(a)))},
            'arm.r': {'rotation': cycle(length, 12, lambda a: dict(x=3 * math.sin(a), z=-9 - 2 * math.sin(a)))},
            'hand.l': {'rotation': cycle(length, 12, lambda a: dict(x=-14))},
            'hand.r': {'rotation': cycle(length, 12, lambda a: dict(x=-14))},
        }
        tracks.update(extra or {})
        return tracks

    still = lambda length, **v: {'rotation': [(0, quat(**v)), (length, quat(**v))]}
    air = {'hips': still(0.6, x=8), 'chest': still(0.6, x=-6), 'head': still(0.6, x=-8), 'arm.l': still(0.6, x=-40, z=55), 'arm.r': still(0.6, x=-40, z=-55), 'hand.l': still(0.6, x=-30), 'hand.r': still(0.6, x=-30),
           'leg.l': still(0.6, x=-45), 'foot.l': still(0.6, x=60), 'leg.r': still(0.6, x=12), 'foot.r': still(0.6, x=38), 'aerial': still(0.6, x=20)}
    wave = rest(1.6, {'arm.r': {'rotation': cycle(1.6, 16, lambda a: dict(x=-8, z=-150 - 8 * math.sin(2 * a)))}, 'hand.r': {'rotation': cycle(1.6, 16, lambda a: dict(z=-18 * math.sin(2 * a) - 10))}, 'head': {'rotation': cycle(1.6, 16, lambda a: dict(z=6 * math.sin(a), y=-8))}})
    dance = gait(0.96, 12, 35, 50, 60, 0, 0.1, 16)
    # A walk that goes somewhere: the hips travel forward, for root motion.
    stride = gait(0.86, 32, 50, 28, 16, 3, 0.05, 7)
    stride['hips']['translation'] = [(t, (x, y, 1.3 * t / 0.86)) for t, (x, y, _) in stride['hips']['translation']]
    walk = gait(0.86, 32, 50, 28, 16, 3, 0.05, 7)
    # Backward: the walk played the other way.
    back = {bone: {kind: [(0.86 - t, v) for t, v in reversed(keys)] for kind, keys in track.items()} for bone, track in walk.items()}

    def sidestep(length, way):
        # Steps to its left (way 1) or right (-1): the leading leg out and lifted, the other following it in.
        lead, follow = ('l', 'r') if way > 0 else ('r', 'l')
        k = 16
        tracks = rest(length, {
            'hips': {'translation': rise(length, k, lambda a: 0.035 * (math.cos(2 * a) - 1) * 0.5), 'rotation': cycle(length, k, lambda a: dict(z=way * 3 * math.sin(a)))},
            'chest': {'rotation': cycle(length, k, lambda a: dict(x=2, z=-way * 4 * math.sin(a)))},
            'head': {'rotation': cycle(length, k, lambda a: dict(z=way * 2 * math.sin(a), y=way * 10))},
        })
        tracks['leg.' + lead] = {'rotation': cycle(length, k, lambda a: dict(z=way * 22 * max(0, math.sin(a))))}
        tracks['foot.' + lead] = {'rotation': cycle(length, k, lambda a: dict(x=30 * max(0, math.sin(a + 0.5)) + 4))}
        tracks['leg.' + follow] = {'rotation': cycle(length, k, lambda a: dict(z=way * 14 * max(0, math.sin(a - 1.4))))}
        tracks['foot.' + follow] = {'rotation': cycle(length, k, lambda a: dict(x=22 * max(0, math.sin(a - 0.9)) + 4))}
        return tracks

    save('robot-far' if far else 'robot', [(body, matter()), (glow, matter(glow=True))], bones, {
        'idle': rest(2.6), 'walk': walk, 'run': gait(0.56, 50, 82, 52, 42, 12, 0.08, 10), 'jump': air, 'wave': wave, 'dance': dance, 'stride': stride,
        'back': back, 'left': sidestep(0.86, 1), 'right': sidestep(0.86, -1)})


# --- Morph targets: shapes a mesh's vertices are moved toward by weights ---

def save_shapes(name, prims, shapes, animations=None, images=None):
    """prims: (places, normals, colours, triangles, material[, uvs]); colours may be None. shapes: name -> list, for
    each prim, of moved places (or None: it doesn't move). animations: name -> list of (time, {shape: weight}).
    images: JPEG or PNG files' bytes, texture k being image k, for materials to name. One node, its mesh's weights."""
    w = Writer()
    names = list(shapes)
    rest_normals = [(lambda q: q / np.maximum(np.linalg.norm(q, axis=1, keepdims=True), 1e-9))(np.array(p[1], np.float32)) for p in prims]
    primitives, materials = [], []
    for k, (pl, nr, co, tr, material, *uv) in enumerate(prims):
        rest = np.array(pl, np.float32)
        attributes = {
            'POSITION': w.put(rest, 'VEC3', 5126, 34962, True),
            'NORMAL': w.put(rest_normals[k], 'VEC3', 5126, 34962),
        }
        if co is not None:
            attributes['COLOR_0'] = w.put((np.clip(np.array(co), 0, 1) * 255 + 0.5).astype(np.uint8), 'VEC4', 5121, 34962, 'unit')
        if uv:
            attributes['TEXCOORD_0'] = w.put(np.array(uv[0], np.float32), 'VEC2', 5126, 34962)
        targets = []
        for shape in names:
            moved = shapes[shape][k]
            if moved is None:
                dp = np.zeros_like(rest)
                dn = np.zeros_like(rest)
            else:
                moved = np.array(moved, np.float32)
                dp = moved - rest
                n = np.array(smooth(moved.tolist(), tr, True), np.float32)
                n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
                dn = (n - rest_normals[k]).astype(np.float32)
            dp[np.abs(dp).max(1) < 3e-5] = 0
            dn[np.abs(dn).max(1) < 4e-3] = 0
            targets.append({'POSITION': w.sparse(dp, True), 'NORMAL': w.sparse(dn)})
        index = w.put(np.array(tr, np.uint16).reshape(-1), 'SCALAR', 5123, 34963)
        primitives.append({'attributes': attributes, 'indices': index, 'material': len(materials), 'targets': targets})
        materials.append(material)
    doc = {'asset': {'version': '2.0', 'generator': 'Nexgen make_models.py'}, 'scene': 0, 'scenes': [{'nodes': [0]}],
           'meshes': [{'name': name, 'primitives': primitives, 'weights': [0.0] * len(names), 'extras': {'targetNames': names}}],
           'materials': materials, 'nodes': [{'name': name, 'mesh': 0}]}
    if animations:
        doc['animations'] = []
        for title, keys in animations.items():
            times = w.put(np.array([t for t, _ in keys], np.float32), 'SCALAR', 5126, None, True)
            values = w.put(np.array([[v.get(n, 0.0) for n in names] for _, v in keys], np.float32).reshape(-1), 'SCALAR', 5126)
            doc['animations'].append({'name': title, 'samplers': [{'input': times, 'output': values, 'interpolation': 'LINEAR'}],
                                      'channels': [{'sampler': 0, 'target': {'node': 0, 'path': 'weights'}}]})
    if images:
        doc['images'], doc['textures'] = [], []
        for raw in images:
            w.data += b'\0' * (-len(w.data) % 4)
            w.views.append({'buffer': 0, 'byteOffset': len(w.data), 'byteLength': len(raw)})
            w.data += raw
            doc['images'].append({'bufferView': len(w.views) - 1, 'mimeType': 'image/png' if raw[:4] == b'\x89PNG' else 'image/jpeg'})
            doc['textures'].append({'source': len(doc['images']) - 1})
    w.data += b'\0' * (-len(w.data) % 4)
    doc['buffers'] = [{'byteLength': len(w.data)}]
    doc['bufferViews'], doc['accessors'] = w.views, w.accessors
    text = json.dumps(doc, separators=(',', ':')).encode()
    text += b' ' * (-len(text) % 4)
    path = os.path.join(MEDIA, name + '.glb')
    with open(path, 'wb') as f:
        f.write(struct.pack('<III', 0x46546C67, 2, 28 + len(text) + len(w.data)))
        f.write(struct.pack('<II', len(text), 0x4E4F534A) + text)
        f.write(struct.pack('<II', len(w.data), 0x004E4942) + w.data)
    print(name, sum(len(q[0]) for q in prims), 'vertices', len(names), 'shapes', os.path.getsize(path), 'bytes')


def blob():
    """A soft ball and the shapes the Morphs screen mixes."""
    p, _, t = ball(1, 64)
    q = np.array(p, float)
    n = q / np.maximum(np.linalg.norm(q, axis=1, keepdims=True), 1e-9)
    y = q[:, 1]
    colours = [(0.35 + 0.3 * (v + 1) / 2, 0.75, 0.85 - 0.25 * (v + 1) / 2, 1) for v in y]
    squash = q * np.array([1.35, 0.55, 1.35])
    stretch = q * np.array([0.75, 1.6, 0.75])
    a = y * 1.2
    twist = np.stack([q[:, 0] * np.cos(a) - q[:, 2] * np.sin(a), y, q[:, 0] * np.sin(a) + q[:, 2] * np.cos(a)], 1)
    spikes = q + n * (0.35 * np.maximum(np.sin(np.arctan2(q[:, 2], q[:, 0]) * 6) * np.sin(np.arccos(np.clip(n[:, 1], -1, 1)) * 5), 0) ** 3)[:, None]
    dent = q - n * (0.45 * np.exp(-((n[:, 2] - 1) ** 2) / 0.08))[:, None]
    lean = q + np.stack([0.5 * (y + 1) ** 2 / 4, np.zeros_like(y), np.zeros_like(y)], 1)
    shapes = {name: [m.tolist()] for name, m in (('squash', squash), ('stretch', stretch), ('twist', twist), ('spikes', spikes), ('dent', dent), ('lean', lean))}
    n_rest = smooth(p, t, True)
    save_shapes('blob', [(p, n_rest, colours, t, {'pbrMetallicRoughness': {'baseColorFactor': [1, 1, 1, 1], 'metallicFactor': 0, 'roughnessFactor': 0.35}})], shapes, {
        'wobble': [(0, {}), (0.25, {'squash': 0.8}), (0.55, {'stretch': 0.7}), (0.8, {'squash': 0.25}), (1.0, {})]})


SCANS = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'NexgenRedux-Media', 'source')


class FbxNode:
    def __init__(self, name, props, kids):
        self.name, self.props, self.kids = name, props, kids

    def find(self, name):
        return next((k for k in self.kids if k.name == name), None)


def read_fbx(path):
    """A binary FBX file's nodes: name, properties (arrays as numpy), children."""
    import zlib
    with open(path, 'rb') as f:
        data = f.read()
    assert data[:20] == b'Kaydara FBX Binary  ', path
    wide = struct.unpack_from('<I', data, 23)[0] >= 7500
    head, head_size = ('<QQQ', 24) if wide else ('<III', 12)
    arrays = {'f': '<f4', 'd': '<f8', 'l': '<i8', 'i': '<i4', 'b': '<i1'}
    plain = {'Y': '<h', 'C': '<?', 'I': '<i', 'F': '<f', 'D': '<d', 'L': '<q'}

    def node(at):
        end, count, _ = struct.unpack_from(head, data, at)
        if end == 0:
            return None
        n = data[at + head_size]
        name = data[at + head_size + 1:at + head_size + 1 + n].decode('latin1')
        p = at + head_size + 1 + n
        props = []
        for _ in range(count):
            kind = chr(data[p])
            p += 1
            if kind in arrays:
                length, packed, size = struct.unpack_from('<III', data, p)
                raw = data[p + 12:p + 12 + size]
                p += 12 + size
                props.append(np.frombuffer(zlib.decompress(raw) if packed else raw, arrays[kind], length).copy())
            elif kind in 'SR':
                length = struct.unpack_from('<I', data, p)[0]
                raw = data[p + 4:p + 4 + length]
                p += 4 + length
                props.append(raw.decode('utf-8', 'replace').split('\x00')[0] if kind == 'S' else raw)
            else:
                props.append(struct.unpack_from(plain[kind], data, p)[0])
                p += struct.calcsize(plain[kind])
        kids = []
        while p < end:
            kid = node(p)
            if kid is None:
                break
            kids.append(kid)
            p = kid.end
        result = FbxNode(name, props, kids)
        result.end = end
        return result
    top, at = [], 27
    while at < len(data) - head_size:
        kid = node(at)
        if kid is None:
            break
        top.append(kid)
        at = kid.end
    return FbxNode('', [], top)


def rocketbox_face():
    """A face from Microsoft's Rocketbox people (MIT): Female_Adult_07's head and neck, with her eyes, teeth, tongue,
    hair and the 52 shapes capture apps name (ARKit's), made for Rocketbox by Fang Ma and Matias Volonte. Metres; she
    faces +z, her left is +x."""
    import io
    from PIL import Image, ImageFilter
    source = os.path.join(SCANS, 'rocketbox-female-adult-07')
    objects = read_fbx(os.path.join(source, 'Female_Adult_07_facial.fbx')).find('Objects')
    mesh = next(k for k in objects.kids if k.name == 'Geometry' and k.props[2] == 'Mesh')
    corners = mesh.find('Vertices').props[0].reshape(-1, 3)
    polygon = mesh.find('PolygonVertexIndex').props[0]
    point = np.where(polygon < 0, ~polygon, polygon)
    assert (np.nonzero(polygon < 0)[0] % 3 == 2).all(), 'triangles only'
    layer = mesh.find('LayerElementUV')
    uv_at = layer.find('UVIndex').props[0]
    uvs = layer.find('UV').props[0].reshape(-1, 2)
    material_of = mesh.find('LayerElementMaterial').find('Materials').props[0]
    # Its file is 3ds Max's: centimetres, z up, facing -y.
    place = lambda v: np.stack([v[..., 0], v[..., 2], -v[..., 1]], -1) * 0.01

    # Her head (1), the cards of her hair, brows and lashes (2), and of her body (0) only the neck, to 1.36 m up.
    tris = point.reshape(-1, 3)
    keep = (material_of != 0) | (corners[tris][:, :, 2].min(1) > 136)
    shapes_in = {}
    for k in objects.kids:
        if k.name == 'Geometry' and k.props[2] == 'Shape' and k.props[1].split('::')[-1].startswith('AK_'):
            delta = np.zeros_like(corners)
            delta[k.find('Indexes').props[0]] = k.find('Vertices').props[0].reshape(-1, 3)
            delta[np.abs(delta).max(1) < 0.002] = 0
            words = k.props[1].split('::')[-1].split('_', 2)[2]
            name = words[0].lower() + words[1:]
            for side, tag in (('Left', '_L'), ('Right', '_R')):
                if name.endswith(side):
                    name = name[:-len(side)] + tag
            shapes_in[name] = delta
    assert len(shapes_in) == 52, len(shapes_in)

    # Where her eyes are (what turns when she looks in), to set her up as the other faces were: eyes 18 mm up.
    eyes = place(corners[np.abs(shapes_in['eyeLookIn_L']).max(1) > 0.05].mean(0) / 2 + corners[np.abs(shapes_in['eyeLookIn_R']).max(1) > 0.05].mean(0) / 2)
    head_points = np.unique(tris[material_of == 1])
    nose = place(corners[head_points])[:, 2].max()
    shift = np.array([-eyes[0], 0.018 - eyes[1], 0.1 - nose])

    # Her eyes apart from her head (what turns as she looks), to be lit as eyes; the same pictures.
    turning = np.zeros(len(corners), bool)
    for name in ('eyeLookIn_L', 'eyeLookIn_R'):
        turning |= np.abs(shapes_in[name]).max(1) > 0.05
    eyeball = (material_of == 1) & turning[tris].all(1)
    prims_at, prims = [], []
    for material, also in ((1, ~eyeball), (0, True), (2, True), (1, eyeball)):
        faces = np.nonzero(keep & (material_of == material) & also)[0]
        corner_ids = (faces[:, None] * 3 + np.arange(3)).reshape(-1)
        key = point[corner_ids].astype(np.int64) * (len(uvs) + 1) + uv_at[corner_ids]
        unique, first, index = np.unique(key, return_index=True, return_inverse=True)
        at = point[corner_ids[first]]
        uv = uvs[uv_at[corner_ids[first]]] * [1, -1] + [0, 1]     # its uvs run from the bottom; glTF's from the top
        prims_at.append((at, uv, index.reshape(-1, 3).tolist(), None))

    # Her tear lines: along each lower lid's inner rim, from the inner corner out, a thin wet film up onto the eye, as
    # glassy as tears; made of the rim's own points, moved onto her eye, so it moves as her lids do. Each eye is a ball.
    rims = [[4032, 4053, 4051, 4052, 4045, 4046, 4044, 4039], [3535, 3543, 3542, 3591, 3540, 3541, 3539, 3537]]
    ball = np.unique(tris[eyeball])
    tear_at, tear_to, tear_tris = [], [], []
    for rim in rims:
        side = np.sign(corners[rim[0], 0])
        p = corners[ball[corners[ball][:, 0] * side > 0]]
        fit = np.linalg.lstsq(np.c_[2 * p, np.ones(len(p))], (p ** 2).sum(1), rcond=None)[0]
        centre, first = fit[:3], len(tear_at)
        radius = np.sqrt(fit[3] + centre @ centre)
        for k, v in enumerate(rim):
            out = (corners[v] - centre) / np.linalg.norm(corners[v] - centre)
            up = np.array([0, 0, 1.0]) - out * out[2]      # z is up in its file
            up /= np.linalg.norm(up)
            rise = 0 if k in (0, len(rim) - 1) else 0.05   # centimetres: half a millimetre, none at the corners
            for along, lift in ((-0.015, 0.003), (rise, 0.006)):
                way = out + up * (along / radius)
                tear_at.append(v)
                tear_to.append(centre + way / np.linalg.norm(way) * (radius + lift) - corners[v])
        for k in range(len(rim) - 1):
            a = first + 2 * k
            for tri in ([a, a + 2, a + 1], [a + 1, a + 2, a + 3]):
                q = np.array(tear_to)[tri] + corners[np.array(tear_at)[tri]]
                facing = np.cross(q[1] - q[0], q[2] - q[0]) @ (q.mean(0) - centre)
                tear_tris.append(tri if facing > 0 else [tri[0], tri[2], tri[1]])
    prims_at.append((np.array(tear_at), np.zeros((len(tear_at), 2)), tear_tris, np.array(tear_to)))
    # Where the pink of her eyes' inner corners goes in her picture (her face's picture is the same both sides).
    corner_uv = dict(zip(prims_at[0][0].tolist(), prims_at[0][1].tolist()))
    caruncle = np.mean([corner_uv[v] for v in (4032, 4053, 4055)], 0)

    def places(at, delta=None, moved=None):
        v = corners[at] if delta is None else corners[at] + delta[at]
        return (place(v if moved is None else v + moved) + shift).tolist()

    def pink(size):
        # How much of each pixel of a picture so big is the pink inside her eyes' inner corners (their caruncles).
        y, x = (np.mgrid[0:size, 0:size] + 0.5) / size
        spot = lambda u: np.exp(-((x - u) / 0.0026) ** 2 - ((y - caruncle[1]) / 0.0042) ** 2)
        return 0.85 * np.maximum(spot(caruncle[0]), spot(1 - caruncle[0]))

    def roughness(name, colour=None):
        spec = np.asarray(Image.open(os.path.join(source, name)).convert('L')) / 255.0
        rough = np.clip(0.85 - 0.9 * spec, 0.15, 0.9)
        if colour:
            rough += (0.25 - rough) * pink(rough.shape[0])     # wet
        hair = np.zeros_like(rough)
        if colour:
            # Where her picture is hair, in red, which glTF leaves unused: brown and darker than her skin, and not her
            # nostrils, lips or eyes.
            c = np.asarray(Image.open(os.path.join(source, colour)).convert('RGB')).astype(np.float32)
            light = c.mean(2)
            brown = (c[..., 0] > c[..., 2] + 12) & (c[..., 0] >= c[..., 1])
            hair = np.clip((125 - light) / 35, 0, 1) * brown
            v, u = np.mgrid[0:hair.shape[0], 0:hair.shape[1]] / hair.shape[0]
            hair[(u > 0.36) & (u < 0.64) & (v > 0.262) & (v < 0.5)] = 0
            hair[(np.abs(np.abs(u - 0.5) - 0.25) < 0.045) & (v > 0.29) & (v < 0.43)] = 0   # her ears
            hair[v > 0.62] *= (u[v > 0.62] > 0.45)   # below her neck only the bun, not her eyes' corner
            hair = Image.fromarray((hair * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.5))
            hair = np.asarray(hair.resize(rough.shape[::-1], Image.BILINEAR)) / 255.0
        out = io.BytesIO()
        Image.fromarray((np.stack([hair, rough, np.zeros_like(rough)], 2) * 255 + 0.5).astype(np.uint8)).save(out, 'JPEG', quality=90)
        return out.getvalue()

    def normal_map(name):
        # Green turned over, as the uvs are.
        r, g, b = Image.open(os.path.join(source, name)).convert('RGB').split()
        out = io.BytesIO()
        Image.merge('RGB', (r, g.point(lambda v: 255 - v), b)).save(out, 'JPEG', quality=92)
        return out.getvalue()

    raw = lambda name: open(os.path.join(source, name), 'rb').read()

    # Both eyes share one place in her picture, the iris in its middle (17 of its 1024 pixels across, from the middle).
    eye_uv = prims_at[3][1]
    iris = [*eye_uv.mean(0).tolist(), 17 / 1024]

    def head_colour():
        # The highlight painted in each iris goes: the shader puts a real one where the light is.
        picture = np.asarray(Image.open(os.path.join(source, 'f007_head_color.jpg')).convert('RGB')).astype(np.float32)
        y, x = np.mgrid[0:picture.shape[0], 0:picture.shape[1]]
        far = np.hypot(x + 0.5 - iris[0] * picture.shape[1], y + 0.5 - iris[1] * picture.shape[0]) / (iris[2] * picture.shape[1])
        inside = (far > 0.4) & (far < 0.95)
        bright = inside & (picture.mean(2) > np.percentile(picture[inside].mean(1), 75) * 1.25)
        picture[bright] = np.median(picture[inside & ~bright], 0)
        amount = pink(picture.shape[0])[..., None]
        picture += (np.array([214.0, 132, 128]) - picture) * amount
        out = io.BytesIO()
        Image.fromarray(picture.clip(0, 255).astype(np.uint8)).save(out, 'JPEG', quality=92)
        return out.getvalue()

    def wrinkles(size=1024):
        # How deep each groove is, in three areas the shader deepens as their shapes are made: across her forehead as
        # her brows lift (green), between her brows and over her nose as she frowns (blue), and fanning from the outer
        # corners of her eyes and under them as she squints or smiles (alpha). Red, the light that reaches her, is all.
        v, u = (np.mgrid[0:size, 0:size] + 0.5) / size
        groove = lambda d, w: np.exp(-(d / w) ** 2)
        band = lambda x, a, b, soft: np.clip((x - a) / soft, 0, 1) * np.clip((b - x) / soft, 0, 1)
        rng = np.random.default_rng(3)
        forehead = np.zeros_like(u)
        for k, at in enumerate((0.172, 0.188, 0.203, 0.218)):
            line = at + 0.35 * (u - 0.5) ** 2 + 0.0015 * np.sin(u * 90 + k * 1.7)
            reach = 0.075 + 0.02 * rng.random()
            broken = np.clip(0.9 + 0.45 * np.sin(u * (45 + 11 * k) + 2.3 * k), 0, 1)   # in pieces, as they are
            forehead = np.maximum(forehead, groove(v - line, 0.0028) * broken * band(np.abs(u - 0.5 + 0.004 * k), -1, reach, 0.03))
        forehead *= band(v, 0.155, 0.232, 0.008)
        frown = np.zeros_like(u)
        for side in (-1, 1):
            frown = np.maximum(frown, groove(u - 0.5 - side * (0.012 + 1.6 * (0.272 - v) ** 2), 0.0028) * band(v, 0.24, 0.274, 0.012))
        frown = np.maximum(frown, 0.6 * groove(v - 0.292, 0.0028) * band(u, 0.488, 0.512, 0.006))
        squint = np.zeros_like(u)
        for side, corner in ((-1, 0.405), (1, 0.597)):
            du, dv = (u - corner) * side, v - 0.284
            r, angle = np.hypot(du, dv), np.arctan2(dv, du)
            for k, aim in enumerate((-0.3, 0.0, 0.3, 0.6)):
                squint = np.maximum(squint, 0.7 * groove(r * (angle - aim), 0.0034) * band(r, 0.006, 0.045 - 0.006 * abs(k - 1.5), 0.01) * (du > 0))
            under = (u - (0.444 if side < 0 else 0.556)) / 0.04
            squint = np.maximum(squint, 0.8 * groove(v - 0.305 - 0.012 * under ** 2, 0.0025) * band(np.abs(under), -1, 0.9, 0.3))
        out = io.BytesIO()
        Image.fromarray((np.stack([np.ones_like(u), forehead, frown, squint], 2) * 255 + 0.5).astype(np.uint8), 'RGBA').save(out, 'PNG', optimize=True)
        return out.getvalue()

    images = [head_colour(), normal_map('f007_head_normal.jpg'), roughness('f007_head_specular.jpg', 'f007_head_color.jpg'),
              raw('f007_body_color.jpg'), normal_map('f007_body_normal.jpg'), roughness('f007_body_specular.jpg'),
              raw('f007_opacity_color.png'), wrinkles()]
    textured = lambda name, colour, normal, rough, **more: dict({'name': name, 'pbrMetallicRoughness': {
        'baseColorFactor': [1, 1, 1, 1], 'baseColorTexture': {'index': colour}, 'metallicFactor': 1, 'roughnessFactor': 1,
        'metallicRoughnessTexture': {'index': rough}}, 'normalTexture': {'index': normal, 'scale': 1}}, **more)
    creases = [['browInnerUp', 'browOuterUp_L', 'browOuterUp_R'], ['browDown_L', 'browDown_R', 'noseSneer_L', 'noseSneer_R'],
               ['eyeSquint_L', 'eyeSquint_R', 'cheekSquint_L', 'cheekSquint_R', 'mouthSmile_L', 'mouthSmile_R']]
    materials = [textured('skin', 0, 1, 2, occlusionTexture={'index': 7}, extras={'hair': 'red', 'wrinkles': creases}), textured('skin neck', 3, 4, 5),
                 {'name': 'hair', 'alphaMode': 'BLEND', 'doubleSided': True,
                  'pbrMetallicRoughness': {'baseColorFactor': [1, 1, 1, 1], 'baseColorTexture': {'index': 6}, 'metallicFactor': 0, 'roughnessFactor': 0.6}},
                 textured('eye', 0, 1, 2, extras={'iris': [round(v, 5) for v in iris]}),
                 {'name': 'tear', 'alphaMode': 'BLEND',
                  'pbrMetallicRoughness': {'baseColorFactor': [1, 0.9, 0.88, 0.4], 'metallicFactor': 0, 'roughnessFactor': 0.06}}]
    for (at, uv, tr, moved), material in zip(prims_at, materials):
        rest = places(at, None, moved)
        prims.append((rest, smooth(rest, tr, True), None, tr, material, uv.tolist()))
    shapes = {name: [places(at, delta, moved) if np.abs(delta[at]).max() > 0 else None for at, _, _, moved in prims_at]
              for name, delta in sorted(shapes_in.items())}
    smile = {'mouthSmile_L': 0.9, 'mouthSmile_R': 0.9, 'cheekSquint_L': 0.5, 'cheekSquint_R': 0.5, 'eyeSquint_L': 0.3, 'eyeSquint_R': 0.3}
    surprise = {'jawOpen': 0.55, 'browInnerUp': 1, 'browOuterUp_L': 1, 'browOuterUp_R': 1, 'eyeWide_L': 1, 'eyeWide_R': 1, 'mouthFunnel': 0.3}
    angry = {'browDown_L': 1, 'browDown_R': 1, 'noseSneer_L': 0.6, 'noseSneer_R': 0.6, 'mouthFrown_L': 0.5, 'mouthFrown_R': 0.5, 'eyeSquint_L': 0.5, 'eyeSquint_R': 0.5, 'jawForward': 0.4}
    sad = {'browInnerUp': 0.9, 'mouthFrown_L': 0.8, 'mouthFrown_R': 0.8, 'eyeLookDown_L': 0.4, 'eyeLookDown_R': 0.4}
    kiss = {'mouthPucker': 1, 'eyeBlink_L': 0.7, 'eyeBlink_R': 0.7, 'browInnerUp': 0.3}
    wink = dict(smile, eyeBlink_R=1.0, mouthSmile_R=1.0)
    cheeky = {'jawOpen': 0.35, 'tongueOut': 1, 'eyeSquint_L': 0.4, 'eyeSquint_R': 0.4, 'browOuterUp_L': 0.5}
    # One brow up, the other down, the eye under it narrowed: doubt.
    raised = {'browOuterUp_R': 1.6, 'browInnerUp': 0.35, 'eyeWide_R': 0.45, 'browDown_L': 0.85, 'eyeSquint_L': 0.55, 'cheekSquint_L': 0.2,
              'mouthPress_L': 0.35, 'mouthPress_R': 0.35, 'mouthRight': 0.2}
    keys = [(0, {}), (0.8, smile), (1.6, smile), (2.2, surprise), (3.0, surprise), (3.6, angry), (4.4, angry), (5.0, sad), (5.8, sad),
            (6.4, kiss), (7.0, kiss), (7.5, wink), (8.1, wink), (8.7, cheeky), (9.3, cheeky), (9.9, raised), (11.1, raised), (11.7, {})]
    save_shapes('face', prims, shapes, {'expressions': keys}, images)


def main():
    rng = np.random.default_rng(7)
    for name, make in (('pine', pine), ('oak', oak), ('bush', bush), ('rock', rock), ('mushroom', mushroom)):
        save(name, [(make(rng), matter())])
    save('crystal', [(crystal(rng), matter(glow=True))])
    save('house', house())
    save('lantern', lantern())
    save('well', [(well(), matter(two_sided=True))])
    save('skimmer', skimmer())
    save('gate', gate())
    save('boat', boat())
    save('campfire', [(campfire(), matter())])
    robot()
    robot(far=True)
    mannequin()
    save('grass', [(grass(np.random.default_rng(11)), matter(two_sided=True))])
    blob()
    rocketbox_face()


if __name__ == '__main__':
    import sys
    if len(sys.argv) > 1:
        for wanted in sys.argv[1:]:
            globals()[wanted.replace('-', '_')]()
    else:
        main()
