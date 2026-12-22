import Foundation
import Metal
import MetalKit
import simd

/// A SHADED object's program as the viewport draws it (DESIGN §6c "A
/// program's shaders", the core's media/shader-msl.h): Metal's language,
/// each stage its uniform buffers laid out member by member, its
/// textures, its vertex inputs by location; and how three.js drew it --
/// its blend, depth and side.
struct ShadedProgram: Equatable {
    struct Member: Equatable {
        var name: String
        var offset: Int
        var type: String
        var columns: Int
        var rows: Int
        var matrixStride: Int
        var count: Int
        var arrayStride: Int
        var role: String
    }
    struct Buffer: Equatable {
        var name: String
        var index: Int
        var size: Int
        var members: [Member]
    }
    struct Texture: Equatable {
        var name: String
        var index: Int
        var kind: String
    }
    struct Stage: Equatable {
        var source: String
        var entry: String
        var buffers: [Buffer]
        var textures: [Texture]
    }
    struct Input: Equatable {
        var name: String
        var location: Int
        var type: String
        var components: Int
        var columns: Int
    }
    /// glsl (its projection GL's clip space) or msl (Metal's).
    var from: String
    var vertex: Stage
    var fragment: Stage
    var inputs: [Input]
    var blend: String       // none | alpha | add
    var depthWrite: Bool
    var depthTest: Bool
    var side: String        // front | back | double
    /// The pixels high three.js drew it at (its points' sizes in them).
    var height: Double

    static func read(_ j: [String: Any]) -> ShadedProgram? {
        guard let c = j["compiled"] as? [String: Any],
              let v = stage(c["vertex"]), let f = stage(c["fragment"])
        else { return nil }
        let st = j["state"] as? [String: Any] ?? [:]
        var inputs: [Input] = []
        for i in c["inputs"] as? [[String: Any]] ?? [] {
            inputs.append(Input(name: i["name"] as? String ?? "",
                                location: int(i["location"]),
                                type: i["type"] as? String ?? "float",
                                components: max(1, int(i["components"], 1)),
                                columns: max(1, int(i["columns"], 1))))
        }
        return ShadedProgram(
            from: c["from"] as? String ?? "glsl", vertex: v, fragment: f,
            inputs: inputs, blend: st["blend"] as? String ?? "none",
            depthWrite: st["depth_write"] as? Bool ?? true,
            depthTest: st["depth_test"] as? Bool ?? true,
            side: st["side"] as? String ?? "front",
            height: (st["height"] as? NSNumber)?.doubleValue ?? 0)
    }

    private static func int(_ x: Any?, _ d: Int = 0) -> Int {
        (x as? NSNumber)?.intValue ?? d
    }

    private static func stage(_ x: Any?) -> Stage? {
        guard let s = x as? [String: Any],
              let source = s["source"] as? String, !source.isEmpty
        else { return nil }
        var buffers: [Buffer] = []
        for b in s["buffers"] as? [[String: Any]] ?? [] {
            var members: [Member] = []
            for m in b["members"] as? [[String: Any]] ?? [] {
                members.append(Member(
                    name: m["name"] as? String ?? "",
                    offset: int(m["offset"]),
                    type: m["type"] as? String ?? "float",
                    columns: max(1, int(m["columns"], 1)),
                    rows: max(1, int(m["rows"], 1)),
                    matrixStride: int(m["matrix_stride"]),
                    count: max(1, int(m["count"], 1)),
                    arrayStride: int(m["array_stride"]),
                    role: m["role"] as? String ?? ""))
            }
            buffers.append(Buffer(name: b["name"] as? String ?? "",
                                  index: int(b["index"]),
                                  size: int(b["size"]), members: members))
        }
        var textures: [Texture] = []
        for t in s["textures"] as? [[String: Any]] ?? [] {
            textures.append(Texture(name: t["name"] as? String ?? "",
                                    index: int(t["index"]),
                                    kind: t["kind"] as? String ?? "2d"))
        }
        return Stage(source: source, entry: s["entry"] as? String ?? "",
                     buffers: buffers, textures: textures)
    }
}

/// A shaded object's part: its program's material, and what its uniforms
/// and textures held at the frames three.js drew it (each value from its
/// frame on; changing frame by frame, eased between them).
struct ShadedPart: Equatable {
    struct Row: Equatable {
        var frame: Int
        var values: [Double]
    }
    struct TextureKey: Equatable {
        var frame: Int
        var id: String
    }
    var material: String
    var uniforms: [String: [Row]]
    var textures: [String: [TextureKey]]

    static func read(_ x: Any?) -> ShadedPart? {
        guard let j = x as? [String: Any],
              let material = j["material"] as? String, !material.isEmpty
        else { return nil }
        var uniforms: [String: [Row]] = [:]
        for (k, v) in j["uniforms"] as? [String: Any] ?? [:] {
            var rows: [Row] = []
            for r in v as? [[NSNumber]] ?? [] where !r.isEmpty {
                rows.append(Row(frame: r[0].intValue,
                                values: r.dropFirst().map(\.doubleValue)))
            }
            uniforms[k] = rows.sorted { $0.frame < $1.frame }
        }
        var textures: [String: [TextureKey]] = [:]
        for (k, v) in j["textures"] as? [String: Any] ?? [:] {
            var keys: [TextureKey] = []
            for r in v as? [[Any]] ?? [] where r.count == 2 {
                if let f = r[0] as? NSNumber, let id = r[1] as? String {
                    keys.append(TextureKey(frame: f.intValue, id: id))
                }
            }
            textures[k] = keys.sorted { $0.frame < $1.frame }
        }
        return ShadedPart(material: material, uniforms: uniforms,
                          textures: textures)
    }

    /// A uniform's value at `frame`: held from the frame it was drawn
    /// with until the next, eased where it changed frame by frame.
    func value(_ name: String, at frame: Double) -> [Double]? {
        guard let rows = uniforms[name], let first = rows.first else {
            return nil
        }
        if frame <= Double(first.frame) { return first.values }
        guard let b = rows.firstIndex(where: { Double($0.frame) > frame })
        else { return rows.last!.values }
        let a = rows[b - 1], n = rows[b]
        guard n.frame - a.frame == 1, a.values.count == n.values.count else {
            return a.values
        }
        let t = frame - Double(a.frame)
        return zip(a.values, n.values).map { $0 + ($1 - $0) * t }
    }

    func texture(_ name: String, at frame: Double) -> String? {
        guard let keys = textures[name], !keys.isEmpty else { return nil }
        return keys.last { Double($0.frame) <= frame }?.id ?? keys[0].id
    }
}

/// The viewport's shaded draws: each program's functions, its pipelines
/// (a vertex layout a mesh's streams), the textures its shaders sample.
@MainActor
final class ShadedDrawing {
    struct Pipe {
        let state: MTLRenderPipelineState
        /// Each vertex buffer bound: its index, its stream (nil: zeros).
        let streams: [(index: Int, name: String?)]
    }
    private var functions: [String: (MTLFunction, MTLFunction)] = [:]
    private var pipes: [String: Pipe] = [:]
    private var failed: Set<String> = []
    private var textures: [String: MTLTexture] = [:]
    private var samplers: [String: MTLSamplerState] = [:]
    private var depths: [Int: MTLDepthStencilState] = [:]
    private var zeros: MTLBuffer?
    private var white: MTLTexture?
    private var whiteCubeTex: MTLTexture?
    private var converted: [String: MTLBuffer] = [:]

    func forget(except keep: Set<String>) {
        pipes = pipes.filter { k, _ in keep.contains { k.contains($0) } }
        textures = textures.filter { k, _ in keep.contains { k.hasPrefix($0) } }
        converted = converted.filter { k, _ in
            keep.contains { k.hasPrefix($0) }
        }
    }

    /// Its program's two functions, compiled once (nil: they did not
    /// compile here -- drawn by its material's colour).
    private func functions(_ d: MTLDevice, _ id: String,
                           _ p: ShadedProgram) -> (MTLFunction, MTLFunction)? {
        if let f = functions[id] { return f }
        guard !failed.contains(id) else { return nil }
        let o = MTLCompileOptions()
        o.languageVersion = .version3_0
        do {
            let vl = try d.makeLibrary(source: p.vertex.source, options: o)
            let fl = p.fragment.source == p.vertex.source
                ? vl : try d.makeLibrary(source: p.fragment.source, options: o)
            guard let v = vl.makeFunction(name: p.vertex.entry),
                  let f = fl.makeFunction(name: p.fragment.entry) else {
                failed.insert(id)
                return nil
            }
            functions[id] = (v, f)
            return (v, f)
        } catch {
            NSLog("scene shader \(id): \(error)")
            failed.insert(id)
            return nil
        }
    }

    private static func format(_ comps: Int, _ type: String)
        -> MTLVertexFormat {
        switch (type, comps) {
        case ("int", 1): return .int
        case ("int", 2): return .int2
        case ("int", 3): return .int3
        case ("int", _): return .int4
        case ("uint", 1): return .uint
        case ("uint", 2): return .uint2
        case ("uint", 3): return .uint3
        case ("uint", _): return .uint4
        case (_, 1): return .float
        case (_, 2): return .float2
        case (_, 3): return .float3
        default: return .float4
        }
    }

    /// The pipeline drawing `mesh` (at `path`) with the program of
    /// material `id`: its inputs laid out from the mesh's streams, an
    /// input it has none of read as zeros.
    func pipe(_ d: MTLDevice, id: String, program p: ShadedProgram,
              mesh m: SceneRenderer.MeshGPU, path: String) -> Pipe? {
        let key = "\(path)|\(id)"
        if let x = pipes[key] { return x }
        guard !failed.contains(key),
              let (vf, ff) = functions(d, id, p) else { return nil }
        let vd = MTLVertexDescriptor()
        var bound: [(index: Int, name: String?)] = []
        var slot: [String: Int] = [:]
        var zeroSlot: Int?
        for input in p.inputs {
            let s = m.streams[input.name]
            var index: Int
            if let s {
                if let k = slot[input.name] {
                    index = k
                } else {
                    index = SceneRenderer.firstStream + bound.count
                    guard index <= 30 else { failed.insert(key); return nil }
                    slot[input.name] = index
                    bound.append((index, input.name))
                    let l = vd.layouts[index]!
                    l.stride = max(4, s.size * 4)
                    l.stepFunction = s.instanced ? .perInstance : .perVertex
                    l.stepRate = 1
                }
            } else {
                if let z = zeroSlot {
                    index = z
                } else {
                    index = SceneRenderer.firstStream + bound.count
                    guard index <= 30 else { failed.insert(key); return nil }
                    zeroSlot = index
                    bound.append((index, nil))
                    let l = vd.layouts[index]!
                    l.stride = 64
                    l.stepFunction = .constant
                    l.stepRate = 0
                }
            }
            let rows = input.components
            for c in 0..<input.columns {
                let a = vd.attributes[input.location + c]!
                // As WebGL reads a short attribute: what it lacks 0, w 1.
                let have = s.map { max(1, min(rows, $0.size / input.columns)) }
                    ?? rows
                a.format = Self.format(have, input.type)
                a.offset = s == nil ? 0 : c * rows * 4
                a.bufferIndex = index
            }
        }
        let pd = MTLRenderPipelineDescriptor()
        pd.vertexFunction = vf
        pd.fragmentFunction = ff
        pd.vertexDescriptor = vd
        pd.colorAttachments[0].pixelFormat = SceneRenderer.colorFormat
        pd.depthAttachmentPixelFormat = SceneRenderer.depthFormat
        pd.rasterSampleCount = SceneRenderer.samples
        if p.blend != "none" {
            let c = pd.colorAttachments[0]!
            c.isBlendingEnabled = true
            c.sourceRGBBlendFactor = .sourceAlpha
            c.destinationRGBBlendFactor = p.blend == "add"
                ? .one : .oneMinusSourceAlpha
            c.sourceAlphaBlendFactor = .one
            c.destinationAlphaBlendFactor = .oneMinusSourceAlpha
        }
        // Points said; the rest left unsaid -- three's WebGL back end
        // writes a point size in every vertex shader, which Metal refuses
        // under a line or triangle topology class.
        if m.drawMode == "points" { pd.inputPrimitiveTopology = .point }
        do {
            let st = try d.makeRenderPipelineState(descriptor: pd)
            let x = Pipe(state: st, streams: bound)
            pipes[key] = x
            return x
        } catch {
            NSLog("scene shader pipeline \(id): \(error)")
            failed.insert(key)
            return nil
        }
    }

    func depth(_ d: MTLDevice, test: Bool, write: Bool)
        -> MTLDepthStencilState? {
        let k = (test ? 1 : 0) | (write ? 2 : 0)
        if let s = depths[k] { return s }
        let ds = MTLDepthStencilDescriptor()
        ds.depthCompareFunction = test ? .lessEqual : .always
        ds.isDepthWriteEnabled = write
        let s = d.makeDepthStencilState(descriptor: ds)
        depths[k] = s
        return s
    }

    func zeroBuffer(_ d: MTLDevice) -> MTLBuffer? {
        if zeros == nil {
            zeros = d.makeBuffer(length: 256, options: .storageModeShared)
        }
        return zeros
    }

    /// A stream as an integer input reads it: its floats made whole.
    func stream(_ d: MTLDevice, _ m: SceneRenderer.MeshGPU, path: String,
                name: String, type: String) -> MTLBuffer? {
        guard let s = m.streams[name] else { return nil }
        guard type != "float" else { return s.buffer }
        let key = "\(path)|\(name)|\(type)"
        if let b = converted[key] { return b }
        let n = s.buffer.length / 4
        let src = s.buffer.contents().bindMemory(to: Float.self, capacity: n)
        guard let b = d.makeBuffer(length: max(4, n * 4),
                                   options: .storageModeShared) else {
            return nil
        }
        if type == "uint" {
            let out = b.contents().bindMemory(to: UInt32.self, capacity: n)
            for i in 0..<n { out[i] = UInt32(max(0, src[i])) }
        } else {
            let out = b.contents().bindMemory(to: Int32.self, capacity: n)
            for i in 0..<n { out[i] = Int32(src[i]) }
        }
        converted[key] = b
        return b
    }

    /// A picture its shader samples (its rows as WebGL's), once: a PNG
    /// decoded, raw pixels -- a cube's six faces -- copied in.
    func texture(_ d: MTLDevice, _ loader: MTKTextureLoader,
                 _ m: SceneRenderer.MeshGPU, path: String,
                 id: String) -> MTLTexture? {
        let key = "\(path)|\(id)"
        if let t = textures[key] { return t }
        guard let src = m.shaderTextures[id] else { return nil }
        let made: MTLTexture?
        if src.format == "png" {
            made = try? loader.newTexture(
                data: src.data,
                options: [.SRGB: src.srgb, .generateMipmaps: true,
                          .origin: MTKTextureLoader.Origin.topLeft.rawValue,
                          .textureStorageMode:
                              MTLStorageMode.private.rawValue])
        } else {
            made = Self.raw(d, src)
        }
        guard let t = made else { return nil }
        textures[key] = t
        return t
    }

    static func raw(_ d: MTLDevice,
                    _ src: SceneRenderer.ShaderTexture) -> MTLTexture? {
        let px: Int, format: MTLPixelFormat
        switch src.format {
        case "rgba8":
            px = 4
            format = src.srgb ? .rgba8Unorm_srgb : .rgba8Unorm
        case "rgba16f": px = 8; format = .rgba16Float
        case "rgba32f": px = 16; format = .rgba32Float
        default: return nil
        }
        let w = src.width, h = src.height, faces = src.faces
        guard w > 0, h > 0, faces == 1 || faces == 6,
              src.data.count == w * h * px * faces else { return nil }
        let td = faces == 6
            ? MTLTextureDescriptor.textureCubeDescriptor(
                pixelFormat: format, size: w, mipmapped: false)
            : MTLTextureDescriptor.texture2DDescriptor(
                pixelFormat: format, width: w, height: h, mipmapped: false)
        guard faces == 1 || w == h, let t = d.makeTexture(descriptor: td)
        else { return nil }
        src.data.withUnsafeBytes { raw in
            for f in 0..<faces {
                t.replace(region: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0,
                          slice: f,
                          withBytes: raw.baseAddress! + f * w * h * px,
                          bytesPerRow: w * px, bytesPerImage: w * h * px)
            }
        }
        return t
    }

    func whiteTexture(_ d: MTLDevice) -> MTLTexture? {
        if let w = white { return w }
        let td = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: .rgba8Unorm, width: 1, height: 1, mipmapped: false)
        guard let t = d.makeTexture(descriptor: td) else { return nil }
        var px: [UInt8] = [255, 255, 255, 255]
        t.replace(region: MTLRegionMake2D(0, 0, 1, 1), mipmapLevel: 0,
                  withBytes: &px, bytesPerRow: 4)
        white = t
        return t
    }

    func whiteCube(_ d: MTLDevice) -> MTLTexture? {
        if let w = whiteCubeTex { return w }
        let td = MTLTextureDescriptor.textureCubeDescriptor(
            pixelFormat: .rgba8Unorm, size: 1, mipmapped: false)
        guard let t = d.makeTexture(descriptor: td) else { return nil }
        var px: [UInt8] = [255, 255, 255, 255]
        for f in 0..<6 {
            t.replace(region: MTLRegionMake2D(0, 0, 1, 1), mipmapLevel: 0,
                      slice: f, withBytes: &px, bytesPerRow: 4,
                      bytesPerImage: 4)
        }
        whiteCubeTex = t
        return t
    }

    /// WebGL's sampling (wrap s, wrap t, min, mag) as a sampler.
    func sampler(_ d: MTLDevice, _ s: [UInt32]) -> MTLSamplerState? {
        let k = s.map(String.init).joined(separator: ",")
        if let x = samplers[k] { return x }
        func wrap(_ w: UInt32) -> MTLSamplerAddressMode {
            switch w {
            case 0x812F: return .clampToEdge
            case 0x8370: return .mirrorRepeat
            default: return .repeat
            }
        }
        let sd = MTLSamplerDescriptor()
        sd.sAddressMode = wrap(s.count > 0 ? s[0] : 0x2901)
        sd.tAddressMode = wrap(s.count > 1 ? s[1] : 0x2901)
        let minF = s.count > 2 ? s[2] : 0x2601
        let magF = s.count > 3 ? s[3] : 0x2601
        sd.minFilter = minF == 0x2600 || minF == 0x2700 || minF == 0x2702
            ? .nearest : .linear
        sd.magFilter = magF == 0x2600 ? .nearest : .linear
        sd.mipFilter = minF == 0x2600 || minF == 0x2601 ? .notMipmapped
            : (minF == 0x2700 || minF == 0x2701) ? .nearest : .linear
        let x = d.makeSamplerState(descriptor: sd)
        samplers[k] = x
        return x
    }
}

extension SceneRenderer {
    /// The first vertex buffer a stream is bound at (media/shader-msl.h's
    /// kFirstStream): the uniform buffers below it.
    static let firstStream = 16

    /// three.js's frame (Y up) to Valtz's (Z up): (x, y, z) -> (x, -z, y).
    static let toValtz = simd_double4x4(columns: (
        SIMD4(1, 0, 0, 0), SIMD4(0, 0, 1, 0), SIMD4(0, -1, 0, 0),
        SIMD4(0, 0, 0, 1)))

    /// The roles' values at a draw (shader-msl.h's kRole*), three.js's
    /// frame: the viewport's own camera, the object where it is now.
    static func roleValues(_ st: FrameState, model: simd_double4x4,
                           glClip: Bool) -> [String: [Double]] {
        let c = toValtz, ci = toValtz.transpose
        let model3 = ci * model * c
        let view3 = st.view * c
        // GL's clip space (z from -w), for a program translated from GLSL.
        let gl = simd_double4x4(columns: (
            SIMD4(1, 0, 0, 0), SIMD4(0, 1, 0, 0), SIMD4(0, 0, 2, 0),
            SIMD4(0, 0, -1, 1)))
        let proj = glClip ? gl * st.projection : st.projection
        let mv = view3 * model3
        func m4(_ m: simd_double4x4) -> [Double] {
            [m[0].x, m[0].y, m[0].z, m[0].w, m[1].x, m[1].y, m[1].z, m[1].w,
             m[2].x, m[2].y, m[2].z, m[2].w, m[3].x, m[3].y, m[3].z, m[3].w]
        }
        func n3(_ m: simd_double4x4) -> [Double] {
            let a = simd_double3x3(SIMD3(m[0].x, m[0].y, m[0].z),
                                   SIMD3(m[1].x, m[1].y, m[1].z),
                                   SIMD3(m[2].x, m[2].y, m[2].z))
            let d = a.determinant
            let n = abs(d) > 1e-30 ? a.inverse.transpose : a
            return [n[0].x, n[0].y, n[0].z, n[1].x, n[1].y, n[1].z,
                    n[2].x, n[2].y, n[2].z]
        }
        let eye = ci * SIMD4(st.eye, 1)
        // Near and far, out of the projection (SceneCamera's).
        let a = st.projection[2][2], b = st.projection[3][2]
        let near = abs(a) > 1e-12 ? b / a : 0.1
        let far = st.ortho ? near - 1 / a : (abs(1 + a) > 1e-12
                                              ? b / (1 + a) : 1000)
        return ["model": m4(model3), "view": m4(view3),
                "projection": m4(proj), "modelView": m4(mv),
                "normal": n3(mv), "modelNormal": n3(model3),
                "cameraPosition": [eye.x, eye.y, eye.z],
                "viewInverse": m4(view3.inverse),
                "projectionInverse": m4(proj.inverse),
                "near": [near], "far": [far],
                "orthographic": [st.ortho ? 1 : 0],
                "time": [st.frame / max(1e-6, st.plan.rate)]]
    }

    /// A uniform buffer's bytes: each member its role's value, else the
    /// program's at this frame, else zeros -- written as Metal lays it.
    static func pack(_ b: ShadedProgram.Buffer, part: ShadedPart,
                     frame: Double, roles: [String: [Double]]) -> [UInt8] {
        var out = [UInt8](repeating: 0, count: max(16, b.size))
        out.withUnsafeMutableBytes { raw in
            for m in b.members {
                guard let v = m.role.isEmpty
                        ? part.value(m.name, at: frame) : roles[m.role]
                else { continue }
                let per = m.rows * m.columns
                for e in 0..<m.count {
                    let base = m.offset + e * m.arrayStride
                    for c in 0..<m.columns {
                        for r in 0..<m.rows {
                            let i = e * per + c * m.rows + r
                            guard i < v.count else { break }
                            let at = base + c * (m.columns > 1
                                ? max(m.matrixStride, 16) : 0) + r * 4
                            guard at + 4 <= raw.count else { continue }
                            switch m.type {
                            case "int":
                                raw.storeBytes(of: Int32(v[i]),
                                               toByteOffset: at,
                                               as: Int32.self)
                            case "uint", "bool":
                                raw.storeBytes(of: UInt32(max(0, v[i])),
                                               toByteOffset: at,
                                               as: UInt32.self)
                            default:
                                raw.storeBytes(of: Float(v[i]),
                                               toByteOffset: at,
                                               as: Float.self)
                            }
                        }
                    }
                }
            }
        }
        return out
    }

    /// One shaded part drawn with its program; false where it cannot be
    /// (its program did not compile here): drawn by its colour instead.
    func drawShaded(_ enc: MTLRenderCommandEncoder, _ st: FrameState,
                    program p: ShadedProgram, material: String,
                    part sp: ShadedPart, draw: (first: Int, count: Int),
                    mesh m: MeshGPU, path: String,
                    model: simd_double4x4) -> Bool {
        guard draw.count > 0,
              let pipe = shaded.pipe(device, id: material, program: p,
                                     mesh: m, path: path) else {
            return false
        }
        enc.setRenderPipelineState(pipe.state)
        enc.setDepthStencilState(shaded.depth(device, test: p.depthTest,
                                              write: p.depthWrite
                                                  && p.blend == "none"))
        enc.setCullMode(p.side == "back" ? .front : .none)
        var roles = Self.roleValues(st, model: model,
                                    glClip: p.from == "glsl")
        // A point's pixels, the program's made the viewport's.
        let high = Double(frameUniforms?.viewport.y ?? 0)
        roles["pointScale"] = [p.height > 0 && high > 0 ? high / p.height
                                                         : 1]
        func bind(_ stage: ShadedProgram.Stage, vertex: Bool) {
            for b in stage.buffers {
                var bytes = Self.pack(b, part: sp, frame: st.frame,
                                      roles: roles)
                if bytes.count <= 4096 {
                    if vertex {
                        enc.setVertexBytes(&bytes, length: bytes.count,
                                           index: b.index)
                    } else {
                        enc.setFragmentBytes(&bytes, length: bytes.count,
                                             index: b.index)
                    }
                } else if let buf = device.makeBuffer(
                    bytes: bytes, length: bytes.count,
                    options: .storageModeShared) {
                    if vertex {
                        enc.setVertexBuffer(buf, offset: 0, index: b.index)
                    } else {
                        enc.setFragmentBuffer(buf, offset: 0, index: b.index)
                    }
                }
            }
            for t in stage.textures {
                var tex: MTLTexture?
                var sampling: [UInt32] = [0x2901, 0x2901, 0x2601, 0x2601]
                if let id = sp.texture(t.name, at: st.frame) {
                    tex = shaded.texture(device, loader, m, path: path,
                                         id: id)
                    sampling = m.shaderTextures[id]?.sampling ?? sampling
                }
                let s = shaded.sampler(device, sampling)
                // Bound as the shader reads it: a cube a cube.
                let use: MTLTexture?
                switch t.kind {
                case "2d":
                    use = tex?.textureType == .type2D ? tex
                        : shaded.whiteTexture(device)
                case "cube":
                    use = tex?.textureType == .typeCube ? tex
                        : shaded.whiteCube(device)
                default: use = nil
                }
                if vertex {
                    enc.setVertexTexture(use, index: t.index)
                    enc.setVertexSamplerState(s, index: t.index)
                } else {
                    enc.setFragmentTexture(use, index: t.index)
                    enc.setFragmentSamplerState(s, index: t.index)
                }
            }
        }
        bind(p.vertex, vertex: true)
        bind(p.fragment, vertex: false)
        for (index, name) in pipe.streams {
            if let name, let input = p.inputs.first(where: { $0.name == name }),
               let buf = shaded.stream(device, m, path: path, name: name,
                                       type: input.type) {
                enc.setVertexBuffer(buf, offset: 0, index: index)
            } else {
                enc.setVertexBuffer(shaded.zeroBuffer(device), offset: 0,
                                    index: index)
            }
        }
        let type: MTLPrimitiveType
        switch m.drawMode {
        case "points": type = .point
        case "lines": type = .line
        case "line_strip", "line_loop": type = .lineStrip
        default: type = .triangle
        }
        let instances = max(1, m.instances)
        if let ib = m.streamIndices {
            let first = min(draw.first, m.streamIndexCount)
            let count = min(draw.count, m.streamIndexCount - first)
            guard count > 0 else { return true }
            enc.drawIndexedPrimitives(type: type, indexCount: count,
                                      indexType: .uint32, indexBuffer: ib,
                                      indexBufferOffset: first * 4,
                                      instanceCount: instances)
        } else {
            enc.drawPrimitives(type: type, vertexStart: draw.first,
                               vertexCount: draw.count,
                               instanceCount: instances)
        }
        return true
    }

    /// A version 3 .vmesh's streams block (the core's mesh3d.h): its raw
    /// attributes, indices, mode, instances, each part's draw and the
    /// pictures its shaders sample.
    static func readStreams(_ data: Data, device d: MTLDevice,
                            into m: inout MeshGPU) -> Bool {
        func u32(_ at: Int) -> Int {
            Int(data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: at,
                                                        as: UInt32.self) })
        }
        func name(_ at: Int) -> String {
            let bytes = data.subdata(in: at..<(at + 32))
            let end = bytes.firstIndex(of: 0) ?? bytes.endIndex
            return String(decoding: bytes[bytes.startIndex..<end],
                          as: UTF8.self)
        }
        let n = data.count
        let mark = n >= 8 ? u32(n - 4) : 0
        guard mark == 0x33545356 || mark == 0x34545356 else { return false }
        let per = mark == 0x34545356 ? 72 : 56
        let at = u32(n - 8)
        guard at + 40 <= n, u32(at) == 0x52545356 else { return false }
        let ns = u32(at + 4), nt = u32(at + 24), np = u32(at + 32)
        let ni = u32(at + 16), idxAt = u32(at + 20)
        switch u32(at + 8) {
        case 0: m.drawMode = "points"
        case 1: m.drawMode = "lines"
        case 2: m.drawMode = "line_loop"
        case 3: m.drawMode = "line_strip"
        default: m.drawMode = "triangles"
        }
        m.instances = u32(at + 12)
        var q = at + 40
        guard q + 8 * np + 48 * ns + per * nt <= n else { return false }
        m.draws = []
        for _ in 0..<np {
            m.draws.append((first: u32(q), count: u32(q + 4)))
            q += 8
        }
        for _ in 0..<ns {
            let nm = name(q), size = u32(q + 32), inst = u32(q + 36) != 0
            let count = u32(q + 40), off = u32(q + 44)
            q += 48
            guard count > 0, off + count * 4 <= n,
                  let b = data.withUnsafeBytes({
                      d.makeBuffer(bytes: $0.baseAddress! + off,
                                   length: count * 4,
                                   options: .storageModeShared) })
            else { continue }
            m.streams[nm] = StreamGPU(buffer: b, size: max(1, size),
                                      instanced: inst,
                                      count: count / max(1, size))
        }
        for _ in 0..<nt {
            let id = name(q)
            let s = (0..<4).map { UInt32(u32(q + 32 + 4 * $0)) }
            let off = u32(q + 48), len = u32(q + 52)
            var t = SceneRenderer.ShaderTexture(data: Data(), sampling: s)
            if per == 72 {
                let code = u32(q + 56)
                t.format = ["png", "rgba8", "rgba16f", "rgba32f"][
                    min(3, code & 0xff)]
                t.srgb = code & 0x100 != 0
                t.width = u32(q + 60)
                t.height = u32(q + 64)
                t.faces = u32(q + 68)
            }
            q += per
            guard off + len <= n else { continue }
            t.data = data.subdata(in: off..<(off + len))
            m.shaderTextures[id] = t
        }
        if ni > 0, idxAt + ni * 4 <= n {
            m.streamIndices = data.withUnsafeBytes {
                d.makeBuffer(bytes: $0.baseAddress! + idxAt, length: ni * 4,
                             options: .storageModeShared)
            }
            m.streamIndexCount = ni
        }
        return true
    }
}
