/// The 3-D viewport's shaders (DESIGN §6c), compiled at run time
/// (makeLibrary(source:)) as the mark's are: the app builds no Metal
/// offline. Passes: the floor's grid and axes, meshes (clay, rendered,
/// wireframe by the fill mode), 3-D Gaussians (splatted: each projected
/// to a 2-D Gaussian as 3D Gaussian Splatting's renderer does, drawn
/// back to front), and helper lines (cameras, lights, the selection).
enum SceneShaders {
    static let source = """
    #include <metal_stdlib>
    using namespace metal;

    struct Frame {
        float4x4 viewProj;
        float4x4 view;
        float4   eye;          // xyz, w: 1 ortho
        float4   viewport;     // w h, focal x y (pixels)
        float4   background;
        float4   lightDir[4];  // xyz, w: 0 none
        float4   lightColor[4];
        uint     shading;      // 0 clay 1 rendered 2 wireframe
        uint     lights;
        float    gridFade;
        float    pad;
    };

    struct Draw {
        float4x4 model;
        float4x4 normalMatrix;
        float4   color;
        float4   params;       // metallic roughness selected hasTexture
        float4   extra;        // x: vertex colours bound (buffer 3)
    };

    struct MeshIn {
        packed_float3 position;
        packed_float3 normal;
        packed_float2 uv;
    };

    struct MeshOut {
        float4 position [[position]];
        float3 world;
        float3 normal;
        float2 uv;
        float4 color;
    };

    vertex MeshOut mesh_vertex(uint vid [[vertex_id]],
                               const device MeshIn* v [[buffer(0)]],
                               constant Frame& f [[buffer(1)]],
                               constant Draw& d [[buffer(2)]],
                               const device ushort4* col [[buffer(3)]]) {
        MeshIn i = v[vid];
        float4 w = d.model * float4(float3(i.position), 1);
        MeshOut o;
        o.position = f.viewProj * w;
        o.world = w.xyz;
        o.normal = normalize((d.normalMatrix * float4(float3(i.normal), 0))
                                 .xyz);
        o.uv = float2(i.uv);
        // Its vertex's colour (linear) multiplying the part's, or none.
        o.color = d.extra.x > 0.5 ? float4(col[vid]) / 65535.0
                                  : float4(1.0);
        return o;
    }

    fragment float4 mesh_fragment(MeshOut in [[stage_in]],
                                  bool front [[front_facing]],
                                  constant Frame& f [[buffer(1)]],
                                  constant Draw& d [[buffer(2)]],
                                  texture2d<float> tex [[texture(0)]],
                                  sampler smp [[sampler(0)]]) {
        float3 n = normalize(in.normal);
        if (!front) { n = -n; }
        // Toward the eye: ortho, the view's own +Z in the world.
        float3 toEye = f.eye.w > 0.5
            ? normalize(float3(f.view[0][2], f.view[1][2], f.view[2][2]))
            : normalize(f.eye.xyz - in.world);
        if (f.shading == 2) {
            float3 c = d.params.z > 0.5 ? float3(1.0, 0.55, 0.1)
                                         : float3(0.0, 0.0, 0.0);
            return float4(c, 1);
        }
        if (f.shading == 0) {
            // Clay: Blender's solid studio -- two lights and a rim on a
            // grey (the object's own colour faintly).
            float3 base = mix(float3(0.8), d.color.rgb * in.color.rgb, 0.25);
            float k1 = max(dot(n, normalize(float3(0.4, -0.6, 0.7))), 0.0);
            float k2 = max(dot(n, normalize(float3(-0.6, 0.3, 0.3))), 0.0);
            float rim = pow(1.0 - max(dot(n, toEye), 0.0), 3.0);
            float3 c = base * (0.25 + 0.65 * k1 + 0.2 * k2) + 0.12 * rim;
            return float4(c, d.color.a * in.color.a);
        }
        // Rendered: the base colour (and its picture) under the scene's
        // lights -- Lambert and a Blinn highlight by the roughness --
        // over a sky's ambient.
        float4 base = d.color * in.color;
        if (d.params.w > 0.5) { base *= tex.sample(smp, in.uv); }
        float rough = clamp(d.params.y, 0.04, 1.0);
        float shininess = 2.0 / (rough * rough * rough * rough) - 2.0;
        // The world's light: a sky over a floor, and a little from the
        // eye (Blender's viewport lights a scene of no lights by its
        // world).
        float3 sky = mix(float3(0.20, 0.19, 0.18), float3(0.42, 0.45, 0.50),
                         n.z * 0.5 + 0.5);
        float3 specAmb = mix(float3(0.04), base.rgb, d.params.x);
        float3 c = base.rgb * (1.0 - 0.7 * d.params.x) * sky
            + specAmb * sky * (1.0 - rough) * 0.8
            + base.rgb * 0.25 * max(dot(n, toEye), 0.0);
        for (uint i = 0; i < f.lights; ++i) {
            float3 L;
            float att = 1.0;
            if (f.lightDir[i].w > 1.5) {
                float3 dv = f.lightDir[i].xyz - in.world;
                float dd = max(dot(dv, dv), 1e-4);
                L = dv * rsqrt(dd);
                att = 1.0 / dd;
            } else {
                L = normalize(-f.lightDir[i].xyz);
            }
            float nl = max(dot(n, L), 0.0);
            float3 h = normalize(L + toEye);
            float spec = pow(max(dot(n, h), 0.0), max(shininess, 1.0))
                * (1.0 - rough) * 0.5;
            float3 lc = f.lightColor[i].rgb * att;
            float3 diffuse = base.rgb * (1.0 - 0.7 * d.params.x);
            float3 specCol = mix(float3(0.04), base.rgb, d.params.x);
            c += lc * (diffuse * nl + specCol * spec * nl);
        }
        // Its own light (an unlit material's colour), then its alpha --
        // read only where it is drawn over what is behind it.
        c += d.extra.yzw;
        return float4(c, base.a);
    }

    // The floor: a grid on z = 0, its lines a metre apart (and ten), the
    // X axis red, Y green, fading with distance.
    struct GridOut {
        float4 position [[position]];
        float3 world;
    };

    vertex GridOut grid_vertex(uint vid [[vertex_id]],
                               constant Frame& f [[buffer(1)]]) {
        float2 c[6] = {float2(-1,-1), float2(1,-1), float2(1,1),
                       float2(-1,-1), float2(1,1), float2(-1,1)};
        float extent = 500.0;
        float3 w = float3(c[vid] * extent, 0);
        GridOut o;
        o.position = f.viewProj * float4(w, 1);
        o.world = w;
        return o;
    }

    float gridLine(float2 p, float step) {
        float2 g = abs(fract(p / step - 0.5) - 0.5) / fwidth(p / step);
        return 1.0 - min(min(g.x, g.y), 1.0);
    }

    fragment float4 grid_fragment(GridOut in [[stage_in]],
                                  constant Frame& f [[buffer(1)]]) {
        float2 p = in.world.xy;
        float fine = gridLine(p, 1.0);
        float coarse = gridLine(p, 10.0);
        float dist = length(in.world - f.eye.xyz);
        float fade = 1.0 - smoothstep(f.gridFade * 0.25, f.gridFade, dist);
        float3 col = float3(0.32);
        float a = max(fine * 0.35, coarse * 0.6);
        float2 ax = abs(p) / fwidth(p);
        if (ax.y < 1.2) { col = float3(0.85, 0.22, 0.25); a = 0.9; }
        if (ax.x < 1.2) { col = float3(0.45, 0.75, 0.2); a = 0.9; }
        a *= fade;
        if (a < 0.01) { discard_fragment(); }
        return float4(col * a, a);
    }

    // Helper lines: world-space segments, a colour a vertex.
    struct LineIn {
        packed_float3 position;
        packed_float4 color;
    };
    struct LineOut {
        float4 position [[position]];
        float4 color;
    };
    vertex LineOut line_vertex(uint vid [[vertex_id]],
                               const device LineIn* v [[buffer(0)]],
                               constant Frame& f [[buffer(1)]]) {
        LineOut o;
        o.position = f.viewProj * float4(float3(v[vid].position), 1);
        o.color = float4(v[vid].color);
        return o;
    }
    fragment float4 line_fragment(LineOut in [[stage_in]]) {
        return float4(in.color.rgb * in.color.a, in.color.a);
    }

    // 3-D Gaussians. A Gaussian: position, opacity, scale, -, rotation
    // (x y z w), colour -- the core's .vsplat row.
    // packed_float3: 12 bytes, as the file's rows (a float3 is 16 and
    // read every field after it from the wrong place).
    struct Splat {
        packed_float3 position; float opacity;
        packed_float3 scale; float pad;
        float4 rotation;
        float4 color;
    };
    // A MOVING cloud's motion (NoPo4D, splats.h): a row a Gaussian --
    // forward velocity and its time, backward velocity and how long it
    // lasts (a variance in 0..1 time), forward angular velocity and its
    // opacity's time-free part (C0 x op_dc), backward angular velocity.
    struct Motion {
        float4 vf_t; float4 vb_var; float4 wf_op; float4 wb;
    };
    float4 qmulXYZW(float4 a, float4 b) {
        return float4(a.w * b.xyz + b.w * a.xyz + cross(a.xyz, b.xyz),
                      a.w * b.w - dot(a.xyz, b.xyz));
    }
    struct SplatOut {
        float4 position [[position]];
        float2 offset;        // pixels from the centre
        float3 conic;         // the 2-D covariance's inverse (a b c)
        float4 color;
    };

    float3x3 rotationOf(float4 q) {
        float x = q.x, y = q.y, z = q.z, w = q.w;
        return float3x3(
            float3(1 - 2*(y*y + z*z), 2*(x*y + w*z), 2*(x*z - w*y)),
            float3(2*(x*y - w*z), 1 - 2*(x*x + z*z), 2*(y*z + w*x)),
            float3(2*(x*z + w*y), 2*(y*z - w*x), 1 - 2*(x*x + y*y)));
    }

    vertex SplatOut splat_vertex(uint vid [[vertex_id]],
                                 uint iid [[instance_id]],
                                 const device Splat* splats [[buffer(0)]],
                                 constant Frame& f [[buffer(1)]],
                                 constant Draw& d [[buffer(2)]],
                                 const device uint* order [[buffer(3)]],
                                 const device Motion* motion [[buffer(4)]]) {
        uint i = order[iid];
        Splat s = splats[i];
        SplatOut o;
        // Moving (d.params.y): the cloud at time d.params.x (0..1) --
        // the core's bake_splats, vpipe's bake_at_time: moved by the
        // velocity its side of its own time has, turned in its own frame,
        // faded by how far that time is; under vpipe's 0.004 dropped.
        if (d.params.y > 0.5) {
            Motion m = motion[i];
            float dt = d.params.x - m.vf_t.w;
            float ad = abs(dt);
            float op = clamp(s.opacity *
                                 exp(-0.5 * dt * dt / m.vb_var.w) +
                             m.wf_op.w, 0.0, 1.0);
            if (!(op >= 0.004)) {
                o.position = float4(0, 0, 2, 1);
                return o;
            }
            bool fwd = dt >= 0;
            s.position = float3(s.position) +
                         (fwd ? m.vf_t.xyz : m.vb_var.xyz) * ad;
            float3 ax = (fwd ? m.wf_op.xyz : m.wb.xyz) * ad;
            float ang = length(ax);
            float hh = 0.5 * ang;
            float sn = sin(hh), cs = cos(hh);
            if (ang < 1e-6) {
                sn = hh - 0.5 * hh * hh * hh;
                cs = 1.0 - 0.5 * hh * hh;
            }
            float4 r = float4(sn * ax / max(ang, 1e-12), cs);
            s.rotation = qmulXYZW(s.rotation, r);
            s.opacity = op;
        }
        float4 w = d.model * float4(float3(s.position), 1);
        float4 v = f.view * w;
        float4 clip = f.viewProj * w;
        o.color = s.color;
        o.color.a = s.opacity;
        bool ortho = f.eye.w > 0.5;
        if (!ortho && v.z > -0.05) {
            o.position = float4(0, 0, 2, 1);   // behind: clipped away
            return o;
        }
        // Its covariance in the world: M R S S R^T M^T.
        float3x3 M = float3x3(d.model[0].xyz, d.model[1].xyz,
                              d.model[2].xyz);
        // 3DGS keeps its quaternions unnormalized.
        float3x3 R = rotationOf(normalize(s.rotation));
        float3x3 S = float3x3(float3(s.scale.x, 0, 0),
                              float3(0, s.scale.y, 0),
                              float3(0, 0, s.scale.z));
        float3x3 MRS = M * R * S;
        float3x3 cov = MRS * transpose(MRS);
        float3x3 W = float3x3(f.view[0].xyz, f.view[1].xyz, f.view[2].xyz);
        float fx = f.viewport.z, fy = f.viewport.w;
        float3x3 J;
        if (ortho) {
            J = float3x3(float3(fx, 0, 0), float3(0, fy, 0),
                         float3(0, 0, 0));
        } else {
            float tz = -v.z;
            // Its direction held to 1.3 times the frustum, as gsplat and
            // 3DGS hold it: a splat near the eye far outside the frame
            // otherwise projects to thousands of pixels, its tail over
            // the whole view (a Depth Anything 3 scene went grey).
            float lx = 1.3 * f.viewport.x * 0.5 / fx;
            float ly = 1.3 * f.viewport.y * 0.5 / fy;
            float tx = clamp(v.x / tz, -lx, lx) * tz;
            float ty = clamp(v.y / tz, -ly, ly) * tz;
            // Its columns: x and y on the screen (y up) by the view's
            // x, y and z.
            J = float3x3(float3(fx / tz, 0, 0), float3(0, fy / tz, 0),
                         float3(fx * tx / (tz * tz),
                                fy * ty / (tz * tz), 0));
        }
        // Outside 1.3 times the frame: not drawn (gsplat's cull).
        if (!ortho && (abs(clip.x) > 1.3 * clip.w ||
                       abs(clip.y) > 1.3 * clip.w)) {
            o.position = float4(0, 0, 2, 1);
            return o;
        }
        float3x3 T = J * W;
        float3x3 c2 = T * cov * transpose(T);
        float a0 = c2[0][0], b = c2[0][1], c0 = c2[1][1];
        float a = a0 + 0.3, c = c0 + 0.3;
        float det = a * c - b * b;
        if (det <= 0) {
            o.position = float4(0, 0, 2, 1);
            return o;
        }
        // After Mip-Splatting's 2-D filter (gsplat's antialiased mode):
        // the pixel's blur widens a splat, its opacity scaled by the share
        // of the widened footprint it covers -- here only where that is
        // under half (a splat about a pixel wide keeps its opacity: a
        // photo's points, a fine thread), so one far smaller than a pixel
        // is nearly clear and goes. A cloud seen from afar drew every
        // splat as a 6 x 6 quad over the same few pixels (262,144 blends
        // a pixel, 200 ms a frame).
        float cover = sqrt(max(a0 * c0 - b * b, 0.0) / det);
        float alpha = s.opacity * min(1.0, 2.0 * cover);
        if (!(alpha >= 1.0 / 255.0)) {
            o.position = float4(0, 0, 2, 1);
            return o;
        }
        o.color.a = alpha;
        float mid = 0.5 * (a + c);
        float lambda = mid + sqrt(max(0.1, mid * mid - det));
        // Out to where it fades under 1/255, not a fixed 3 sigma: a faint
        // splat's quad is smaller.
        float reach = min(3.0, sqrt(2.0 * log(255.0 * min(alpha, 0.99))));
        float radius = ceil(reach * sqrt(lambda));
        float2 corner[4] = {float2(-1,-1), float2(1,-1), float2(-1,1),
                            float2(1,1)};
        float2 off = corner[vid] * radius;
        o.offset = off;
        o.conic = float3(c / det, -b / det, a / det);
        float2 ndc = off / (f.viewport.xy * 0.5) * clip.w;
        o.position = clip + float4(ndc.x, ndc.y, 0, 0);
        return o;
    }

    fragment float4 splat_fragment(SplatOut in [[stage_in]]) {
        float2 d = in.offset;
        float power = -0.5 * (in.conic.x * d.x * d.x + in.conic.z * d.y * d.y)
            - in.conic.y * d.x * d.y;
        if (power > 0) { discard_fragment(); }
        float alpha = min(0.99, in.color.a * exp(power));
        if (alpha < 1.0 / 255.0) { discard_fragment(); }
        return float4(in.color.rgb * alpha, alpha);
    }

    // Picking: each object drawn as its index + 1.
    fragment uint pick_fragment(MeshOut in [[stage_in]],
                                constant Draw& d [[buffer(2)]]) {
        return uint(d.params.z);
    }
    """
}
