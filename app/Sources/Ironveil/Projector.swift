import AppKit
import MetalKit
import SwiftUI

/// Shows the backgrounds like a film that never ends, with app/Cinema.metal: the camera sways, a light wanders, the weather
/// changes, and Steam's wheels turn. It draws only while Ironveil is the app in front. Behind a game, it costs nothing.
@MainActor @Observable
final class Projector {
    enum Phase {
        /// Before the intro, during it, and afterwards.
        case dark, intro, open
    }

    /// A background that is ready to be shown.
    struct Reel: @unchecked Sendable {  // its textures never change
        let picture: any MTLTexture, soft: any MTLTexture
        /// As in the shader: 0 fills the window, 1 is artwork, 2 is Steam's engine.
        let kind: Int32
        let ratio: Float
        let tint: SIMD4<Float>
    }

    /// Chance, but fair: all kinds come once before one comes again, and never the same twice in a row.
    private struct Bag {
        private let all: ClosedRange<Int32>
        private var left: [Int32] = [], last: Int32?
        init(_ all: ClosedRange<Int32>) { self.all = all }

        mutating func next() -> Int32 {
            if left.isEmpty {
                left = all.shuffled()
                if left.last == last { left.swapAt(0, left.count - 1) }
            }
            last = left.popLast()
            return last ?? all.lowerBound
        }
    }

    private struct Wish {
        var tint = SIMD4<Float>(1, 0.5, 0.2, 0)
        var size = SIMD2<Float>(1, 1), sway = SIMD2<Float>(0, 0), mouse = SIMD2<Float>(0, 0)
        var ratio: Float = 1.6, zoom: Float = 1, time: Float = 0, progress: Float = 1, life: Float = 0, seed: Float = 0, focus: Float = 0
        var blend: Float = 0, intro: Float = -1
        var air: Int32 = 0, coming: Int32 = 0, kind: Int32 = 0, scrim: Int32 = 1
    }

    /// What Metal needs. Made once, away from the main thread, because it takes a moment.
    struct Machine: @unchecked Sendable {  // Metal's parts can be used from every thread
        let queue: any MTLCommandQueue, pipeline: any MTLRenderPipelineState
        let mist: any MTLTexture, haze: any MTLTexture, black: any MTLTexture, word: any MTLTexture
        /// Steam's engine, drawn anew for every picture.
        let engine: any MTLTexture

        init?(film: URL?) {
            guard let film, let text = try? String(contentsOf: film, encoding: .utf8), let device = MTLCreateSystemDefaultDevice(),
                  let queue = device.makeCommandQueue(), let library = try? device.makeLibrary(source: text, options: nil)
            else { return nil }
            let plan = MTLRenderPipelineDescriptor()
            plan.vertexFunction = library.makeFunction(name: "cinema_vertex")
            plan.fragmentFunction = library.makeFunction(name: "cinema")
            plan.colorAttachments[0].pixelFormat = .bgra8Unorm
            let dark = CGContext(
                data: nil, width: 4, height: 4, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)?.makeImage()
            guard let pipeline = try? device.makeRenderPipelineState(descriptor: plan), let dark,
                  let mist = Scenery.shared?.picture(of: Scenery.mist(1), width: 1120, height: 700),
                  let haze = Scenery.shared?.picture(of: Scenery.mist(2), width: 1120, height: 700)
            else { return nil }
            (self.queue, self.pipeline) = (queue, pipeline)
            guard let mist = Self.texture(of: mist, on: device), let haze = Self.texture(of: haze, on: device), let black = Self.texture(of: dark, on: device),
                  let word = Self.name().flatMap({ Self.texture(of: $0, on: device) })
            else { return nil }
            let wheels = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm, width: 1600, height: 1000, mipmapped: false)
            wheels.usage = [.shaderRead, .shaderWrite]
            wheels.storageMode = .private
            guard let engine = device.makeTexture(descriptor: wheels) else { return nil }
            (self.mist, self.haze, self.black, self.word, self.engine) = (mist, haze, black, word, engine)
        }

        /// Our name, white on black. In the intro, its letters are windows.
        private static func name() -> CGImage? {
            let font = NSFont.systemFont(ofSize: 250, weight: .heavy, width: .expanded)
            let text = NSAttributedString(string: "IRONVEIL", attributes: [.font: font, .kern: 34, .foregroundColor: CGColor(gray: 1, alpha: 1)])
            let line = CTLineCreateWithAttributedString(text), ink = CTLineGetBoundsWithOptions(line, .useGlyphPathBounds)
            let width = Int(ink.width) + 120, height = Int(ink.height) + 120
            guard let context = CGContext(
                data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)
            else { return nil }
            context.textPosition = CGPoint(x: 60 - ink.minX, y: 60 - ink.minY)
            CTLineDraw(line, context)
            return context.makeImage()
        }

        static func texture(of picture: CGImage, on device: any MTLDevice) -> (any MTLTexture)? {
            // Drawn once more, always in one order of colours. The loader mixes up red and blue in the pictures that macOS makes smaller.
            guard let context = CGContext(
                data: nil, width: picture.width, height: picture.height, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)
            else { return nil }
            context.draw(picture, in: CGRect(x: 0, y: 0, width: picture.width, height: picture.height))
            guard let plain = context.makeImage() else { return nil }
            return try? MTKTextureLoader(device: device).newTexture(cgImage: plain, options: [.SRGB: false, .generateMipmaps: true, .textureStorageMode: MTLStorageMode.private.rawValue])
        }

        func reel(of picture: CGImage, kind: Int32) -> Reel? {
            let ratio = Double(picture.width) / Double(picture.height), width = 96, height = max(8, Int(96 / ratio))
            var bytes = [UInt8](repeating: 0, count: width * height * 4)
            let space = CGColorSpace(name: CGColorSpace.sRGB)!, info = CGImageAlphaInfo.noneSkipLast.rawValue
            func small(_ body: (CGContext) -> Void) -> CGImage? {
                bytes.withUnsafeMutableBytes { memory in
                    guard let context = CGContext(data: memory.baseAddress, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: space, bitmapInfo: info)
                    else { return nil }
                    body(context)
                    return context.makeImage()
                }
            }
            _ = small { context in
                context.interpolationQuality = .high
                context.draw(picture, in: CGRect(x: 0, y: 0, width: width, height: height))
            }
            let tint = Self.tint(bytes)
            for _ in 0..<3 { Self.blur(&bytes, width: width, height: height) }
            guard let blurred = small({ _ in }), let soft = Self.texture(of: blurred, on: queue.device), let sharp = Self.texture(of: picture, on: queue.device)
            else { return nil }
            return Reel(picture: sharp, soft: soft, kind: kind, ratio: Float(ratio), tint: tint)
        }

        /// The strongest colour, as bright as it can be.
        private static func tint(_ bytes: [UInt8]) -> SIMD4<Float> {
            var best = SIMD4<Float>(1, 0.6, 0.3, 0), most: Float = 0
            for i in stride(from: 0, to: bytes.count, by: 4) {
                let c = SIMD4<Float>(Float(bytes[i]), Float(bytes[i + 1]), Float(bytes[i + 2]), 0) / 255
                let high = max(c.x, c.y, c.z), worth = high * (0.25 + high - min(c.x, c.y, c.z))
                if worth > most { (most, best) = (worth, c / max(high, 0.05)) }
            }
            return best
        }

        private static func blur(_ bytes: inout [UInt8], width: Int, height: Int) {
            for (step, line, length, lines) in [(4, width * 4, width, height), (width * 4, 4, height, width)] {
                for l in 0..<lines {
                    for channel in 0..<3 {
                        let from = l * line + channel
                        let old = (0..<length).map { Int(bytes[from + $0 * step]) }
                        for i in 0..<length {
                            var sum = 0
                            for k in -3...3 { sum += old[min(max(i + k, 0), length - 1)] }
                            bytes[from + i * step] = UInt8(sum / 7)
                        }
                    }
                }
            }
        }
    }

    private(set) var phase = Phase.dark
    /// Nothing moves by itself: while a game needs the power, or when the player has turned that off here or on the Mac.
    @ObservationIgnored var isCalm = false { didSet { screen.run() } }
    /// Whether one picture fades into the next, or takes its place at once.
    @ObservationIgnored var fades = true
    /// How much is in the air, from 0 to 1. It fades out when all comes to rest, or sparks would hang in the air.
    @ObservationIgnored private var stir: Float = 0
    /// The texts, buttons and boxes may come in.
    private(set) var hasArrived = false
    @ObservationIgnored let screen = Screen()
    @ObservationIgnored private var machine: Machine?
    @ObservationIgnored private lazy var starting = Task.detached(priority: .userInitiated) { Machine(film: Bundle.main.url(forResource: "Cinema", withExtension: "metal")) }
    @ObservationIgnored private var reel: Reel?
    @ObservationIgnored private var before: (any MTLTexture)?
    /// Our own time, which stands still while nobody looks. So the film goes on where it stopped.
    @ObservationIgnored private var moment = Double.random(in: 0..<200)
    @ObservationIgnored private var start = 0.0
    /// When the intro began.
    @ObservationIgnored private var introStart: Double?
    @ObservationIgnored private var weather = (now: Int32(0), next: Int32(1), since: 0.0)
    @ObservationIgnored private var seed = Float(0)
    @ObservationIgnored private var last = CACurrentMediaTime()
    @ObservationIgnored private var waiting: Reel?
    @ObservationIgnored private var airs = Bag(0...4)
    @ObservationIgnored private var known: [(key: String, reel: Reel)] = []
    @ObservationIgnored private var mouse = SIMD2<Float>(0, 0)
    @ObservationIgnored private var focus: Float = 0
    /// Where the mouse has moved the picture, in parts of the window.
    @ObservationIgnored var mouseGoal = SIMD2<Float>(0, 0) { didSet { screen.run() } }
    /// 1 puts the background out of focus, behind a page.
    @ObservationIgnored var focusGoal: Float = 0 { didSet { if focusGoal != oldValue { screen.run() } } }

    /// How long one weather lasts, how long it takes to change, and how long one picture fades into the next, in seconds.
    private static let spell = 17.0, turnOfWeather = 5.0, fade = 0.5
    /// When the texts come in, and when the intro is over.
    private static let arrival = 2.0, introEnd = 2.7

    init() { screen.projector = self }

    // MARK: Showing

    /// Gets a background ready, or takes one of the last few. `picture` runs away from the main thread.
    func reel(_ key: String, kind: Int32, picture: @escaping @Sendable () -> CGImage?) async -> Reel? {
        if let ready = known.first(where: { $0.key == key }) { return ready.reel }
        if machine == nil { machine = await starting.value }
        guard let machine else { return nil }
        guard let new = await Task.detached(priority: .userInitiated, operation: { picture().flatMap { machine.reel(of: $0, kind: kind) } }).value else { return nil }
        known = Array(([(key, new)] + known.filter { $0.key != key }).prefix(4))
        return new
    }

    func show(_ new: Reel) {
        guard phase == .open else { return waiting = new }
        before = snapshot()  // also in the middle of another change
        put(new)
    }

    private func put(_ new: Reel) {
        reel = new
        start = fades ? moment : moment - Self.fade
        seed = .random(in: 0..<60)
        // Another weather for every game, also when the player comes back to one.
        weather = (airs.next(), airs.next(), moment)
        screen.run()
    }

    // MARK: The intro

    /// Our name on black, with the living background in its letters. The camera flies through them into the library.
    func open(withIntro: Bool, isEmpty: Bool) async {
        guard phase == .dark else { return }
        guard withIntro else { return skip() }
        if machine == nil { machine = await starting.value }
        for _ in 0..<40 where waiting == nil && !isEmpty && phase == .dark { try? await Task.sleep(for: .milliseconds(50)) }  // slow artwork
        guard phase == .dark else { return }  // the player was faster
        guard let machine else { return skip() }
        phase = .intro
        put(waiting ?? Reel(picture: machine.black, soft: machine.black, kind: 0, ratio: 1.6, tint: [1, 0.6, 0.3, 0]))
        waiting = nil
        start = moment - Self.fade
        introStart = moment
        // The pictures drive it. Should there be none, for example because the window is covered, the library must come all the same.
        try? await Task.sleep(for: .seconds(4))
        if phase == .intro { skip() }
    }

    /// The player does not want to wait.
    func skip() {
        guard phase != .open else { return hasArrived = true }
        phase = .open
        introStart = nil
        if let waiting { put(waiting) }
        waiting = nil
        hasArrived = true
    }

    // MARK: Drawing

    /// Draws one picture. Returns whether something still moves, and whether it moves fast.
    func draw() -> (goesOn: Bool, isFast: Bool) {
        let now = CACurrentMediaTime(), step = min(now - last, 0.1), pull = Float(step)
        last = now
        let isAwake = !isCalm && (NSApp.isActive && screen.window?.occlusionState.contains(.visible) == true)
        let isChanging = moment - start < Self.fade || introStart != nil
        if isAwake || isChanging { moment += step }
        if let introStart {
            if moment - introStart > Self.arrival, !hasArrived { hasArrived = true }
            if moment - introStart > Self.introEnd {
                self.introStart = nil
                phase = .open
                if let waiting { show(waiting) }
                waiting = nil
            }
        }
        if moment - weather.since > Self.spell { weather = (weather.next, airs.next(), moment) }
        mouse += (mouseGoal - mouse) * (1 - exp(-pull * 4))
        focus += (focusGoal - focus) * (1 - exp(-pull * 9))
        if abs(focusGoal - focus) < 0.003 || !fades { focus = focusGoal }
        let calm: Float = isCalm && introStart == nil ? 0 : 1
        stir += (calm - stir) * (1 - exp(-pull * 5))
        if abs(calm - stir) < 0.01 { stir = calm }
        let away = mouseGoal - mouse, mouseRests = max(abs(away.x), abs(away.y)) < 0.0001
        if mouseRests { mouse = mouseGoal }
        guard let machine, reel != nil, let layer = screen.layer as? CAMetalLayer, layer.drawableSize.width > 1 else { return (introStart != nil, false) }
        if let drawable = layer.nextDrawable(), let commands = machine.queue.makeCommandBuffer() {
            encode(into: drawable.texture, with: commands, scrim: true)
            commands.present(drawable)
            commands.commit()
        }
        let isFast = isChanging || !mouseRests || focus != focusGoal
        return (isAwake || isFast || stir != calm, isFast)
    }

    /// The picture of this moment, without the dark parts behind the texts. The next change begins with it.
    private func snapshot() -> (any MTLTexture)? {
        guard let machine, reel != nil, let layer = screen.layer as? CAMetalLayer, layer.drawableSize.width > 1 else { return nil }
        let plan = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: .bgra8Unorm, width: Int(layer.drawableSize.width), height: Int(layer.drawableSize.height), mipmapped: false)
        plan.usage = [.renderTarget, .shaderRead]
        plan.storageMode = .private
        guard let texture = machine.queue.device.makeTexture(descriptor: plan), let commands = machine.queue.makeCommandBuffer() else { return nil }
        encode(into: texture, with: commands, scrim: false)
        commands.commit()
        return texture
    }

    func encode(into target: any MTLTexture, with commands: any MTLCommandBuffer, scrim: Bool) {
        guard let machine, let reel else { return }
        let time = moment - start, intro = introStart.map { moment - $0 }
        var wish = Wish()
        wish.tint = reel.tint
        wish.size = [Float(target.width), Float(target.height)]
        // Three slow swings whose lengths have no common measure, so the way of the camera never comes back to its beginning.
        wish.sway = [Float(0.011 * sin(moment * 0.170) + 0.005 * sin(moment * 0.411)), Float(0.008 * sin(moment * 0.137 + 1) + 0.004 * sin(moment * 0.353))]
        wish.mouse = mouse
        wish.ratio = reel.ratio
        wish.zoom = Float(1.085 + 0.022 * sin(moment * 0.113))  // enough to hide the edges
        wish.time = Float(moment)
        wish.progress = Float(min(max(time / Self.fade, 0), 1))
        wish.life = stir * Float(min(max((time - Self.fade * 0.5) / 1.6, 0), 1))
        wish.blend = Float(min(max((moment - weather.since - (Self.spell - Self.turnOfWeather)) / Self.turnOfWeather, 0), 1))
        (wish.air, wish.coming) = (weather.now, weather.next)
        (wish.seed, wish.kind, wish.scrim) = (seed, reel.kind, scrim ? 1 : 0)
        wish.intro = Float(intro ?? -1)
        wish.focus = focus
        if reel.kind == 2 { Scenery.shared?.drawEngine(turned: Float((moment * 0.34).truncatingRemainder(dividingBy: 2 * .pi)), into: machine.engine, with: commands) }
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = target
        pass.colorAttachments[0].loadAction = .dontCare
        pass.colorAttachments[0].storeAction = .store
        guard let encoder = commands.makeRenderCommandEncoder(descriptor: pass) else { return }
        encoder.setRenderPipelineState(machine.pipeline)
        encoder.setFragmentBytes(&wish, length: MemoryLayout<Wish>.stride, index: 0)
        for (index, texture) in [before ?? machine.black, reel.kind == 2 ? machine.engine : reel.picture, reel.soft, machine.mist, machine.haze, machine.word].enumerated() { encoder.setFragmentTexture(texture, index: index) }
        encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        encoder.endEncoding()
    }

    // MARK: The place in the window

    final class Screen: NSView {
        weak var projector: Projector?
        private var clock: CADisplayLink?
        /// Slow movements look the same with half of the pictures, which saves half of the power.
        private var isFast = false {
            didSet { clock?.preferredFrameRateRange = isFast ? CAFrameRateRange(minimum: 60, maximum: 60, preferred: 60) : CAFrameRateRange(minimum: 30, maximum: 30, preferred: 30) }
        }

        override init(frame: NSRect) {
            super.init(frame: frame)
            wantsLayer = true
            layerContentsRedrawPolicy = .never
        }
        required init?(coder: NSCoder) { fatalError("made in code only") }

        override func makeBackingLayer() -> CALayer {
            let layer = CAMetalLayer()
            layer.device = MTLCreateSystemDefaultDevice()
            layer.pixelFormat = .bgra8Unorm
            layer.colorspace = CGColorSpace(name: CGColorSpace.sRGB)
            layer.isOpaque = true
            layer.backgroundColor = NSColor(Color.night).cgColor
            return layer
        }

        override func hitTest(_ point: NSPoint) -> NSView? { nil }
        override func setFrameSize(_ size: NSSize) {
            super.setFrameSize(size)
            fit()
        }
        override func viewDidChangeBackingProperties() { fit() }
        override func viewDidMoveToWindow() {
            clock?.invalidate()
            clock = window == nil ? nil : displayLink(target: self, selector: #selector(tick))
            clock?.add(to: .main, forMode: .common)
            isFast = true
            // The film goes on when Ironveil comes to the front again.
            NotificationCenter.default.removeObserver(self)
            NotificationCenter.default.addObserver(self, selector: #selector(run), name: NSApplication.didBecomeActiveNotification, object: nil)
            if let window { NotificationCenter.default.addObserver(self, selector: #selector(run), name: NSWindow.didChangeOcclusionStateNotification, object: window) }
            fit()
        }

        private func fit() {
            guard let layer = layer as? CAMetalLayer else { return }
            // More pixels than this nobody sees in a soft picture, but the graphics chip feels them.
            let scale = min(window?.backingScaleFactor ?? 2, 2880 / max(bounds.width, 1))
            layer.contentsScale = scale
            layer.drawableSize = CGSize(width: max(1, (bounds.width * scale).rounded()), height: max(1, (bounds.height * scale).rounded()))
            run()
        }

        @objc func run() { clock?.isPaused = false }

        @objc private func tick() {
            guard let (goesOn, fast) = projector?.draw() else { return }
            if fast != isFast { isFast = fast }
            if !goesOn { clock?.isPaused = true }
        }
    }
}

/// The projector's place in SwiftUI.
struct Projection: NSViewRepresentable {
    let projector: Projector
    func makeNSView(context: Context) -> Projector.Screen { projector.screen }
    func updateNSView(_ view: Projector.Screen, context: Context) {}
}
