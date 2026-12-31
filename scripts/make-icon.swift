// Draws the app icon: a small mesh on a rounded blue tile. Usage: swift make-icon.swift FOLDER.iconset
import AppKit

let folder = URL(filePath: CommandLine.arguments[1])
try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)

func draw(_ pixels: Int) -> Data {
    let bitmap = NSBitmapImageRep(
        bitmapDataPlanes: nil, pixelsWide: pixels, pixelsHigh: pixels, bitsPerSample: 8, samplesPerPixel: 4,
        hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: bitmap)
    let unit = CGFloat(pixels) / 100
    let tile = NSBezierPath(
        roundedRect: NSRect(x: 10 * unit, y: 10 * unit, width: 80 * unit, height: 80 * unit),
        xRadius: 18 * unit, yRadius: 18 * unit)
    NSGradient(
        starting: .init(red: 0.20, green: 0.55, blue: 1, alpha: 1),
        ending: .init(red: 0.05, green: 0.30, blue: 0.85, alpha: 1))!.draw(in: tile, angle: -90)

    let nodes = [(50, 68, 8), (31, 36, 8), (69, 36, 8), (50, 47, 5)].map {
        (center: NSPoint(x: CGFloat($0.0) * unit, y: CGFloat($0.1) * unit), radius: CGFloat($0.2) * unit)
    }
    NSColor.white.set()
    for (a, b) in [(0, 1), (1, 2), (2, 0), (3, 0), (3, 1), (3, 2)] {
        let line = NSBezierPath()
        line.lineWidth = 3 * unit
        line.move(to: nodes[a].center)
        line.line(to: nodes[b].center)
        line.stroke()
    }
    for node in nodes {
        NSBezierPath(ovalIn: NSRect(origin: node.center, size: .zero).insetBy(dx: -node.radius, dy: -node.radius))
            .fill()
    }
    return bitmap.representation(using: .png, properties: [:])!
}

for size in [16, 32, 128, 256, 512] {
    try draw(size).write(to: folder.appending(path: "icon_\(size)x\(size).png"))
    try draw(size * 2).write(to: folder.appending(path: "icon_\(size)x\(size)@2x.png"))
}
