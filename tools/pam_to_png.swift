// Turns a PAM picture with transparency, as our drawing programs write it, into a PNG. macOS's own tools drop the transparency.
import CoreGraphics
import Foundation
import ImageIO

let data = try Data(contentsOf: URL(filePath: CommandLine.arguments[1])), begin = data.range(of: Data("ENDHDR\n".utf8))!.upperBound
let words = String(decoding: data[..<begin], as: UTF8.self).split(whereSeparator: \.isWhitespace), width = Int(words[2])!, height = Int(words[4])!
let image = CGImage(
    width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
    bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.last.rawValue), provider: CGDataProvider(data: data[begin...] as CFData)!, decode: nil,
    shouldInterpolate: false, intent: .defaultIntent)!
let file = CGImageDestinationCreateWithURL(URL(filePath: CommandLine.arguments[2]) as CFURL, "public.png" as CFString, 1, nil)!
CGImageDestinationAddImage(file, image, nil)
exit(CGImageDestinationFinalize(file) ? 0 : 1)
