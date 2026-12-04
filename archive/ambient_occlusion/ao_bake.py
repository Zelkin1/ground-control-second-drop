import math, os, struct, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mod_parse as mp

S = os.path.dirname(os.path.abspath(__file__))
RAYS = int(os.environ.get("RAYS", "48"))
DIST = float(os.environ.get("DIST", "0.5"))
STRENGTH = float(os.environ.get("STRENGTH", "1.0"))
GROUND_FADE = float(os.environ.get("GFADE", "0.25"))
SELF = os.environ.get("SELF", "1") == "1"
GROUND = os.environ.get("GPLANE", "1") == "1"


def read_surface(r):
    r.string()
    polys = []
    for _ in range(r.count()):
        normal_index = r.u16()
        corners = r.u8()
        polys.append((normal_index, [struct.unpack("<4H", r.take(8)) for _ in range(corners)]))
    smooth = r.u32()
    has_tex = r.u32()
    r.take(1 + 4)
    tex = r.string()
    r.take(4 + 36 + 20 + 4)
    return {"polys": polys, "smooth": smooth, "tex": tex}


def read_mesh(r):
    r.take(12 + 4)
    surfaces = [read_surface(r) for _ in range(r.count())]
    pos = np.array([r.vec3() for _ in range(r.count())], np.float64).reshape(-1, 3)
    nrm = np.array([r.vec3() for _ in range(r.count())], np.float64).reshape(-1, 3)
    r.take(8 * r.count())
    [r.vec3() for _ in range(r.count())]
    return {"surfaces": surfaces, "pos": pos, "nrm": nrm}


def read_lod(r):
    r.take(8)
    meshes = [read_mesh(r) for _ in range(r.count())]
    if r.u8():
        meshes.append(read_mesh(r))
    return meshes


def read_model_data(r):
    r.take(7 + 1 + 4 + 4)
    r.string()
    r.string()
    r.take(60)
    if r.u8():
        mp.read_shadow(r)
    lods = [read_lod(r) for _ in range(r.count())]
    for _ in range(r.count()):
        mp.read_part(r)
    r.take(12 * r.count())
    for _ in range(r.count()):
        mp.read_item58(r)
    for _ in range(r.count()):
        mp.read_material(r)
    for _ in range(r.count()):
        mp.read_x24(r)
    return lods


def read_node(r):
    r.take(7 + 16)
    r.string()
    name = r.string()
    r.string()
    vecs = [r.vec3() for _ in range(4)]
    datas = [read_model_data(r) for _ in range(r.count())]
    children = [read_node(r) for _ in range(r.count())]
    for _ in range(r.count()):
        mp.read_item58(r)
    for _ in range(r.count()):
        mp.read_material(r)
    if r.u8():
        mp.read_shadow(r)
    return {"name": name, "vecs": vecs, "datas": datas, "children": children}


def mesh_triangles(mesh):
    tris = []
    for s in mesh["surfaces"]:
        for _, corners in s["polys"]:
            for i in range(1, len(corners) - 1):
                tris.append((corners[0][0], corners[i][0], corners[i + 1][0]))
    return np.array(tris, np.int64).reshape(-1, 3)


def vertex_normals(mesh):
    n = np.zeros_like(mesh["pos"])
    for s in mesh["surfaces"]:
        for pn, corners in s["polys"]:
            for c in corners:
                src = mesh["nrm"][c[1]] if s["smooth"] else mesh["nrm"][pn]
                n[c[0]] += src
    length = np.linalg.norm(n, axis=1, keepdims=True)
    return n / np.maximum(length, 1e-9)


def ray_pattern(count):
    k = np.arange(count) + 0.5
    r = np.sqrt(k / count)
    phi = k * 2.39996323
    return np.stack([r * np.cos(phi), np.sqrt(1 - r * r), r * np.sin(phi)], 1)


def bake(mesh):
    pos, tris = mesh["pos"], mesh_triangles(mesh)
    normals = vertex_normals(mesh)
    radius = np.max(np.linalg.norm(pos - pos.mean(0), axis=1))
    max_dist = DIST * radius
    a, b, c = pos[tris[:, 0]], pos[tris[:, 1]], pos[tris[:, 2]]
    e1, e2 = b - a, c - a
    pattern = ray_pattern(RAYS)
    ao = np.ones(len(pos))
    for vi in range(len(pos)):
        n = normals[vi]
        ref = np.array([1.0, 0, 0]) if abs(n[0]) < 0.9 else np.array([0, 0, 1.0])
        t1 = np.cross(n, ref); t1 /= np.linalg.norm(t1)
        t2 = np.cross(n, t1)
        dirs = pattern[:, 0:1] * t1 + pattern[:, 1:2] * n + pattern[:, 2:3] * t2
        origin = pos[vi] + n * radius * 1e-3
        p = np.cross(dirs[:, None, :], e2[None, :, :])
        det = np.einsum("rtk,tk->rt", p, e1)
        ok = np.abs(det) > 1e-12
        inv = np.where(ok, 1 / np.where(ok, det, 1), 0)
        s = origin - a
        u = np.einsum("rtk,tk->rt", p, s) * inv
        q = np.cross(s, e1)
        v = np.einsum("rk,tk->rt", dirs, q) * inv
        t = np.einsum("tk,tk->t", e2, q)[None, :] * inv
        hit = ok & (u >= 0) & (v >= 0) & (u + v <= 1) & (t > 1e-6) & (t < max_dist)
        ao[vi] = 1 - hit.any(1).mean()
    return ao, normals


SKIP = ("damage", "wreck", "muzzle")


def collect(node, offset, out, depth=0):
    base = offset + np.array(node["vecs"][2])
    data = next((d for d in node["datas"] if d), None)
    if data:
        mesh = data[0][0]
        texs = " ".join(s["tex"].lower() for s in mesh["surfaces"])
        if not any(k in texs for k in SKIP[:2]):
            mesh["surfaces"] = [s for s in mesh["surfaces"] if "muzzle" not in s["tex"].lower()]
            out.append((node["name"], base.copy(), mesh))
    for child in node["children"]:
        collect(child, base, out, depth + 1)


def render(items, size, el, az, scale, use_ao):
    elr, azr = math.radians(el), math.radians(az)
    fwd = np.array([math.cos(elr) * math.cos(azr), -math.sin(elr), math.cos(elr) * math.sin(azr)])
    right = np.cross(fwd, [0, 1, 0]); right /= np.linalg.norm(right)
    up = np.cross(right, fwd)
    sun = np.array([0.5, 0.8, 0.3]); sun /= np.linalg.norm(sun)
    img = np.zeros((size, size, 3)) + [0.55, 0.62, 0.7]
    depth = np.full((size, size), np.inf)
    allp = np.concatenate([p + off for _, off, _, p, _, _, _ in items])
    center = (allp.max(0) + allp.min(0)) / 2
    for name, off, tris, pos, normals, self_ao, ground_h in items:
        w = pos + off - center
        ao = np.ones(len(pos))
        if use_ao:
            if SELF:
                ao *= 1 - STRENGTH * (1 - self_ao)
            if GROUND:
                h = pos[:, 1] + off[1] - ground_h
                fade = np.clip(1 - h / GROUND_FADE_ABS, 0, 1)
                ao *= 1 - (1 - normals[:, 1]) / 2 * fade
        amb = float(os.environ.get("AMB", "0.45"))
        sunc = float(os.environ.get("SUNC", "0.6"))
        if os.environ.get("MODE", "amb") == "all":
            light = np.clip(amb + sunc * np.clip(normals @ sun, 0, None), 0, 1) * ao
        else:
            light = np.clip(amb * ao + sunc * np.clip(normals @ sun, 0, None), 0, 1)
        sx = (w @ right) * scale + size / 2
        sy = size / 2 - (w @ up) * scale
        sz = w @ fwd
        for t in tris:
            xs, ys, zs = sx[t], sy[t], sz[t]
            x0, x1 = int(max(0, xs.min())), int(min(size - 1, xs.max() + 1))
            y0, y1 = int(max(0, ys.min())), int(min(size - 1, ys.max() + 1))
            if x0 > x1 or y0 > y1:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
            d = (ys[1] - ys[2]) * (xs[0] - xs[2]) + (xs[2] - xs[1]) * (ys[0] - ys[2])
            if abs(d) < 1e-9:
                continue
            w0 = ((ys[1] - ys[2]) * (gx - xs[2]) + (xs[2] - xs[1]) * (gy - ys[2])) / d
            w1 = ((ys[2] - ys[0]) * (gx - xs[2]) + (xs[0] - xs[2]) * (gy - ys[2])) / d
            w2 = 1 - w0 - w1
            inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
            z = w0 * zs[0] + w1 * zs[1] + w2 * zs[2]
            li = w0 * light[t[0]] + w1 * light[t[1]] + w2 * light[t[2]]
            sub = depth[y0:y1 + 1, x0:x1 + 1]
            ok = inside & (z < sub)
            img[y0:y1 + 1, x0:x1 + 1][ok] = (np.array([0.75, 0.72, 0.65]) * li[..., None])[ok]
            sub[ok] = z[ok]
    return Image.fromarray((img.clip(0, 1) * 255).astype(np.uint8))


if __name__ == "__main__":
    model = sys.argv[1]
    path = os.path.join(S, "ao_models", "PACKMOD", "ENTMODELS", model + ".MOD")
    root = read_node(mp.Reader(open(path, "rb").read()))
    parts = []
    collect(root, np.zeros(3), parts)
    items = []
    lowest = min((m["pos"][:, 1] + off[1]).min() for _, off, m in parts if len(m["pos"]))
    allp = np.concatenate([m["pos"] + off for _, off, m in parts if len(m["pos"])])
    size_model = np.linalg.norm(allp.max(0) - allp.min(0))
    GROUND_FADE_ABS = GROUND_FADE * size_model
    for name, off, mesh in parts:
        if not len(mesh["pos"]):
            continue
        ao, normals = bake(mesh)
        items.append((name, off, mesh_triangles(mesh), mesh["pos"], normals, ao, lowest))
        print(f"{name:24s} offset {off.round(2)} verts {len(mesh['pos'])} tris {len(mesh_triangles(mesh))} ao min {ao.min():.2f} mean {ao.mean():.2f}")
    size = int(os.environ.get("SIZE", "420"))
    scale = size * 0.8 / size_model
    images = [render(items, size, el, az, scale, use) for use in (False, True) for el, az in ((25, 30), (10, 120))]
    sheet = Image.new("RGB", (size * 4 + 10, size), (30, 30, 30))
    for i, im in enumerate(images):
        sheet.paste(im, (i * size + (i // 2) * 10, 0))
    out = os.path.join(S, sys.argv[2])
    sheet.save(out)
    print(out)
