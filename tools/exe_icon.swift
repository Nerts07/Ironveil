// Draws the picture of .exe files in Finder: a dark page with Ironveil's icon. Usage: exe_icon.swift <icon.png> <page.png>
import AppKit

let icon = NSImage(contentsOfFile: CommandLine.arguments[1])!, size = 1024.0
let bitmap = NSBitmapImageRep(
    bitmapDataPlanes: nil, pixelsWide: Int(size), pixelsHigh: Int(size), bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
    colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: bitmap)
let context = NSGraphicsContext.current!.cgContext
let page = CGRect(x: 172, y: 62, width: 680, height: 900), fold = 200.0, round = 56.0

// The page, whose upper right corner is folded.
let outline = CGMutablePath()
outline.move(to: CGPoint(x: page.minX, y: page.midY))
outline.addArc(tangent1End: CGPoint(x: page.minX, y: page.maxY), tangent2End: CGPoint(x: page.midX, y: page.maxY), radius: round)
outline.addLine(to: CGPoint(x: page.maxX - fold, y: page.maxY))
outline.addLine(to: CGPoint(x: page.maxX, y: page.maxY - fold))
outline.addArc(tangent1End: CGPoint(x: page.maxX, y: page.minY), tangent2End: CGPoint(x: page.midX, y: page.minY), radius: round)
outline.addArc(tangent1End: CGPoint(x: page.minX, y: page.minY), tangent2End: CGPoint(x: page.minX, y: page.midY), radius: round)
outline.closeSubpath()

func shade(_ path: CGPath, _ top: NSColor, _ bottom: NSColor) {
    context.saveGState()
    context.addPath(path)
    context.clip()
    let box = path.boundingBox, colors = CGGradient(colorsSpace: nil, colors: [bottom.cgColor, top.cgColor] as CFArray, locations: nil)!
    context.drawLinearGradient(colors, start: CGPoint(x: box.midX, y: box.minY), end: CGPoint(x: box.midX, y: box.maxY), options: [])
    context.restoreGState()
}

context.saveGState()
context.setShadow(offset: CGSize(width: 0, height: -12), blur: 30, color: NSColor.black.withAlphaComponent(0.45).cgColor)
context.addPath(outline)
context.fillPath()
context.restoreGState()
shade(outline, NSColor(white: 0.25, alpha: 1), NSColor(white: 0.09, alpha: 1))
context.addPath(outline)
context.setStrokeColor(NSColor(white: 1, alpha: 0.22).cgColor)
context.setLineWidth(5)
context.strokePath()

let corner = CGMutablePath()
corner.move(to: CGPoint(x: page.maxX - fold, y: page.maxY))
corner.addArc(tangent1End: CGPoint(x: page.maxX - fold, y: page.maxY - fold), tangent2End: CGPoint(x: page.maxX, y: page.maxY - fold), radius: 40)
corner.addLine(to: CGPoint(x: page.maxX, y: page.maxY - fold))
corner.closeSubpath()
context.saveGState()
context.setShadow(offset: CGSize(width: -6, height: -10), blur: 22, color: NSColor.black.withAlphaComponent(0.6).cgColor)
context.addPath(corner)
context.fillPath()
context.restoreGState()
shade(corner, NSColor(white: 0.55, alpha: 1), NSColor(white: 0.30, alpha: 1))

icon.draw(in: CGRect(x: 512 - 290, y: 252, width: 580, height: 580))
let font = NSFont.systemFont(ofSize: 124, weight: .heavy, width: .expanded)
let text = NSAttributedString(string: "EXE", attributes: [.font: font, .foregroundColor: NSColor(white: 1, alpha: 0.82), .kern: 8])
text.draw(at: CGPoint(x: 512 - text.size().width / 2 + 4, y: 128))
try bitmap.representation(using: .png, properties: [:])!.write(to: URL(filePath: CommandLine.arguments[2]))
