import CoreGraphics
import Foundation
import Metal

/// Draws a background for each game that has no artwork, with the graphics chip. The scenes are in app/Scenes.metal.
struct Scenery: @unchecked Sendable {  // Metal's queue and pipeline can be used from every thread
    /// One picture: a scene in a mood. The same three numbers always give the same picture.
    struct Look: Hashable, Codable, Sendable {
        var scene: Int
        var mood: Int
        var seed: Int

        static func random() -> Look {
            Look(scene: .random(in: 0..<Scenery.scenes), mood: .random(in: 0..<Scenery.moods.count), seed: .random(in: 1...9999))
        }

        /// One that differs from those of the other games as much as possible.
        static func random(unlike others: [Look], hue: Double? = nil) -> Look {
            func rarest(_ all: Range<Int>, _ used: [Int]) -> Int {
                let counts = all.map { number in used.filter { $0 == number }.count }, least = counts.min() ?? 0
                return all.filter { counts[$0 - all.lowerBound] == least }.randomElement() ?? all.lowerBound
            }
            var look = random()
            look.scene = rarest(0..<Scenery.scenes, others.map(\.scene))
            look.mood = hue.map(Scenery.mood) ?? rarest(0..<Scenery.moods.count, others.map(\.mood))
            return look
        }
    }

    struct Mood: Sendable {
        let light: SIMD4<Float>, hot: SIMD4<Float>, lamp: SIMD4<Float>
        /// Where its colour is on the wheel, from 0 to 1. Nil for one without a clear colour.
        let hue: Double?
    }

    /// Those that chance chooses from. Steam has two more for itself.
    static let scenes = 10
    private static let allScenes = 12
    static let moods = [
        Mood(light: [1.00, 0.23, 0.03, 0], hot: [1.20, 0.62, 0.16, 0], lamp: [0.30, 0.33, 0.40, 0], hue: 0.06),  // ember
        Mood(light: [0.04, 0.36, 0.95, 0], hot: [0.45, 1.00, 1.30, 0], lamp: [0.33, 0.35, 0.40, 0], hue: 0.57),  // ice
        Mood(light: [0.02, 0.52, 0.27, 0], hot: [0.55, 1.20, 0.60, 0], lamp: [0.32, 0.36, 0.36, 0], hue: 0.41),  // forest
        Mood(light: [0.95, 0.03, 0.06, 0], hot: [1.30, 0.36, 0.26, 0], lamp: [0.33, 0.33, 0.38, 0], hue: 0.99),  // blood
        Mood(light: [0.85, 0.42, 0.05, 0], hot: [1.30, 1.00, 0.45, 0], lamp: [0.38, 0.36, 0.33, 0], hue: 0.11),  // gold
        Mood(light: [0.90, 0.05, 0.34, 0], hot: [1.30, 0.50, 0.70, 0], lamp: [0.32, 0.33, 0.42, 0], hue: 0.93),  // rose
        Mood(light: [0.06, 0.13, 0.95, 0], hot: [0.40, 0.65, 1.45, 0], lamp: [0.34, 0.35, 0.40, 0], hue: 0.63),  // cobalt
        Mood(light: [0.40, 0.62, 0.02, 0], hot: [1.00, 1.25, 0.35, 0], lamp: [0.34, 0.36, 0.34, 0], hue: 0.22),  // acid
        Mood(light: [0.00, 0.42, 0.50, 0], hot: [1.35, 0.62, 0.22, 0], lamp: [0.32, 0.36, 0.40, 0], hue: 0.50),  // sea, with fire in it
        Mood(light: [0.40, 0.46, 0.58, 0], hot: [1.10, 1.15, 1.25, 0], lamp: [0.36, 0.37, 0.40, 0], hue: nil),  // moon
    ]

    /// The mood that fits an icon best.
    static func mood(for hue: Double) -> Int {
        func away(_ other: Double) -> Double { min(abs(hue - other), 1 - abs(hue - other)) }
        return moods.indices.filter { moods[$0].hue != nil }.min { away(moods[$0].hue!) < away(moods[$1].hue!) } ?? 0
    }

    private struct Wish {
        var view: SIMD4<Float>
        var light: SIMD4<Float>, hot: SIMD4<Float>, lamp: SIMD4<Float>
        var aspect: Float
        var scene: Int32
        var seed: Float
        var turn: Float = 0
        var fine: Int32 = 4
    }

    private let queue: any MTLCommandQueue
    private let pipeline: any MTLComputePipelineState
    /// The same with quick arithmetic, for films. Nobody sees its small faults in something that moves.
    private let quick: any MTLComputePipelineState

    /// Nil when the scenes are missing. The window is plain black then.
    init?(scenes: URL?) {
        guard let scenes, let text = try? String(contentsOf: scenes, encoding: .utf8), let device = MTLCreateSystemDefaultDevice(),
              let queue = device.makeCommandQueue(), let draw = try? device.makeLibrary(source: text, options: Self.exact).makeFunction(name: "draw"),
              let pipeline = try? device.makeComputePipelineState(function: draw),
              let quickly = try? device.makeLibrary(source: text, options: nil).makeFunction(name: "draw"),
              let quick = try? device.makeComputePipelineState(function: quickly)
        else { return nil }
        (self.queue, self.pipeline, self.quick) = (queue, pipeline, quick)
    }

    /// Slopes come from tiny differences, so no digit may be lost for speed.
    private static var exact: MTLCompileOptions {
        let options = MTLCompileOptions()
        options.mathMode = .safe
        return options
    }

    /// The veil of the first start.
    static let first = Look(scene: 0, mood: 0, seed: 4)
    /// Steam's own: the wheels of a great engine. The other one is steam on black, to lay over it.
    static let steam = Look(scene: 10, mood: 0, seed: 1)
    static func mist(_ number: Int) -> Look { Look(scene: 11, mood: 0, seed: 40 + number * 37) }
    /// The part of a picture that a box on the shelf shows, with the light in it.
    static let box = CGRect(x: 0.54, y: 0.02, width: 0.40, height: 0.96)

    static let shared = Scenery(scenes: Bundle.main.url(forResource: "Scenes", withExtension: "metal"))

    /// Draws the engine as it stands when its wheels have turned so far. It does so for every picture of a film, so it looks less
    /// closely than for one that stays.
    func drawEngine(turned: Float, into texture: any MTLTexture, with commands: any MTLCommandBuffer) {
        encode(Self.steam, into: texture, with: commands, part: CGRect(x: 0, y: 0, width: 1, height: 1), aspect: 1.6, turned: turned, fine: 1)
    }

    private func encode(
        _ look: Look, into texture: any MTLTexture, with commands: any MTLCommandBuffer, part: CGRect, aspect: Double, turned: Float = 0, fine: Int32 = 4
    ) {
        let mood = Self.moods[look.mood % Self.moods.count]
        var wish = Wish(
            view: [Float(part.minX), Float(part.minY), Float(part.width), Float(part.height)], light: mood.light, hot: mood.hot, lamp: mood.lamp,
            aspect: Float(aspect), scene: Int32(look.scene % Self.allScenes), seed: Float(look.seed) * 0.173, turn: turned, fine: fine)
        guard let encoder = commands.makeComputeCommandEncoder() else { return }
        let pipeline = fine == 4 ? pipeline : quick
        encoder.setComputePipelineState(pipeline)
        encoder.setTexture(texture, index: 0)
        encoder.setBytes(&wish, length: MemoryLayout<Wish>.stride, index: 0)
        let group = MTLSize(width: pipeline.threadExecutionWidth, height: pipeline.maxTotalThreadsPerThreadgroup / pipeline.threadExecutionWidth, depth: 1)
        encoder.dispatchThreads(MTLSize(width: texture.width, height: texture.height, depth: 1), threadsPerThreadgroup: group)
        encoder.endEncoding()
    }

    /// Draws all of it, or only a part, given from 0 to 1. Takes some milliseconds, so not for the main thread.
    func picture(of look: Look, width: Int, height: Int, part: CGRect = CGRect(x: 0, y: 0, width: 1, height: 1), aspect: Double = 1.6) -> CGImage? {
        let device = queue.device, row = width * 4
        let kind = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm, width: width, height: height, mipmapped: false)
        kind.usage = .shaderWrite
        kind.storageMode = .shared
        guard let texture = device.makeTexture(descriptor: kind), let commands = queue.makeCommandBuffer() else { return nil }
        encode(look, into: texture, with: commands, part: part, aspect: aspect)
        commands.commit()
        commands.waitUntilCompleted()
        guard commands.status == .completed else { return nil }

        var bytes = Data(count: row * height)
        bytes.withUnsafeMutableBytes { texture.getBytes($0.baseAddress!, bytesPerRow: row, from: MTLRegionMake2D(0, 0, width, height), mipmapLevel: 0) }
        return CGDataProvider(data: bytes as CFData).flatMap {
            CGImage(
                width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: row, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue), provider: $0, decode: nil, shouldInterpolate: true,
                intent: .defaultIntent)
        }
    }
}
