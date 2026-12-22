import AppKit
import Metal
import MetalKit
import simd

/// Draws a 3-D composition (DESIGN §6c) with Metal: its meshes from the
/// core's decoded copies (.vmesh), its Gaussians from theirs (.vsplat),
/// mapped from the managed cache as the core laid them out -- nothing
/// parsed but a header. Built once a file, kept by path while the scene
/// shows it. Gaussians are sorted back to front off the main thread when
/// the view moves (a counting sort of their depths: O(n)); a frame drawn
/// meanwhile uses the order before.
@MainActor
final class SceneRenderer {
    enum Shading: String, CaseIterable, Sendable {
        case wireframe, clay, rendered
    }

    struct MeshGPU {
        var vertices: MTLBuffer
        var indices: MTLBuffer
        /// Its vertices' colours (4 u16 each), or none.
        var colors: MTLBuffer?
        var parts: [(first: Int, count: Int, color: SIMD4<Float>,
                     metallic: Float, roughness: Float, texture: MTLTexture?,
                     doubleSided: Bool, backSide: Bool,
                     emissive: SIMD3<Float>, blend: Int)]
        /// A SHADED mesh's (SceneShaded.swift): its raw streams by name,
        /// their indices, what they make, its instances, each part's
        /// draw, the pictures its shaders sample.
        var streams: [String: StreamGPU] = [:]
        var streamIndices: MTLBuffer?
        var streamIndexCount = 0
        var drawMode = "triangles"
        var instances = 0
        var draws: [(first: Int, count: Int)] = []
        var shaderTextures: [String: ShaderTexture] = [:]
    }

    /// A picture a shader samples (the core's MeshShaderTexture): a PNG,
    /// or raw pixels -- rgba8, rgba16f, rgba32f -- one face or a cube's
    /// six, its rows as WebGL's.
    struct ShaderTexture {
        var data: Data
        var sampling: [UInt32]
        var format = "png"
        var width = 0, height = 0, faces = 1
        var srgb = false
    }

    struct StreamGPU {
        var buffer: MTLBuffer
        var size: Int
        var instanced: Bool
        var count: Int
    }

    final class SplatGPU {
        let buffer: MTLBuffer
        let count: Int
        var order: MTLBuffer
        /// A MOVING cloud's motion rows (splats.h), and its clip's length
        /// in seconds: drawn at a time 0..1, its order for that time.
        let motion: MTLBuffer?
        let duration: Double
        /// The view (and time) the order was sorted for, one sorting now.
        var sortedFor: simd_double4x4?
        var sortedAt: Float = 0
        var sorting = false
        init(buffer: MTLBuffer, count: Int, order: MTLBuffer,
             motion: MTLBuffer? = nil, duration: Double = 0) {
            self.buffer = buffer
            self.count = count
            self.order = order
            self.motion = motion
            self.duration = duration
        }
        /// Its time at frame `frame` of a scene at `rate`: its clip from
        /// the scene's start, held at its ends (scenes.cc's moving_time).
        func time(frame: Double, rate: Double) -> Float {
            guard motion != nil, duration > 0, rate > 0 else { return 0 }
            return Float(min(1, max(0, frame / rate / duration)))
        }
    }

    let device: MTLDevice
    private let queue: MTLCommandQueue
    private var meshFill: MTLRenderPipelineState?
    private var meshAlpha: MTLRenderPipelineState?
    private var meshAdd: MTLRenderPipelineState?
    private var gridPipe: MTLRenderPipelineState?
    private var linePipe: MTLRenderPipelineState?
    private var splatPipe: MTLRenderPipelineState?
    private var depthOn: MTLDepthStencilState?
    private var depthRead: MTLDepthStencilState?
    private var sampler: MTLSamplerState?
    private var meshes: [String: MeshGPU] = [:]
    private var splats: [String: SplatGPU] = [:]
    private var failed: Set<String> = []
    let loader: MTKTextureLoader
    /// Programs' draws (SceneShaded.swift).
    let shaded = ShadedDrawing()
    /// This frame's uniforms, bound again after a shaded draw took their
    /// place.
    var frameUniforms: FrameUniforms?
    /// Asked to draw again (a sort landed).
    var needsDisplay: (() -> Void)?

    static let colorFormat = MTLPixelFormat.bgra8Unorm

    /// What a frame is cleared to: the scene's background when rendered,
    /// else Blender's viewport grey.
    static func background(_ st: FrameState) -> SIMD3<Double> {
        st.shading == .rendered ? st.plan.background
            : SIMD3(0.235, 0.235, 0.235)
    }
    static let depthFormat = MTLPixelFormat.depth32Float
    static let samples = 4

    init?() {
        guard let d = MTLCreateSystemDefaultDevice(),
              let q = d.makeCommandQueue() else { return nil }
        device = d
        queue = q
        loader = MTKTextureLoader(device: d)
        do {
            let lib = try d.makeLibrary(source: SceneShaders.source,
                                        options: nil)
            func pipe(_ v: String, _ f: String, blend: Bool,
                      premultiplied: Bool = true,
                      additive: Bool = false) throws
                -> MTLRenderPipelineState {
                let p = MTLRenderPipelineDescriptor()
                p.vertexFunction = lib.makeFunction(name: v)
                p.fragmentFunction = lib.makeFunction(name: f)
                p.colorAttachments[0].pixelFormat = Self.colorFormat
                p.depthAttachmentPixelFormat = Self.depthFormat
                p.rasterSampleCount = Self.samples
                if blend {
                    let c = p.colorAttachments[0]!
                    c.isBlendingEnabled = true
                    c.sourceRGBBlendFactor = premultiplied && !additive
                        ? .one : .sourceAlpha
                    // Added: what is behind kept whole (a beam's glow).
                    c.destinationRGBBlendFactor = additive
                        ? .one : .oneMinusSourceAlpha
                    c.sourceAlphaBlendFactor = .one
                    c.destinationAlphaBlendFactor = .oneMinusSourceAlpha
                }
                return try d.makeRenderPipelineState(descriptor: p)
            }
            meshFill = try pipe("mesh_vertex", "mesh_fragment", blend: false)
            meshAlpha = try pipe("mesh_vertex", "mesh_fragment", blend: true,
                                 premultiplied: false)
            meshAdd = try pipe("mesh_vertex", "mesh_fragment", blend: true,
                               additive: true)
            gridPipe = try pipe("grid_vertex", "grid_fragment", blend: true)
            linePipe = try pipe("line_vertex", "line_fragment", blend: true)
            splatPipe = try pipe("splat_vertex", "splat_fragment",
                                 blend: true)
        } catch {
            NSLog("scene shaders: \(error)")
            return nil
        }
        let ds = MTLDepthStencilDescriptor()
        ds.depthCompareFunction = .less
        ds.isDepthWriteEnabled = true
        depthOn = d.makeDepthStencilState(descriptor: ds)
        let dr = MTLDepthStencilDescriptor()
        dr.depthCompareFunction = .lessEqual
        dr.isDepthWriteEnabled = false
        depthRead = d.makeDepthStencilState(descriptor: dr)
        let sd = MTLSamplerDescriptor()
        sd.minFilter = .linear
        sd.magFilter = .linear
        sd.mipFilter = .linear
        sd.sAddressMode = .repeat
        sd.tAddressMode = .repeat
        sampler = d.makeSamplerState(descriptor: sd)
    }

    // MARK: Resources

    /// A .vmesh made GPU buffers (the core's layout: mesh3d.h).
    func mesh(_ path: String) -> MeshGPU? {
        if let m = meshes[path] { return m }
        guard !failed.contains(path),
              let data = try? Data(contentsOf: URL(fileURLWithPath: path),
                                   options: .alwaysMapped),
              data.count >= 48 else {
            failed.insert(path)
            return nil
        }
        func u32(_ at: Int) -> Int {
            Int(data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: at,
                                                        as: UInt32.self) })
        }
        func f32(_ at: Int) -> Float {
            data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: at,
                                                    as: Float.self) }
        }
        // Version 2 has its vertices' colours, 3 a shader's streams
        // (mesh3d.h).
        let version = u32(4)
        guard u32(0) == 0x48534D56, (1...3).contains(version) else {
            failed.insert(path)
            return nil
        }
        let np = u32(8), nv = u32(12), ni = u32(16)
        let vertsAt = (48 + 64 * np + 15) & ~15
        let idxAt = vertsAt + nv * 32
        // A shaded mesh of points or lines has no triangles.
        guard idxAt + ni * 4 <= data.count, nv > 0,
              ni > 0 || version == 3,
              let vb = data.withUnsafeBytes({
                  device.makeBuffer(bytes: $0.baseAddress! + vertsAt,
                                    length: nv * 32,
                                    options: .storageModeShared) }),
              let ib = data.withUnsafeBytes({
                  device.makeBuffer(bytes: $0.baseAddress! + idxAt,
                                    length: max(4, ni * 4),
                                    options: .storageModeShared) })
        else {
            failed.insert(path)
            return nil
        }
        var parts: [(first: Int, count: Int, color: SIMD4<Float>,
                     metallic: Float, roughness: Float, texture: MTLTexture?,
                     doubleSided: Bool, backSide: Bool,
                     emissive: SIMD3<Float>, blend: Int)] = []
        for i in 0..<np {
            let at = 48 + 64 * i
            let toff = u32(at + 8), tlen = u32(at + 12), ttype = u32(at + 16)
            var tex: MTLTexture?
            if ttype != 0, tlen > 0, toff + tlen <= data.count {
                let bytes = data.subdata(in: toff..<(toff + tlen))
                tex = try? loader.newTexture(
                    data: bytes,
                    options: [.SRGB: true, .generateMipmaps: true,
                              .textureStorageMode:
                                  MTLStorageMode.private.rawValue])
            }
            parts.append((first: u32(at), count: u32(at + 4),
                          color: SIMD4(f32(at + 24), f32(at + 28),
                                       f32(at + 32), f32(at + 36)),
                          metallic: f32(at + 40), roughness: f32(at + 44),
                          texture: tex, doubleSided: u32(at + 20) & 1 == 1,
                          backSide: u32(at + 20) & 2 == 2,
                          emissive: SIMD3(f32(at + 48), f32(at + 52),
                                          f32(at + 56)),
                          blend: Int((u32(at + 20) >> 2) & 3)))
        }
        var colors: MTLBuffer?
        if version >= 2, u32(44) > 0 {
            let at = u32(44)
            guard at + nv * 8 <= data.count,
                  let cb = data.withUnsafeBytes({
                      device.makeBuffer(bytes: $0.baseAddress! + at,
                                        length: nv * 8,
                                        options: .storageModeShared) })
            else {
                failed.insert(path)
                return nil
            }
            colors = cb
        }
        var m = MeshGPU(vertices: vb, indices: ib, colors: colors,
                        parts: parts)
        if version == 3, !Self.readStreams(data, device: device, into: &m) {
            failed.insert(path)
            return nil
        }
        meshes[path] = m
        return m
    }

    /// A .vsplat made a GPU buffer (splats.h's layout), its order first
    /// as read.
    func splat(_ path: String) -> SplatGPU? {
        if let s = splats[path] { return s }
        guard !failed.contains(path),
              let data = try? Data(contentsOf: URL(fileURLWithPath: path),
                                   options: .alwaysMapped),
              data.count >= 48 else {
            failed.insert(path)
            return nil
        }
        let magic = data.withUnsafeBytes {
            $0.loadUnaligned(fromByteOffset: 0, as: UInt32.self) }
        let n = Int(data.withUnsafeBytes {
            $0.loadUnaligned(fromByteOffset: 8, as: UInt32.self) })
        guard magic == 0x4C505356, n > 0, 48 + n * 64 <= data.count,
              let b = data.withUnsafeBytes({
                  device.makeBuffer(bytes: $0.baseAddress! + 48,
                                    length: n * 64,
                                    options: .storageModeShared) }),
              let o = device.makeBuffer(length: n * 4,
                                        options: .storageModeShared)
        else {
            failed.insert(path)
            return nil
        }
        let order = o.contents().bindMemory(to: UInt32.self, capacity: n)
        for i in 0..<n { order[i] = UInt32(i) }
        // Moving (flags bit 0, at 12): its duration in the bounds' slot 6
        // (at 40), its motion rows after the Gaussians'.
        let flags = data.withUnsafeBytes {
            $0.loadUnaligned(fromByteOffset: 12, as: UInt32.self) }
        var motion: MTLBuffer?
        var duration = 0.0
        if flags & 1 != 0 {
            guard 48 + n * 128 <= data.count,
                  let m = data.withUnsafeBytes({
                      device.makeBuffer(bytes: $0.baseAddress! + 48 + n * 64,
                                        length: n * 64,
                                        options: .storageModeShared) })
            else {
                failed.insert(path)
                return nil
            }
            motion = m
            duration = Double(data.withUnsafeBytes {
                $0.loadUnaligned(fromByteOffset: 40, as: Float.self) })
        }
        let s = SplatGPU(buffer: b, count: n, order: o, motion: motion,
                         duration: duration)
        splats[path] = s
        return s
    }

    /// Back to front for `view` (its model's matrix on its points), off
    /// the main thread; drawn again when done.
    private func sort(_ s: SplatGPU, view: simd_double4x4,
                      model: simd_double4x4, time: Float = 0) {
        guard !s.sorting else { return }
        if let was = s.sortedFor, Self.near(was, view * model),
           s.sortedAt == time { return }
        s.sorting = true
        let job = sortJob(s, key: view * model, time: time)
        let key = view * model
        Task { @MainActor [weak self] in
            let made = await Task.detached(priority: .userInitiated) {
                job.run()
            }.value
            if let b = made.buffer { s.order = b }
            s.sortedFor = key
            s.sortedAt = time
            s.sorting = false
            self?.needsDisplay?()
        }
    }

    private func sortJob(_ s: SplatGPU, key: simd_double4x4,
                         time: Float) -> SortJob {
        let mv = Self.f4(key)
        return SortJob(points: s.buffer.contents(), count: s.count,
                       row: SIMD4<Float>(mv.columns.0.z, mv.columns.1.z,
                                         mv.columns.2.z, mv.columns.3.z),
                       device: device,
                       motion: s.motion.map { UnsafeRawPointer($0.contents()) },
                       time: time)
    }

    /// A counting sort of a cloud's depths on 16 bits of them -- farthest
    /// first -- made off the main thread (its points read in place).
    struct SortJob: @unchecked Sendable {
        let points: UnsafeMutableRawPointer
        let count: Int
        let row: SIMD4<Float>
        let device: MTLDevice
        /// A moving cloud's motion rows and the time drawn: sorted by
        /// where each centre is then (the shader's move).
        var motion: UnsafeRawPointer? = nil
        var time: Float = 0

        struct Made: @unchecked Sendable { let buffer: MTLBuffer? }

        func run() -> Made {
            var depth = [Float](repeating: 0, count: count)
            var lo = Float.greatestFiniteMagnitude, hi = -lo
            for i in 0..<count {
                var p = points.loadUnaligned(fromByteOffset: i * 64,
                                             as: SIMD4<Float>.self)
                if let motion {
                    let vf = motion.loadUnaligned(fromByteOffset: i * 64,
                                                  as: SIMD4<Float>.self)
                    let dt = time - vf.w
                    let v = dt >= 0 ? vf : motion.loadUnaligned(
                        fromByteOffset: i * 64 + 16, as: SIMD4<Float>.self)
                    let ad = abs(dt)
                    p.x += v.x * ad
                    p.y += v.y * ad
                    p.z += v.z * ad
                }
                let z = simd_dot(row, SIMD4(p.x, p.y, p.z, 1))
                depth[i] = z
                lo = min(lo, z)
                hi = max(hi, z)
            }
            let scale = hi > lo ? 65535 / (hi - lo) : 0
            var counts = [Int](repeating: 0, count: 65537)
            var keys = [UInt16](repeating: 0, count: count)
            for i in 0..<count {
                // View z is negative in front: the most negative farthest.
                let k = UInt16(min(65535, max(0, (depth[i] - lo) * scale)))
                keys[i] = k
                counts[Int(k) + 1] += 1
            }
            for i in 1..<counts.count { counts[i] += counts[i - 1] }
            guard let out = device.makeBuffer(length: count * 4,
                                              options: .storageModeShared)
            else { return Made(buffer: nil) }
            let order = out.contents().bindMemory(to: UInt32.self,
                                                  capacity: count)
            for i in 0..<count {
                let k = Int(keys[i])
                order[counts[k]] = UInt32(i)
                counts[k] += 1
            }
            return Made(buffer: out)
        }
    }

    private static func near(_ a: simd_double4x4,
                             _ b: simd_double4x4) -> Bool {
        for c in 0..<4 {
            if simd_length(a[c] - b[c]) > 1e-4 { return false }
        }
        return true
    }

    // MARK: Drawing

    /// Everything a frame needs, from the viewport.
    struct FrameState {
        var plan: ScenePlan
        var frame: Double
        var view: simd_double4x4
        var projection: simd_double4x4
        var eye: SIMD3<Double>
        var ortho: Bool
        var orthoHeight: Double
        var fov: Double
        var shading: Shading
        var selection: Set<String>
        var overrides: [String: ScenePlan.Transform]
        var helpers: Bool          // grid, cameras, lights (not a grab)
        var throughCamera: String  // a camera looked through: not drawn
    }

    struct FrameUniforms {
        var viewProj: simd_float4x4
        var view: simd_float4x4
        var eye: SIMD4<Float>
        var viewport: SIMD4<Float>
        var background: SIMD4<Float>
        var lightDir: (SIMD4<Float>, SIMD4<Float>, SIMD4<Float>,
                       SIMD4<Float>)
        var lightColor: (SIMD4<Float>, SIMD4<Float>, SIMD4<Float>,
                         SIMD4<Float>)
        var shading: UInt32
        var lights: UInt32
        var gridFade: Float
        var pad: Float
    }

    struct DrawUniforms {
        var model: simd_float4x4
        var normalMatrix: simd_float4x4
        var color: SIMD4<Float>
        var params: SIMD4<Float>
        var extra: SIMD4<Float> = .zero
    }

    /// One frame into `pass` (its colour and depth targets `size` pixels).
    func encode(_ st: FrameState, size: CGSize,
                into enc: MTLRenderCommandEncoder) {
        guard size.width > 0, size.height > 0 else { return }
        let viewProj = st.projection * st.view
        let w = Double(size.width), h = Double(size.height)
        let focalY = st.ortho ? h / max(1e-6, st.orthoHeight)
            : h / (2 * tan(st.fov * .pi / 360))
        var fu = FrameUniforms(
            viewProj: Self.f4(viewProj),
            view: Self.f4(st.view),
            eye: SIMD4(Float(st.eye.x), Float(st.eye.y), Float(st.eye.z),
                       st.ortho ? 1 : 0),
            viewport: SIMD4(Float(w), Float(h), Float(focalY),
                            Float(focalY)),
            background: SIMD4(SIMD3<Float>(st.plan.background), 1),
            lightDir: (.zero, .zero, .zero, .zero),
            lightColor: (.zero, .zero, .zero, .zero),
            shading: st.shading == .clay ? 0
                : st.shading == .rendered ? 1 : 2,
            lights: 0,
            gridFade: Float(max(60, simd_length(st.eye) * 6)),
            pad: 0)
        // The scene's lights (four at most); none: a sun and a fill.
        var dirs: [SIMD4<Float>] = [], cols: [SIMD4<Float>] = []
        for o in st.plan.objects where o.kind == "light" && o.visible {
            guard dirs.count < 4 else { break }
            let m = st.plan.world(o.id, at: st.frame, override: st.overrides)
            let pos = SIMD3<Float>(Float(m[3].x), Float(m[3].y),
                                   Float(m[3].z))
            let down = -simd_normalize(SIMD3<Float>(Float(m[2].x),
                                                    Float(m[2].y),
                                                    Float(m[2].z)))
            let c = SIMD3<Float>(o.lightColor)
            if o.lightType == "sun" {
                dirs.append(SIMD4(down, 1))
                cols.append(SIMD4(c * Float(min(o.lightPower, 20) / 4), 1))
            } else {
                dirs.append(SIMD4(pos, 2))
                // Watts to a brightness: Blender's 1000 W point at ~5 m
                // lights its cube about as a sun of 3.
                cols.append(SIMD4(c * Float(o.lightPower / 12), 1))
            }
        }
        if dirs.isEmpty {
            dirs = [SIMD4(simd_normalize(SIMD3<Float>(-0.4, 0.6, -0.7)), 1),
                    SIMD4(simd_normalize(SIMD3<Float>(0.6, -0.2, -0.3)), 1)]
            cols = [SIMD4(2.4, 2.35, 2.2, 1), SIMD4(0.5, 0.55, 0.6, 1)]
        }
        withUnsafeMutableBytes(of: &fu.lightDir) { p in
            for (i, d) in dirs.enumerated() {
                p.storeBytes(of: d, toByteOffset: i * 16, as: SIMD4<Float>.self)
            }
        }
        withUnsafeMutableBytes(of: &fu.lightColor) { p in
            for (i, c) in cols.enumerated() {
                p.storeBytes(of: c, toByteOffset: i * 16, as: SIMD4<Float>.self)
            }
        }
        fu.lights = UInt32(dirs.count)
        frameUniforms = fu
        enc.setVertexBytes(&fu, length: MemoryLayout<FrameUniforms>.stride,
                           index: 1)
        enc.setFragmentBytes(&fu, length: MemoryLayout<FrameUniforms>.stride,
                             index: 1)
        enc.setFragmentSamplerState(sampler, index: 0)

        // Meshes and primitives: the opaque parts, then (after the grid)
        // those drawn over what is behind them.
        if let meshFill {
            enc.setRenderPipelineState(meshFill)
            enc.setDepthStencilState(depthOn)
            enc.setTriangleFillMode(st.shading == .wireframe ? .lines : .fill)
            drawMeshes(enc, st, blended: false)
            enc.setTriangleFillMode(.fill)
        }

        // The floor's grid, under what is transparent.
        if st.helpers, let gridPipe {
            enc.setRenderPipelineState(gridPipe)
            enc.setDepthStencilState(depthRead)
            enc.drawPrimitives(type: .triangle, vertexStart: 0,
                               vertexCount: 6)
        }

        // What is drawn over what is behind it: by its alpha, or added (a
        // beam, a glow), far to near, read against the depth unwritten.
        if st.shading != .wireframe {
            enc.setDepthStencilState(depthRead)
            drawMeshes(enc, st, blended: true)
        }

        // Gaussians, back to front over the opaque.
        if let splatPipe {
            for o in st.plan.objects where o.visible && !o.missing {
                guard let path = o.splatPath, let s = splat(path) else {
                    continue
                }
                let model = st.plan.world(o.id, at: st.frame,
                                          override: st.overrides)
                let t = s.time(frame: st.frame, rate: st.plan.rate)
                sort(s, view: st.view, model: model, time: t)
                var du = DrawUniforms(model: Self.f4(model),
                                      normalMatrix: matrix_identity_float4x4,
                                      color: .one,
                                      params: SIMD4(t, s.motion != nil ? 1 : 0,
                                                    0, 0))
                enc.setRenderPipelineState(splatPipe)
                enc.setDepthStencilState(depthRead)
                enc.setCullMode(.none)
                enc.setVertexBuffer(s.buffer, offset: 0, index: 0)
                enc.setVertexBytes(&du, length: MemoryLayout<DrawUniforms>
                                       .stride, index: 2)
                enc.setVertexBuffer(s.order, offset: 0, index: 3)
                // Its motion, or the rows themselves where it has none
                // (bound, never read: params.y 0).
                enc.setVertexBuffer(s.motion ?? s.buffer, offset: 0,
                                    index: 4)
                enc.drawPrimitives(type: .triangleStrip, vertexStart: 0,
                                   vertexCount: 4, instanceCount: s.count)
            }
        }

        // Helpers: cameras, lights, the selection's box.
        if st.helpers, let linePipe {
            let lines = helperLines(st)
            if !lines.isEmpty,
               let b = device.makeBuffer(bytes: lines,
                                         length: lines.count * 4,
                                         options: .storageModeShared) {
                enc.setRenderPipelineState(linePipe)
                enc.setDepthStencilState(depthRead)
                enc.setVertexBuffer(b, offset: 0, index: 0)
                enc.drawPrimitives(type: .line, vertexStart: 0,
                                   vertexCount: lines.count / 7 * 1)
            }
        }
    }

    /// Line vertices: x y z r g b a.
    /// The meshes' parts of one pass: the opaque (`blended` false, its
    /// pipeline set) or those drawn over what is behind them -- each with
    /// its own pipeline, far to near.
    private func drawMeshes(_ enc: MTLRenderCommandEncoder,
                            _ st: FrameState, blended: Bool) {
        var later: [(d: Double, draw: () -> Void)] = []
        let eye = st.eye
        for o in st.plan.objects where o.visible && !o.missing {
            guard let path = o.meshPath, let m = mesh(path) else {
                continue
            }
            let model = st.plan.world(o.id, at: st.frame,
                                      override: st.overrides)
            let selected = st.selection.contains(o.id)
            for (pi, part) in m.parts.enumerated() {
                // Drawn by its own program (SceneShaded.swift), where it
                // compiles here; else by its colour, as any part.
                if pi < o.shading.count, let sp = o.shading[pi],
                   let prog = st.plan.programs[sp.material],
                   pi < m.draws.count {
                    let blend = prog.blend != "none"
                    if blend != blended { continue }
                    let d = m.draws[pi]
                    let draw = { [self] in
                        let ok = drawShaded(enc, st, program: prog,
                                            material: sp.material, part: sp,
                                            draw: d, mesh: m, path: path,
                                            model: model)
                        restore(enc, blended: blended)
                        if !ok, part.count > 0 {
                            plainPart(enc, st, o, m, part, model: model,
                                      selected: selected, blended: blended)
                        }
                    }
                    if blended {
                        let c = model * SIMD4<Double>(0, 0, 0, 1)
                        later.append((simd_distance(SIMD3(c.x, c.y, c.z),
                                                    eye), draw))
                    } else {
                        draw()
                    }
                    continue
                }
                guard part.count > 0 else { continue }
                var color = part.color
                var emissive = part.emissive
                if let b = o.baseColor {
                    color = SIMD4<Float>(b)
                    emissive = SIMD3<Float>(o.emissive)
                }
                // Its own blend, or an object's colour of less than whole
                // alpha drawn by it.
                let blend = o.baseColor != nil
                    ? (color.w < 0.999 ? 1 : 0) : part.blend
                if (blend != 0) != blended { continue }
                var du = DrawUniforms(
                    model: Self.f4(model),
                    normalMatrix: Self.f4(Self.normalMatrix(model)),
                    color: color,
                    params: SIMD4(o.baseColor == nil ? part.metallic
                                      : Float(o.metallic),
                                  o.baseColor == nil ? part.roughness
                                      : Float(o.roughness),
                                  selected ? 1 : 0,
                                  part.texture != nil
                                      && o.baseColor == nil ? 1 : 0),
                    extra: SIMD4(m.colors != nil ? 1 : 0, emissive.x,
                                 emissive.y, emissive.z))
                let back = part.backSide
                let tex = part.texture
                let first = part.first, count = part.count
                let pipe = blend == 2 ? meshAdd : meshAlpha
                let draw = { [self] in
                    if blended, let pipe { enc.setRenderPipelineState(pipe) }
                    enc.setVertexBuffer(m.vertices, offset: 0, index: 0)
                    // Its colours, or the vertices (bound, never read).
                    enc.setVertexBuffer(m.colors ?? m.vertices, offset: 0,
                                        index: 3)
                    // Seen from inside alone (BackSide): its outward
                    // faces -- those the viewport counts front -- left.
                    enc.setCullMode(back ? .front : .none)
                    enc.setVertexBytes(&du, length: MemoryLayout<DrawUniforms>
                                           .stride, index: 2)
                    enc.setFragmentBytes(&du, length: MemoryLayout<DrawUniforms>
                                             .stride, index: 2)
                    enc.setFragmentTexture(tex, index: 0)
                    enc.drawIndexedPrimitives(
                        type: .triangle, indexCount: count,
                        indexType: .uint32, indexBuffer: m.indices,
                        indexBufferOffset: first * 4)
                    _ = self
                }
                if blended {
                    let c = model * SIMD4<Double>(0, 0, 0, 1)
                    later.append((simd_distance(SIMD3(c.x, c.y, c.z), eye),
                                  draw))
                } else {
                    draw()
                }
            }
        }
        for l in later.sorted(by: { $0.d > $1.d }) { l.draw() }
        enc.setCullMode(.none)
    }

    /// After a shaded draw: the meshes' own pipeline, depth, sides and
    /// this frame's uniforms where its buffers took their place.
    private func restore(_ enc: MTLRenderCommandEncoder, blended: Bool) {
        if !blended, let meshFill { enc.setRenderPipelineState(meshFill) }
        enc.setDepthStencilState(blended ? depthRead : depthOn)
        enc.setCullMode(.none)
        if var fu = frameUniforms {
            enc.setVertexBytes(&fu, length: MemoryLayout<FrameUniforms>
                                   .stride, index: 1)
            enc.setFragmentBytes(&fu, length: MemoryLayout<FrameUniforms>
                                     .stride, index: 1)
        }
        enc.setFragmentSamplerState(sampler, index: 0)
    }

    /// A shaded part whose program did not compile here: its colour.
    private func plainPart(_ enc: MTLRenderCommandEncoder, _ st: FrameState,
                           _ o: ScenePlan.Object, _ m: MeshGPU,
                           _ part: (first: Int, count: Int,
                                    color: SIMD4<Float>, metallic: Float,
                                    roughness: Float, texture: MTLTexture?,
                                    doubleSided: Bool, backSide: Bool,
                                    emissive: SIMD3<Float>, blend: Int),
                           model: simd_double4x4, selected: Bool,
                           blended: Bool) {
        var du = DrawUniforms(
            model: Self.f4(model),
            normalMatrix: Self.f4(Self.normalMatrix(model)),
            color: part.color,
            params: SIMD4(part.metallic, part.roughness, selected ? 1 : 0,
                          part.texture != nil ? 1 : 0),
            extra: SIMD4(m.colors != nil ? 1 : 0, part.emissive.x,
                         part.emissive.y, part.emissive.z))
        if blended, let meshAlpha { enc.setRenderPipelineState(meshAlpha) }
        enc.setVertexBuffer(m.vertices, offset: 0, index: 0)
        enc.setVertexBuffer(m.colors ?? m.vertices, offset: 0, index: 3)
        enc.setVertexBytes(&du, length: MemoryLayout<DrawUniforms>.stride,
                           index: 2)
        enc.setFragmentBytes(&du, length: MemoryLayout<DrawUniforms>.stride,
                             index: 2)
        enc.setFragmentTexture(part.texture, index: 0)
        enc.drawIndexedPrimitives(type: .triangle, indexCount: part.count,
                                  indexType: .uint32, indexBuffer: m.indices,
                                  indexBufferOffset: part.first * 4)
    }

    private func helperLines(_ st: FrameState) -> [Float] {
        var v: [Float] = []
        func seg(_ a: SIMD3<Double>, _ b: SIMD3<Double>,
                 _ c: SIMD4<Float>) {
            v += [Float(a.x), Float(a.y), Float(a.z), c.x, c.y, c.z, c.w]
            v += [Float(b.x), Float(b.y), Float(b.z), c.x, c.y, c.z, c.w]
        }
        let orange = SIMD4<Float>(1, 0.55, 0.1, 1)
        let grey = SIMD4<Float>(0.1, 0.1, 0.1, 0.9)
        let white = SIMD4<Float>(0.9, 0.9, 0.9, 0.9)
        for o in st.plan.objects where o.visible {
            let m = st.plan.world(o.id, at: st.frame, override: st.overrides)
            func p(_ x: Double, _ y: Double, _ z: Double) -> SIMD3<Double> {
                let q = m * SIMD4(x, y, z, 1)
                return SIMD3(q.x, q.y, q.z)
            }
            let sel = st.selection.contains(o.id)
            if o.kind == "camera", o.id != st.throughCamera {
                // A pyramid from its eye down its -Z, and a triangle on
                // top: Blender's camera.
                let c = sel ? orange : grey
                let d = 1.0, hh = d * tan(o.cameraFov * .pi / 360),
                    ww = hh * 16 / 9
                let e = p(0, 0, 0)
                let k = [p(-ww, -hh, -d), p(ww, -hh, -d), p(ww, hh, -d),
                         p(-ww, hh, -d)]
                for i in 0..<4 {
                    seg(e, k[i], c)
                    seg(k[i], k[(i + 1) % 4], c)
                }
                seg(p(-ww * 0.6, hh * 1.1, -d), p(ww * 0.6, hh * 1.1, -d), c)
                seg(p(-ww * 0.6, hh * 1.1, -d), p(0, hh * 1.6, -d), c)
                seg(p(ww * 0.6, hh * 1.1, -d), p(0, hh * 1.6, -d), c)
            } else if o.kind == "light" {
                let c = sel ? orange : white
                let r = 0.25
                for i in 0..<16 {
                    let a0 = Double(i) / 16 * 2 * .pi,
                        a1 = Double(i + 1) / 16 * 2 * .pi
                    seg(p(r * cos(a0), r * sin(a0), 0),
                        p(r * cos(a1), r * sin(a1), 0), c)
                    seg(p(r * cos(a0), 0, r * sin(a0)),
                        p(r * cos(a1), 0, r * sin(a1)), c)
                }
                // Where it shines: down its -Z.
                seg(p(0, 0, 0), p(0, 0, o.lightType == "point" ? -0.6 : -2),
                    c)
            } else if o.kind == "group" {
                let c = sel ? orange : white
                for a in [SIMD3<Double>(1, 0, 0), SIMD3(0, 1, 0),
                          SIMD3(0, 0, 1)] {
                    seg(p(-a.x, -a.y, -a.z), p(a.x, a.y, a.z), c)
                }
            }
            // The selection: its box.
            if sel, o.kind != "camera", o.kind != "light" {
                let b = o.ownBounds
                let lo = b.lo, hi = b.hi
                let cs = (0..<8).map { i in
                    p(i & 1 == 0 ? lo.x : hi.x, i & 2 == 0 ? lo.y : hi.y,
                      i & 4 == 0 ? lo.z : hi.z)
                }
                for (a, b) in [(0, 1), (2, 3), (4, 5), (6, 7), (0, 2), (1, 3),
                               (4, 6), (5, 7), (0, 4), (1, 5), (2, 6), (3, 7)] {
                    seg(cs[a], cs[b], orange)
                }
            }
        }
        return v
    }

    nonisolated static func f4(_ m: simd_double4x4) -> simd_float4x4 {
        simd_float4x4(columns: (SIMD4<Float>(m[0]), SIMD4<Float>(m[1]),
                                SIMD4<Float>(m[2]), SIMD4<Float>(m[3])))
    }

    static func normalMatrix(_ m: simd_double4x4) -> simd_double4x4 {
        let u = simd_double3x3(SIMD3(m[0].x, m[0].y, m[0].z),
                               SIMD3(m[1].x, m[1].y, m[1].z),
                               SIMD3(m[2].x, m[2].y, m[2].z))
        let n = u.inverse.transpose
        return simd_double4x4(columns: (SIMD4(n[0], 0), SIMD4(n[1], 0),
                                        SIMD4(n[2], 0), SIMD4(0, 0, 0, 1)))
    }

    /// A frame drawn into a picture of `size` pixels, the helpers left
    /// out: the viewport's Grab View, a 3-D asset's thumbnail. Its clouds
    /// sorted for this view first, here: a picture is drawn once.
    func picture(_ st: FrameState, size: CGSize) -> CGImage? {
        let w = Int(size.width), h = Int(size.height)
        guard w > 0, h > 0 else { return nil }
        for o in st.plan.objects where o.visible && !o.missing {
            guard let path = o.splatPath, let s = splat(path) else {
                continue
            }
            let model = st.plan.world(o.id, at: st.frame,
                                      override: st.overrides)
            let key = st.view * model
            let t = s.time(frame: st.frame, rate: st.plan.rate)
            if let was = s.sortedFor, Self.near(was, key),
               s.sortedAt == t { continue }
            let made = sortJob(s, key: key, time: t).run()
            if let b = made.buffer {
                s.order = b
                s.sortedFor = key
                s.sortedAt = t
            }
        }
        let cd = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: Self.colorFormat, width: w, height: h,
            mipmapped: false)
        cd.textureType = .type2DMultisample
        cd.sampleCount = Self.samples
        cd.usage = .renderTarget
        cd.storageMode = .private
        let rd = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: Self.colorFormat, width: w, height: h,
            mipmapped: false)
        rd.usage = [.renderTarget, .shaderRead]
        rd.storageMode = .shared
        let dd = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: Self.depthFormat, width: w, height: h,
            mipmapped: false)
        dd.textureType = .type2DMultisample
        dd.sampleCount = Self.samples
        dd.usage = .renderTarget
        dd.storageMode = .private
        guard let msaa = device.makeTexture(descriptor: cd),
              let resolve = device.makeTexture(descriptor: rd),
              let depth = device.makeTexture(descriptor: dd),
              let cb = queue.makeCommandBuffer() else { return nil }
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = msaa
        pass.colorAttachments[0].resolveTexture = resolve
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].storeAction = .multisampleResolve
        let bg = Self.background(st)
        pass.colorAttachments[0].clearColor = MTLClearColor(
            red: bg.x, green: bg.y, blue: bg.z, alpha: 1)
        pass.depthAttachment.texture = depth
        pass.depthAttachment.clearDepth = 1
        pass.depthAttachment.loadAction = .clear
        pass.depthAttachment.storeAction = .dontCare
        guard let enc = cb.makeRenderCommandEncoder(descriptor: pass) else {
            return nil
        }
        encode(st, size: size, into: enc)
        enc.endEncoding()
        cb.commit()
        cb.waitUntilCompleted()
        var bytes = [UInt8](repeating: 0, count: w * h * 4)
        resolve.getBytes(&bytes, bytesPerRow: w * 4,
                         from: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0)
        guard let ctx = CGContext(
            data: &bytes, width: w, height: h, bitsPerComponent: 8,
            bytesPerRow: w * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
            bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue
                | CGBitmapInfo.byteOrder32Little.rawValue) else {
            return nil
        }
        return ctx.makeImage()
    }

    func present(_ st: FrameState, in view: MTKView) {
        guard let pass = view.currentRenderPassDescriptor,
              let drawable = view.currentDrawable,
              let cb = queue.makeCommandBuffer(),
              let enc = cb.makeRenderCommandEncoder(descriptor: pass) else {
            return
        }
        encode(st, size: view.drawableSize, into: enc)
        enc.endEncoding()
        cb.present(drawable)
        cb.addCompletedHandler { cb in
            GPUClock.shared.note((cb.gpuEndTime - cb.gpuStartTime) * 1000)
        }
        cb.commit()
    }

    /// What a mesh's or a cloud's file is let go once the scene has gone.
    func forget(except keep: Set<String>) {
        meshes = meshes.filter { keep.contains($0.key) }
        splats = splats.filter { keep.contains($0.key) }
        failed = failed.filter { keep.contains($0) }
        shaded.forget(except: keep)
    }
}

/// The viewport's frames' GPU times, in ms (the snapshot hook's bench).
final class GPUClock: @unchecked Sendable {
    static let shared = GPUClock()
    private let lock = NSLock()
    private var times: [Double] = []
    func note(_ ms: Double) {
        lock.lock(); times.append(ms); lock.unlock()
    }
    /// Those noted since the last take.
    func take() -> [Double] {
        lock.lock(); defer { lock.unlock() }
        let t = times
        times = []
        return t
    }
}
