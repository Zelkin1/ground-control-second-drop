import glob, os, struct, sys


class Reader:
    def __init__(self, data):
        self.data = data
        self.pos = 0

    def take(self, n):
        if self.pos + n > len(self.data):
            raise EOFError(f"read {n} at {self.pos:#x} past {len(self.data):#x}")
        chunk = self.data[self.pos:self.pos + n]
        self.pos += n
        return chunk

    def u8(self):
        return self.take(1)[0]

    def u16(self):
        return struct.unpack("<H", self.take(2))[0]

    def u32(self):
        return struct.unpack("<I", self.take(4))[0]

    def vec3(self):
        return struct.unpack("<3f", self.take(12))

    def string(self):
        out = bytearray()
        while len(out) < 255:
            c = self.u8()
            if c == 0:
                break
            out.append(c)
        return out.decode("latin-1")

    def count(self, limit=100000):
        n = self.u32()
        if n > limit:
            raise ValueError(f"count {n} at {self.pos - 4:#x}")
        return n


def read_material(r):
    r.take(36 + 20 + 1 + 8 + 1)
    return r.string()


def read_shadow(r):
    r.take(1 + 4)
    r.take(4 * r.count())
    vertices = [r.vec3() for _ in range(r.count())]
    [r.vec3() for _ in range(r.count())]
    r.take(r.count())
    return len(vertices)


def read_item58(r):
    for _ in range(r.count()):
        read_material(r)
    r.take(4 * r.count())
    r.take(12 + 16 + 1 + 12)


def read_surface(r, stats):
    name = r.string()
    polygons = []
    for _ in range(r.count()):
        r.take(2)
        corners = r.u8()
        r.take(8 * corners)
        polygons.append(corners)
    r.take(4 + 4 + 1 + 4)
    texture = r.string()
    r.take(4 + 36 + 20 + 4)
    stats["surfaces"].append((name, texture, len(polygons), sum(c - 2 for c in polygons)))


def read_mesh(r, stats):
    r.take(12 + 4)
    for _ in range(r.count()):
        read_surface(r, stats)
    vertices = [r.vec3() for _ in range(r.count())]
    [r.vec3() for _ in range(r.count())]
    r.take(8 * r.count())
    [r.vec3() for _ in range(r.count())]
    stats["vertices"] += len(vertices)
    stats["points"].extend(vertices)


def read_lod(r, stats):
    r.take(8)
    for _ in range(r.count()):
        read_mesh(r, stats)
        stats["meshes"] += 1
    if r.u8():
        read_mesh(r, stats)
        stats["meshes"] += 1


def read_part(r):
    r.take(4 + 4 + 28 + 1 + 1 + 1 + 4 + 4 + 36)
    for _ in range(r.count()):
        r.string()
    r.take(12 * r.count())


def read_x24(r):
    r.take(12 + 12 + 4 + 4)
    if r.u8():
        read_shadow(r)


def read_model_data(r, stats):
    r.take(7 + 1 + 4 + 4)
    r.string()
    r.string()
    r.take(60)
    if r.u8():
        stats["shadow_vertices"] += read_shadow(r)
    lod_count = r.count()
    stats["lods"] = max(stats["lods"], lod_count)
    for lod_index in range(lod_count):
        if lod_index == 0:
            read_lod(r, stats)
        else:
            read_lod(r, {"surfaces": [], "vertices": 0, "points": [], "meshes": 0})
    for _ in range(r.count()):
        read_part(r)
    r.take(12 * r.count())
    for _ in range(r.count()):
        read_item58(r)
    for _ in range(r.count()):
        read_material(r)
    for _ in range(r.count()):
        read_x24(r)


def read_node(r, stats, depth=0):
    r.take(7 + 16)
    r.string()
    name = r.string()
    r.string()
    r.take(48)
    stats["nodes"] += 1
    for _ in range(r.count()):
        read_model_data(r, stats)
    for _ in range(r.count()):
        read_node(r, stats, depth + 1)
    for _ in range(r.count()):
        read_item58(r)
    for _ in range(r.count()):
        read_material(r)
    if r.u8():
        read_shadow(r)
    return name


def parse(path):
    data = open(path, "rb").read()
    r = Reader(data)
    stats = {"surfaces": [], "vertices": 0, "points": [], "meshes": 0, "lods": 0, "nodes": 0,
             "shadow_vertices": 0}
    read_node(r, stats)
    return stats, r.pos, len(data)


if __name__ == "__main__":
    for path in sorted(glob.glob(os.path.join(sys.argv[1], "**", "*.MOD"), recursive=True)):
        name = os.path.basename(path)[:-4]
        try:
            stats, used, size = parse(path)
        except Exception as error:
            print(f"{name:26s} FAILED {error}")
            continue
        triangles = sum(s[3] for s in stats["surfaces"])
        polygons = sum(s[2] for s in stats["surfaces"])
        points = stats["points"]
        height = max(p[1] for p in points) - min(p[1] for p in points) if points else 0
        width = max(p[0] for p in points) - min(p[0] for p in points) if points else 0
        textures = sorted({s[1] for s in stats["surfaces"]})
        flag = "" if used == size else f" (used {used} of {size})"
        print(f"{name:26s} nodes {stats['nodes']:2d} lods {stats['lods']} meshes {stats['meshes']:2d} "
              f"verts {stats['vertices']:4d} polys {polygons:4d} tris {triangles:4d} "
              f"h {height:5.1f} w {width:5.1f}{flag}  {' '.join(textures)}")
