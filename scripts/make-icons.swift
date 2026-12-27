// Draws the icons. Run it only when the design changes: swift scripts/make-icons.swift
import CoreGraphics
import Foundation
import ImageIO

func color(_ hex: UInt32, _ alpha: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat(hex >> 16 & 255) / 255, green: CGFloat(hex >> 8 & 255) / 255, blue: CGFloat(hex & 255) / 255,
            alpha: alpha)
}

func gradient(_ colors: [CGColor]) -> CGGradient {
    CGGradient(colorsSpace: CGColorSpace(name: CGColorSpace.sRGB)!, colors: colors as CFArray, locations: nil)!
}

func triangle(_ points: [CGPoint], radius: CGFloat) -> CGPath {
    let path = CGMutablePath()
    path.move(to: CGPoint(x: (points[2].x + points[0].x) / 2, y: (points[2].y + points[0].y) / 2))
    for index in 0..<3 { path.addArc(tangent1End: points[index], tangent2End: points[(index + 1) % 3], radius: radius) }
    path.closeSubpath()
    return path
}

/// `tile` false draws the bare triangle, for the Windows test programs.
func draw(size: Int, tile: Bool) -> CGImage {
    let context = CGContext(
        data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0,
        space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    context.scaleBy(x: CGFloat(size) / 1024, y: CGFloat(size) / 1024)
    var clip: CGPath?
    if tile {
        // Apple's grid: an 824 point tile inside a 1024 point canvas.
        let shape = CGPath(roundedRect: CGRect(x: 100, y: 100, width: 824, height: 824), cornerWidth: 185,
                           cornerHeight: 185, transform: nil)
        clip = shape
        context.saveGState()
        context.addPath(shape)
        context.clip()
        context.drawLinearGradient(gradient([color(0x4a5663), color(0x14191f)]), start: CGPoint(x: 512, y: 924),
                                   end: CGPoint(x: 512, y: 100), options: [])
        context.restoreGState()
    }
    let points = [CGPoint(x: 390, y: 712), CGPoint(x: 390, y: 312), CGPoint(x: 726, y: 512)]
    let scale: CGFloat = tile ? 1 : 1.9
    let placed = points.map { CGPoint(x: 512 + ($0.x - 520) * scale, y: 512 + ($0.y - 512) * scale) }
    context.saveGState()
    context.addPath(triangle(placed, radius: 36 * scale))
    context.clip()
    context.drawLinearGradient(gradient([color(0xffb347), color(0xff6a00)]), start: CGPoint(x: 512, y: 900),
                               end: CGPoint(x: 512, y: 130), options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
    context.restoreGState()
    if let clip {
        // The veil: a sheet of light across the lower half.
        context.saveGState()
        context.addPath(clip)
        context.clip()
        let veil = CGMutablePath()
        veil.move(to: CGPoint(x: 100, y: 470))
        veil.addCurve(to: CGPoint(x: 924, y: 560), control1: CGPoint(x: 380, y: 640), control2: CGPoint(x: 640, y: 330))
        veil.addLine(to: CGPoint(x: 924, y: 100))
        veil.addLine(to: CGPoint(x: 100, y: 100))
        veil.closeSubpath()
        context.addPath(veil)
        context.clip()
        context.drawLinearGradient(gradient([color(0xdfe8f0, 0.42), color(0xdfe8f0, 0.06)]),
                                   start: CGPoint(x: 512, y: 600), end: CGPoint(x: 512, y: 100), options: [])
        context.restoreGState()
    }
    return context.makeImage()!
}

func write(_ path: String, type: String, sizes: [Int], tile: Bool) {
    let destination = CGImageDestinationCreateWithURL(URL(filePath: path) as CFURL, type as CFString, sizes.count, nil)!
    for size in sizes { CGImageDestinationAddImage(destination, draw(size: size, tile: tile), nil) }
    guard CGImageDestinationFinalize(destination) else { fatalError("could not write \(path)") }
    print("wrote \(path)")
}

write("app/Icon.icns", type: "com.apple.icns", sizes: [16, 32, 128, 256, 512, 1024], tile: true)
write("tests/windows/test.ico", type: "com.microsoft.ico", sizes: [16, 32, 48, 256], tile: false)
