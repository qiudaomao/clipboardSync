// Renders the macOS menu bar monochrome template glyph (dual overlapping clipboards
// with circular sync arrows, matching App Icon B and Tray B3) into
// mac/App/Assets.xcassets/MenuBarIcon.imageset at 18/36/54 px.
// Geometry mirrors mac/App/IconSources/MenuBarIcon.svg; keep both in sync.
//
// Usage (from the repo root):
//   swift script/render-menubar-icon.swift mac/App/Assets.xcassets/MenuBarIcon.imageset
import AppKit
import CoreGraphics
import Foundation

let outDir = CommandLine.arguments[1]

func drawGlyph(in ctx: CGContext, scale: CGFloat) {
    // Design space: 36x36 (exact 2x of 18pt macOS menu bar).
    ctx.scaleBy(x: scale, y: scale)
    ctx.setFillColor(CGColor(gray: 0, alpha: 1))
    ctx.setStrokeColor(CGColor(gray: 0, alpha: 1))
    ctx.setLineCap(.round)
    ctx.setLineJoin(.round)

    // Back clipboard L-frame (top-left, symbolizing second synced device)
    ctx.setLineWidth(2.6)
    let backPath = CGMutablePath()
    backPath.move(to: CGPoint(x: 9.2, y: 24.5))
    backPath.addArc(tangent1End: CGPoint(x: 4.5, y: 24.5), tangent2End: CGPoint(x: 4.5, y: 4.4), radius: 3.6)
    backPath.addArc(tangent1End: CGPoint(x: 4.5, y: 4.4), tangent2End: CGPoint(x: 22.0, y: 4.4), radius: 3.6)
    backPath.addLine(to: CGPoint(x: 21.8, y: 4.4))
    ctx.addPath(backPath)
    ctx.strokePath()

    // Front clipboard outline (bottom-right) with clean top notch for the clip
    let left: CGFloat = 12.2
    let right: CGFloat = 31.4
    let top: CGFloat = 10.6
    let bottom: CGFloat = 32.0
    let r: CGFloat = 3.8
    let midX: CGFloat = (left + right) / 2.0
    let clipHalfW: CGFloat = 4.2

    let frontPath = CGMutablePath()
    frontPath.move(to: CGPoint(x: midX - clipHalfW - 0.6, y: top))
    frontPath.addArc(tangent1End: CGPoint(x: left, y: top), tangent2End: CGPoint(x: left, y: bottom), radius: r)
    frontPath.addArc(tangent1End: CGPoint(x: left, y: bottom), tangent2End: CGPoint(x: right, y: bottom), radius: r)
    frontPath.addArc(tangent1End: CGPoint(x: right, y: bottom), tangent2End: CGPoint(x: right, y: top), radius: r)
    frontPath.addArc(tangent1End: CGPoint(x: right, y: top), tangent2End: CGPoint(x: midX + clipHalfW + 0.6, y: top), radius: r)
    frontPath.addLine(to: CGPoint(x: midX + clipHalfW + 0.6, y: top))
    ctx.addPath(frontPath)
    ctx.strokePath()

    // Sculpted hollow capsule clip sitting in the top notch
    let clipRect = CGRect(x: midX - clipHalfW, y: 8.2, width: clipHalfW * 2, height: 4.8)
    ctx.setLineWidth(2.2)
    ctx.addPath(CGPath(roundedRect: clipRect, cornerWidth: 2.1, cornerHeight: 2.1, transform: nil))
    ctx.strokePath()

    // Crisp opposing circular sync arrows inside front board
    let cx: CGFloat = midX
    let cy: CGFloat = 22.0
    let ar: CGFloat = 4.6
    let lineW: CGFloat = 2.1
    ctx.setLineWidth(lineW)

    func pt(_ deg: CGFloat) -> CGPoint {
        let rad = deg * .pi / 180.0
        return CGPoint(x: cx + ar * cos(rad), y: cy + ar * sin(rad))
    }

    func drawArcWithTip(startDeg: CGFloat, endDeg: CGFloat) {
        ctx.addArc(center: CGPoint(x: cx, y: cy), radius: ar,
                   startAngle: startDeg * .pi / 180.0,
                   endAngle: endDeg * .pi / 180.0,
                   clockwise: false)
        ctx.strokePath()

        let rad = endDeg * .pi / 180.0
        let tx = -sin(rad), ty = cos(rad), nx = -ty, ny = tx
        let endPt = pt(endDeg)
        let tip = CGPoint(x: endPt.x + tx * 2.5, y: endPt.y + ty * 2.5)
        let b1 = CGPoint(x: endPt.x - tx * 0.8 + nx * 2.2, y: endPt.y - ty * 0.8 + ny * 2.2)
        let b2 = CGPoint(x: endPt.x - tx * 0.8 - nx * 2.2, y: endPt.y - ty * 0.8 - ny * 2.2)
        ctx.move(to: tip)
        ctx.addLine(to: b1)
        ctx.addLine(to: b2)
        ctx.closePath()
        ctx.fillPath()
    }

    drawArcWithTip(startDeg: 196, endDeg: 328)
    drawArcWithTip(startDeg: 16, endDeg: 148)
}

for (px, name) in [(18, "menubar-icon.png"), (36, "menubar-icon@2x.png"), (54, "menubar-icon@3x.png")] {
    guard let ctx = CGContext(data: nil, width: px, height: px, bitsPerComponent: 8, bytesPerRow: 0,
                              space: CGColorSpaceCreateDeviceRGB(),
                              bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else {
        fatalError("no context")
    }
    ctx.translateBy(x: 0, y: CGFloat(px))
    ctx.scaleBy(x: 1, y: -1)
    drawGlyph(in: ctx, scale: CGFloat(px) / 36.0)
    guard let image = ctx.makeImage() else { fatalError("no image") }
    let rep = NSBitmapImageRep(cgImage: image)
    rep.size = NSSize(width: px, height: px)
    guard let data = rep.representation(using: .png, properties: [:]) else { fatalError("no png") }
    try! data.write(to: URL(fileURLWithPath: "\(outDir)/\(name)"))
    print("wrote \(name) \(px)x\(px)")
}
