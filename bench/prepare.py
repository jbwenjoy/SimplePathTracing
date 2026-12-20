"""Generate controlled variants, leaving the renderer and tracked shaders untouched."""
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
rev = "cb8396b0cddba8230979e3aafd37400903144287"


def original(name):
    return subprocess.check_output(["git", "show", rev + ":" + name], cwd=root)


def edit(src, before, after):
    if src.count(before) != 1:
        raise ValueError("Expected one occurrence of " + before)
    return src.replace(before, after)


# Reuse the original host scene and std430 layout, including its quantized rotations.
cpu = original("SimplePathTracing.cpp").decode("utf-8-sig")
scene = cpu[cpu.index("std::vector<Shape> obj"):cpu.index("};", cpu.index("std::vector<Shape> obj")) + 2]
(out / "scene.inc").write_text(scene, encoding="utf-8")
(out / "legacy_shape.h").write_bytes(original("include/shape.h"))
# Strip the original GBK comments only. Preserve all executable GLSL.
old = original("shaders/pathtracing.comp").decode("gbk")
old = "\n".join(line.split("//")[0] for line in old.splitlines())
new = (root / "shaders/pathtracing.comp").read_text(encoding="utf-8")
cases = []


def variant(name, src, x=8, y=8, tiles=1, direct=-1, group="-"):
    base = 1 if direct == -1 else 8
    src = edit(src, f"local_size_x = {base}, local_size_y = {base}",
               f"local_size_x = {x}, local_size_y = {y}")
    if name.startswith("dispatch_"):
        src = edit(src, "uniform ivec2 chunk;", "uniform ivec2 chunk, tileSize;")
        line = "ivec2 pixel_coords = ivec2(gl_GlobalInvocationID.xy) + chunk;"
        src = edit(src, line, line + """
    if (any(greaterThanEqual(gl_GlobalInvocationID.xy, uvec2(tileSize)))) return;""")
    elif tiles == 2 and name != "baseline":
        # 540 is not divisible by 8. Do not touch the adjacent tile or its RNG.
        line = "ivec2 pixel_coords = ivec2(gl_GlobalInvocationID.xy) + chunk;"
        src = edit(src, line, line + """
    if (any(greaterThanEqual(gl_GlobalInvocationID.xy, uvec2(imageSize(img_output) / 2)))) return;""")
    (out / (name + ".comp")).write_bytes(src.encode("utf-8"))
    cases.append(f"{name} {tiles} {direct} {group}")


variant("baseline", old, 1, 1, tiles=2, group="legacy")
for x, y in [(1, 1), (2, 2), (4, 4), (8, 4), (8, 8), (16, 8), (16, 16), (32, 1)]:
    variant(f"tile_{x}x{y}", old, x, y, tiles=2, group="legacy")
    variant(f"new_{x}x{y}", new, x, y, direct=1, group="modern")
for k in (1, 8):
    variant(f"full_{k}x{k}", old, k, k, group="legacy")
for tiles in (1, 2):
    variant(f"dispatch_{tiles*tiles}", old, tiles=tiles, group="legacy")

# Cumulative changes to the legacy kernel. Also run single-factor controls.
scale = edit(old, "rand_xor() * INV_UINT_MAX", "float(rand_xor() >> 8u) / 16777216.0")
lens = "cam.lens_radius * RandomInUnitDisk()"
pinhole = edit(scale, lens, "vec2(0.0)")
variant("pinhole_only", edit(old, lens, "vec2(0.0)"))
variant("scale", scale)
variant("pinhole", pinhole)
# Same uniform volume distribution as rejection sampling with a corrected RNG.
ball = pinhole[:pinhole.index("vec3 RandomInUnitSphere()\n{")] + """
vec3 RandomInUnitSphere() {
    float z = 2.0 * rng() - 1.0;
    float phi = 6.28318530718 * rng();
    float rho = sqrt(max(0.0, 1.0 - z*z));
    return pow(rng(), 1.0 / 3.0) * vec3(rho*cos(phi), rho*sin(phi), z);
}
""" + pinhole[pinhole.index("vec2 RandomInUnitDisk()\n{"):]
variant("ball", ball)


def slabs(src):
    # Keep the legacy pivot and t parameterization. No participating media in this scene.
    return src[:src.index("HitInfo HitCuboid(")] + """
HitInfo HitCuboid(Shape s, Ray r, float tmin) {
    float theta = s.param / 1000.0;
    vec3 center = (s.pos + s.size) * 0.5;
    vec3 o = center + rotateXZ(r.ori - center, -theta) - s.pos;
    vec3 d = rotateXZ(r.dir, -theta);
    vec3 inv = 1.0 / mix(d, vec3(1e-20), lessThan(abs(d), vec3(1e-20)));
    vec3 a = -o * inv, b = (s.size - o) * inv;
    vec3 lo = min(a,b), hi = max(a,b);
    float t0 = max(lo.x, max(lo.y,lo.z)), t1 = min(hi.x, min(hi.y,hi.z));
    HitInfo h;
    h.t = t0 >= tmin ? t0 : t1;
    h.hit = t1 >= t0 && h.t >= tmin;
    vec3 face = t0 >= tmin ? lo : hi;
    int axis = h.t == face.x ? 0 : (h.t == face.y ? 1 : 2);
    vec3 n = vec3(0);
    n[axis] = (t0 >= tmin ? -1.0 : 1.0) * sign(d[axis]);
    h.normal = rotateXZ(n, theta);
    h.hitpoint = r.ori + r.dir * h.t;
    return h;
}
""" + src[src.index("HitInfo HitShape("):]


variant("slabs_only", slabs(old))
fast = slabs(ball)
variant("slabs", fast)

# Keep positions, sizes and materials in the SSBO. Only specialize the fixed
# list of intersection calls and the rectangle axes, in the original order.
start = fast.index("int n = input_obj.length();")
end = fast.index("hmin.r = r;", start)
calls = []
for i, kind in enumerate(["RECT"] * 6 + ["SPHERE"] + ["CUBE"] * 3 + ["SPHERE"]):
    axis = f"s.param = {[2, 0, 0, 1, 1, 1][i]}u;" if kind == "RECT" else ""
    calls.append(f"""
    {{
        Shape s = input_obj[{i}].S;
        s.type = SHP_{kind};
        {axis}
        HitInfo h = HitShape(s, r, tmin);
        if (h.hit && h.t < hmin.t) {{
            hmin = h;
            hmin.m = input_obj[{i}].M;
        }}
    }}""")
fixed = fast[:start] + "".join(calls) + fast[end:]
variant("fixed_types", fixed)
black = edit(fixed, "M = M * ((skybox_active)? skyboxSample(r.dir) : vec3(0.0f));", "M = vec3(0);")
variant("black", black)
depth = edit(black, "M = M * Scatter(h);", "if (depth + 1 == MAX_TRACING_DEPTH) break; M *= Scatter(h);")
depth = edit(depth, "return vec4(A+M, 1.0f);", "return vec4(A, 1.0f);")
variant("depth", depth)
pcg = edit(depth, "rngseed(state[pixel_coords.y * dims.x + pixel_coords.x]);",
           "rngseed(uint(pixel_coords.y * dims.x + pixel_coords.x) + uint(iteration) * 0x9e3779b9u);")
pcg = edit(pcg, "state[pixel_coords.y * dims.x + pixel_coords.x] = rngstate();", "")
pcg = pcg[:pcg.index("uint rand_xor()")] + """
float rng() {
    rng_state = rng_state * 747796405u + 2891336453u;
    uint word = ((rng_state >> ((rng_state >> 28u) + 4u)) ^ rng_state) * 277803737u;
    return float(((word >> 22u) ^ word) >> 8u) / 16777216.0;
}
"""
variant("pcg", pcg)
direction = new[new.index("vec3 directionAround("):new.index("struct Ray")]
cosine = edit(pcg, "vec3 scatter_lambert(", direction + "\nvec3 scatter_lambert(")
cosine = edit(cosine, "hit.r.dir = hit.normal + RandomInUnitSphere();", """
    float z = sqrt(rng());
    hit.r.dir = directionAround(hit.normal, z, 6.28318530718 * rng());""")
variant("cosine", cosine)
# The runner fills this marker from the exact same CPU scene as the legacy SSBO.
baked = cosine[:cosine.index("layout (std430, binding=2)")] + "@SCENE@\n" + cosine[cosine.index("layout (rgba8, binding=3)"):]
variant("baked", baked)
(out / "baked.comp").replace(out / "baked.in")
variant("new_bsdf", new, direct=0)
variant("new_all_walls", edit(new, "intersectScene(Ray(p, d), true)",
                              "intersectScene(Ray(p, d), false)"), direct=1, group="modern")
# Same random numbers, but pass each pixel's next seed through an SSBO.
stored = edit(new, "uint state;", """
layout(std430, binding=1) buffer Seeds { uint seeds[]; };
uint state;""")
stored = edit(stored, "state = uint(pixel.y * size.x + pixel.x) + sampleIndex * 0x9e3779b9u;", """
    uint idx = uint(pixel.y * size.x + pixel.x);
    state = sampleIndex == 0u ? idx : seeds[idx];
    seeds[idx] = state + 0x9e3779b9u;""")
variant("new_stored_seed", stored, direct=1, group="modern")
(out / "cases.txt").write_text("\n".join(cases) + "\n", encoding="ascii")
