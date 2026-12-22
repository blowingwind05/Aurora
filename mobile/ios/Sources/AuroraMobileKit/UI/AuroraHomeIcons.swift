// SPDX-License-Identifier: GPL-3.0-only
import SwiftUI

// Native paths from docs/visual-design/source/aurora-mobile.css.
// Coordinates use the original SVG view boxes. Curves replace elliptical arcs.
enum HomeIcon {
    case monitor, refresh, menu, folderSync, terminal, panels, apps, copy, key, lock, restart, power
    case gear, fileDown, github, help, feedback, info, mail, logout, next, close, check, external, plus

    func image(_ size: CGFloat = 18) -> some View {
        let filled = self == .apps || self == .github || self == .check
        let box: CGFloat = self == .github ? 16 : (self == .check ? 256 : 24)
        let path = outline.applying(CGAffineTransform(scaleX: size / box, y: size / box))
        return Group {
            if filled {
                path.fill()
            } else {
                path.stroke(style: StrokeStyle(lineWidth: 2 * size / box, lineCap: .round, lineJoin: .round))
            }
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }

    private var outline: Path {
        var p = Path()
        switch self {
        case .monitor:
            p.addRoundedRect(in: CGRect(x: 2, y: 3, width: 20, height: 14), cornerSize: CGSize(width: 2, height: 2))
            p.move(to: .init(x: 8, y: 21))
            p.addLine(to: .init(x: 16, y: 21))
            p.move(to: .init(x: 12, y: 17))
            p.addLine(to: .init(x: 12, y: 21))
        case .refresh:
            p.move(to: .init(x: 3, y: 12))
            p.addCurve(to: .init(x: 12, y: 3), control1: .init(x: 3, y: 7.02944), control2: .init(x: 7.02944, y: 3))
            p.addCurve(to: .init(x: 18.74, y: 5.74), control1: .init(x: 14.51605, y: 3.00947), control2: .init(x: 16.93103, y: 3.99122))
            p.addLine(to: .init(x: 21, y: 8))
            p.move(to: .init(x: 21, y: 3))
            p.addLine(to: .init(x: 21, y: 8))
            p.addLine(to: .init(x: 16, y: 8))
            p.move(to: .init(x: 21, y: 12))
            p.addCurve(to: .init(x: 12, y: 21), control1: .init(x: 21, y: 16.97056), control2: .init(x: 16.97056, y: 21))
            p.addCurve(to: .init(x: 5.26, y: 18.26), control1: .init(x: 9.48395, y: 20.99053), control2: .init(x: 7.06897, y: 20.00878))
            p.addLine(to: .init(x: 3, y: 16))
            p.move(to: .init(x: 8, y: 16))
            p.addLine(to: .init(x: 3, y: 16))
            p.addLine(to: .init(x: 3, y: 21))
        case .menu:
            p.move(to: .init(x: 4, y: 5))
            p.addLine(to: .init(x: 20, y: 5))
            p.move(to: .init(x: 4, y: 12))
            p.addLine(to: .init(x: 20, y: 12))
            p.move(to: .init(x: 4, y: 19))
            p.addLine(to: .init(x: 20, y: 19))
        case .folderSync:
            p.move(to: .init(x: 9, y: 20))
            p.addLine(to: .init(x: 4, y: 20))
            p.addCurve(to: .init(x: 2, y: 18), control1: .init(x: 2.89543, y: 20), control2: .init(x: 2, y: 19.10457))
            p.addLine(to: .init(x: 2, y: 5))
            p.addCurve(to: .init(x: 4, y: 3), control1: .init(x: 2, y: 3.89543), control2: .init(x: 2.89543, y: 3))
            p.addLine(to: .init(x: 7.9, y: 3))
            p.addCurve(to: .init(x: 9.59, y: 3.9), control1: .init(x: 8.57967, y: 2.99334), control2: .init(x: 9.2162, y: 3.33232))
            p.addLine(to: .init(x: 10.4, y: 5.1))
            p.addCurve(to: .init(x: 12.07, y: 6), control1: .init(x: 10.76992, y: 5.66172), control2: .init(x: 11.39741, y: 5.99989))
            p.addLine(to: .init(x: 20, y: 6))
            p.addCurve(to: .init(x: 22, y: 8), control1: .init(x: 21.10457, y: 6), control2: .init(x: 22, y: 6.89543))
            p.addLine(to: .init(x: 22, y: 8.5))
            p.move(to: .init(x: 12, y: 10))
            p.addLine(to: .init(x: 12, y: 14))
            p.addLine(to: .init(x: 16, y: 14))
            p.move(to: .init(x: 12, y: 14))
            p.addLine(to: .init(x: 13.535, y: 12.395))
            p.addCurve(to: .init(x: 17.92113, y: 11.08562), control1: .init(x: 14.69969, y: 11.27564), control2: .init(x: 16.33342, y: 10.78793))
            p.addCurve(to: .init(x: 21.535, y: 13.895), control1: .init(x: 19.50885, y: 11.38332), control2: .init(x: 20.85493, y: 12.42975))
            p.move(to: .init(x: 22, y: 22))
            p.addLine(to: .init(x: 22, y: 18))
            p.addLine(to: .init(x: 18, y: 18))
            p.move(to: .init(x: 22, y: 18))
            p.addLine(to: .init(x: 20.465, y: 19.605))
            p.addCurve(to: .init(x: 16.07887, y: 20.91438), control1: .init(x: 19.30031, y: 20.72436), control2: .init(x: 17.66658, y: 21.21207))
            p.addCurve(to: .init(x: 12.465, y: 18.105), control1: .init(x: 14.49115, y: 20.61668), control2: .init(x: 13.14507, y: 19.57025))
        case .terminal:
            p.move(to: .init(x: 7, y: 11))
            p.addLine(to: .init(x: 9, y: 9))
            p.addLine(to: .init(x: 7, y: 7))
            p.move(to: .init(x: 11, y: 13))
            p.addLine(to: .init(x: 15, y: 13))
            p.addRoundedRect(in: CGRect(x: 3, y: 3, width: 18, height: 18), cornerSize: CGSize(width: 2, height: 2))
        case .panels:
            p.addRoundedRect(in: CGRect(x: 3, y: 3, width: 18, height: 18), cornerSize: CGSize(width: 2, height: 2))
            p.move(to: .init(x: 3, y: 9))
            p.addLine(to: .init(x: 21, y: 9))
            p.move(to: .init(x: 9, y: 21))
            p.addLine(to: .init(x: 9, y: 9))
        case .apps:
            p.move(to: .init(x: 18.4923, y: 2.33088))
            p.addLine(to: .init(x: 21.671, y: 5.50966))
            p.addCurve(to: .init(x: 21.671, y: 8.69164), control1: .init(x: 22.5497, y: 6.38834), control2: .init(x: 22.5497, y: 7.81296))
            p.addLine(to: .init(x: 19.0866, y: 11.2756))
            p.addCurve(to: .init(x: 21, y: 13.5006), control1: .init(x: 20.1696, y: 11.438), control2: .init(x: 21, y: 12.3723))
            p.addLine(to: .init(x: 21, y: 18.7506))
            p.addCurve(to: .init(x: 18.75, y: 21.0006), control1: .init(x: 21, y: 19.9932), control2: .init(x: 19.9926, y: 21.0006))
            p.addLine(to: .init(x: 5.25, y: 21.0006))
            p.addCurve(to: .init(x: 3, y: 18.7506), control1: .init(x: 4.00736, y: 21.0006), control2: .init(x: 3, y: 19.9932))
            p.addLine(to: .init(x: 3, y: 5.25055))
            p.addCurve(to: .init(x: 5.25, y: 3.00055), control1: .init(x: 3, y: 4.00791), control2: .init(x: 4.00736, y: 3.00055))
            p.addLine(to: .init(x: 10.5, y: 3.00055))
            p.addCurve(to: .init(x: 12.7253, y: 4.91596), control1: .init(x: 11.6289, y: 3.00055), control2: .init(x: 12.5637, y: 3.83201))
            p.addLine(to: .init(x: 15.3103, y: 2.33088))
            p.addCurve(to: .init(x: 18.4923, y: 2.33088), control1: .init(x: 16.189, y: 1.45221), control2: .init(x: 17.6136, y: 1.45221))
            p.closeSubpath()
            p.move(to: .init(x: 4.5, y: 18.7506))
            p.addCurve(to: .init(x: 5.25, y: 19.5006), control1: .init(x: 4.5, y: 19.1648), control2: .init(x: 4.83579, y: 19.5006))
            p.addLine(to: .init(x: 11.249, y: 19.4999))
            p.addLine(to: .init(x: 11.25, y: 12.7506))
            p.addLine(to: .init(x: 4.5, y: 12.7499))
            p.addLine(to: .init(x: 4.5, y: 18.7506))
            p.closeSubpath()
            p.move(to: .init(x: 12.749, y: 19.4999))
            p.addLine(to: .init(x: 18.75, y: 19.5006))
            p.addCurve(to: .init(x: 19.5, y: 18.7506), control1: .init(x: 19.1642, y: 19.5006), control2: .init(x: 19.5, y: 19.1648))
            p.addLine(to: .init(x: 19.5, y: 13.5006))
            p.addCurve(to: .init(x: 18.75, y: 12.7506), control1: .init(x: 19.5, y: 13.0863), control2: .init(x: 19.1642, y: 12.7506))
            p.addLine(to: .init(x: 12.749, y: 12.7499))
            p.addLine(to: .init(x: 12.749, y: 19.4999))
            p.closeSubpath()
            p.move(to: .init(x: 10.5, y: 4.50055))
            p.addLine(to: .init(x: 5.25, y: 4.50055))
            p.addCurve(to: .init(x: 4.5, y: 5.25055), control1: .init(x: 4.83579, y: 4.50055), control2: .init(x: 4.5, y: 4.83634))
            p.addLine(to: .init(x: 4.5, y: 11.2499))
            p.addLine(to: .init(x: 11.25, y: 11.2499))
            p.addLine(to: .init(x: 11.25, y: 5.25055))
            p.addCurve(to: .init(x: 10.5, y: 4.50055), control1: .init(x: 11.25, y: 4.83634), control2: .init(x: 10.9142, y: 4.50055))
            p.closeSubpath()
            p.move(to: .init(x: 12.75, y: 9.30988))
            p.addLine(to: .init(x: 12.75, y: 11.2506))
            p.addLine(to: .init(x: 14.69, y: 11.2499))
            p.addLine(to: .init(x: 12.75, y: 9.30988))
            p.closeSubpath()
            p.move(to: .init(x: 16.3709, y: 3.39154))
            p.addLine(to: .init(x: 13.1922, y: 6.57032))
            p.addCurve(to: .init(x: 13.1922, y: 7.63098), control1: .init(x: 12.8993, y: 6.86321), control2: .init(x: 12.8993, y: 7.33808))
            p.addLine(to: .init(x: 16.3709, y: 10.8097))
            p.addCurve(to: .init(x: 17.4316, y: 10.8097), control1: .init(x: 16.6638, y: 11.1026), control2: .init(x: 17.1387, y: 11.1026))
            p.addLine(to: .init(x: 20.6104, y: 7.63098))
            p.addCurve(to: .init(x: 20.6104, y: 6.57032), control1: .init(x: 20.9033, y: 7.33808), control2: .init(x: 20.9033, y: 6.86321))
            p.addLine(to: .init(x: 17.4316, y: 3.39154))
            p.addCurve(to: .init(x: 16.3709, y: 3.39154), control1: .init(x: 17.1387, y: 3.09865), control2: .init(x: 16.6638, y: 3.09865))
            p.closeSubpath()
        case .copy:
            p.addRoundedRect(in: CGRect(x: 8, y: 8, width: 14, height: 14), cornerSize: CGSize(width: 2, height: 2))
            p.move(to: .init(x: 4, y: 16))
            p.addCurve(to: .init(x: 2, y: 14), control1: .init(x: 2.9, y: 16), control2: .init(x: 2, y: 15.1))
            p.addLine(to: .init(x: 2, y: 4))
            p.addCurve(to: .init(x: 4, y: 2), control1: .init(x: 2, y: 2.9), control2: .init(x: 2.9, y: 2))
            p.addLine(to: .init(x: 14, y: 2))
            p.addCurve(to: .init(x: 16, y: 4), control1: .init(x: 15.1, y: 2), control2: .init(x: 16, y: 2.9))
        case .key:
            p.move(to: .init(x: 2.586, y: 17.414))
            p.addCurve(to: .init(x: 2, y: 18.828), control1: .init(x: 2.2109, y: 17.78899), control2: .init(x: 2.00011, y: 18.29761))
            p.addLine(to: .init(x: 2, y: 21))
            p.addCurve(to: .init(x: 3, y: 22), control1: .init(x: 2, y: 21.55228), control2: .init(x: 2.44772, y: 22))
            p.addLine(to: .init(x: 6, y: 22))
            p.addCurve(to: .init(x: 7, y: 21), control1: .init(x: 6.55228, y: 22), control2: .init(x: 7, y: 21.55228))
            p.addLine(to: .init(x: 7, y: 20))
            p.addCurve(to: .init(x: 8, y: 19), control1: .init(x: 7, y: 19.44772), control2: .init(x: 7.44772, y: 19))
            p.addLine(to: .init(x: 9, y: 19))
            p.addCurve(to: .init(x: 10, y: 18), control1: .init(x: 9.55228, y: 19), control2: .init(x: 10, y: 18.55228))
            p.addLine(to: .init(x: 10, y: 17))
            p.addCurve(to: .init(x: 11, y: 16), control1: .init(x: 10, y: 16.44772), control2: .init(x: 10.44772, y: 16))
            p.addLine(to: .init(x: 11.172, y: 16))
            p.addCurve(to: .init(x: 12.586, y: 15.414), control1: .init(x: 11.70239, y: 15.99989), control2: .init(x: 12.21101, y: 15.7891))
            p.addLine(to: .init(x: 13.4, y: 14.6))
            p.addCurve(to: .init(x: 21.04436, y: 11.91612), control1: .init(x: 16.26221, y: 15.59704), control2: .init(x: 19.43362, y: 14.48359))
            p.addCurve(to: .init(x: 20.13443, y: 3.86557), control1: .init(x: 22.6551, y: 9.34866), control2: .init(x: 22.2776, y: 6.00874))
            p.addCurve(to: .init(x: 12.08388, y: 2.95564), control1: .init(x: 17.99126, y: 1.7224), control2: .init(x: 14.65134, y: 1.3449))
            p.addCurve(to: .init(x: 9.4, y: 10.6), control1: .init(x: 9.51641, y: 4.56638), control2: .init(x: 8.40296, y: 7.73779))
            p.addLine(to: .init(x: 2.586, y: 17.414))
            p.closeSubpath()
            p.addEllipse(in: CGRect(x: 16, y: 7, width: 1, height: 1))
        case .lock:
            p.addRoundedRect(in: CGRect(x: 3, y: 10, width: 18, height: 12), cornerSize: CGSize(width: 2, height: 2))
            p.move(to: .init(x: 7, y: 10))
            p.addLine(to: .init(x: 7, y: 7))
            p.addArc(center: .init(x: 12, y: 7), radius: 5, startAngle: .degrees(180), endAngle: .degrees(360), clockwise: false)
            p.addLine(to: .init(x: 17, y: 10))
        case .restart:
            p.move(to: .init(x: 3, y: 12))
            p.addCurve(to: .init(x: 12, y: 21), control1: .init(x: 3, y: 16.97056), control2: .init(x: 7.02944, y: 21))
            p.addCurve(to: .init(x: 21, y: 12), control1: .init(x: 16.97056, y: 21), control2: .init(x: 21, y: 16.97056))
            p.addCurve(to: .init(x: 12, y: 3), control1: .init(x: 21, y: 7.02944), control2: .init(x: 16.97056, y: 3))
            p.addCurve(to: .init(x: 5.26, y: 5.74), control1: .init(x: 9.48395, y: 3.00947), control2: .init(x: 7.06897, y: 3.99122))
            p.addLine(to: .init(x: 3, y: 8))
            p.move(to: .init(x: 3, y: 3))
            p.addLine(to: .init(x: 3, y: 8))
            p.addLine(to: .init(x: 8, y: 8))
        case .power:
            p.move(to: .init(x: 12, y: 2))
            p.addLine(to: .init(x: 12, y: 12))
            p.move(to: .init(x: 18.4, y: 6.6))
            p.addCurve(to: .init(x: 18.41171, y: 19.31384), control1: .init(x: 21.90858, y: 10.10987), control2: .init(x: 21.91382, y: 15.79751))
            p.addCurve(to: .init(x: 5.69793, y: 19.35366), control1: .init(x: 14.90961, y: 22.83017), control2: .init(x: 9.222, y: 22.84798))
            p.addCurve(to: .init(x: 5.63, y: 6.64), control1: .init(x: 2.17387, y: 15.85934), control2: .init(x: 2.14348, y: 10.17178))
        case .gear:
            p.move(to: .init(x: 9.671, y: 4.136))
            p.addCurve(to: .init(x: 12.0005, y: 2.01743), control1: .init(x: 9.78517, y: 2.93484), control2: .init(x: 10.79393, y: 2.01743))
            p.addCurve(to: .init(x: 14.33, y: 4.136), control1: .init(x: 13.20707, y: 2.01743), control2: .init(x: 14.21583, y: 2.93484))
            p.addCurve(to: .init(x: 15.49146, y: 5.95668), control1: .init(x: 14.39721, y: 4.89594), control2: .init(x: 14.83066, y: 5.57541))
            p.addCurve(to: .init(x: 17.649, y: 6.051), control1: .init(x: 16.15227, y: 6.33795), control2: .init(x: 16.95745, y: 6.37315))
            p.addCurve(to: .init(x: 20.64252, y: 7.0111), control1: .init(x: 18.74525, y: 5.55329), control2: .init(x: 20.04025, y: 5.96863))
            p.addCurve(to: .init(x: 19.979, y: 10.084), control1: .init(x: 21.24479, y: 8.05357), control2: .init(x: 20.95775, y: 9.38291))
            p.addCurve(to: .init(x: 18.98305, y: 11.9995), control1: .init(x: 19.3547, y: 10.52205), control2: .init(x: 18.98305, y: 11.23685))
            p.addCurve(to: .init(x: 19.979, y: 13.915), control1: .init(x: 18.98305, y: 12.76215), control2: .init(x: 19.3547, y: 13.47695))
            p.addCurve(to: .init(x: 20.64252, y: 16.9879), control1: .init(x: 20.95775, y: 14.61609), control2: .init(x: 21.24479, y: 15.94543))
            p.addCurve(to: .init(x: 17.649, y: 17.948), control1: .init(x: 20.04025, y: 18.03037), control2: .init(x: 18.74525, y: 18.44571))
            p.addCurve(to: .init(x: 15.49146, y: 18.04232), control1: .init(x: 16.95745, y: 17.62585), control2: .init(x: 16.15227, y: 17.66105))
            p.addCurve(to: .init(x: 14.33, y: 19.863), control1: .init(x: 14.83066, y: 18.42359), control2: .init(x: 14.39721, y: 19.10306))
            p.addCurve(to: .init(x: 12.0005, y: 21.98157), control1: .init(x: 14.21583, y: 21.06416), control2: .init(x: 13.20707, y: 21.98157))
            p.addCurve(to: .init(x: 9.671, y: 19.863), control1: .init(x: 10.79393, y: 21.98157), control2: .init(x: 9.78517, y: 21.06416))
            p.addCurve(to: .init(x: 8.50923, y: 18.04172), control1: .init(x: 9.60391, y: 19.10278), control2: .init(x: 9.17032, y: 18.42304))
            p.addCurve(to: .init(x: 6.351, y: 17.948), control1: .init(x: 7.84815, y: 17.66041), control2: .init(x: 7.04265, y: 17.62543))
            p.addCurve(to: .init(x: 3.35748, y: 16.9879), control1: .init(x: 5.25475, y: 18.44571), control2: .init(x: 3.95975, y: 18.03037))
            p.addCurve(to: .init(x: 4.021, y: 13.915), control1: .init(x: 2.75521, y: 15.94543), control2: .init(x: 3.04225, y: 14.61609))
            p.addCurve(to: .init(x: 5.01695, y: 11.9995), control1: .init(x: 4.6453, y: 13.47695), control2: .init(x: 5.01695, y: 12.76215))
            p.addCurve(to: .init(x: 4.021, y: 10.084), control1: .init(x: 5.01695, y: 11.23685), control2: .init(x: 4.6453, y: 10.52205))
            p.addCurve(to: .init(x: 3.35898, y: 7.01271), control1: .init(x: 3.04368, y: 9.3826), control2: .init(x: 2.7574, y: 8.05445))
            p.addCurve(to: .init(x: 6.35, y: 6.051), control1: .init(x: 3.96057, y: 5.97098), control2: .init(x: 5.25401, y: 5.55509))
            p.addCurve(to: .init(x: 8.50754, y: 5.95668), control1: .init(x: 7.04155, y: 6.37315), control2: .init(x: 7.84673, y: 6.33795))
            p.addCurve(to: .init(x: 9.669, y: 4.136), control1: .init(x: 9.16834, y: 5.57541), control2: .init(x: 9.60179, y: 4.89594))
            p.addEllipse(in: CGRect(x: 9, y: 9, width: 6, height: 6))
        case .fileDown:
            // docs/visual-design/assets/icons/lucide/file-down.svg (24 × 24).
            p.move(to: .init(x: 6, y: 22))
            p.addCurve(to: .init(x: 4, y: 20), control1: .init(x: 4.89543, y: 22), control2: .init(x: 4, y: 21.10457))
            p.addLine(to: .init(x: 4, y: 4))
            p.addCurve(to: .init(x: 6, y: 2), control1: .init(x: 4, y: 2.89543), control2: .init(x: 4.89543, y: 2))
            p.addLine(to: .init(x: 14, y: 2))
            p.addCurve(to: .init(x: 15.704, y: 2.706), control1: .init(x: 14.63937, y: 1.99896), control2: .init(x: 15.25272, y: 2.25309))
            p.addLine(to: .init(x: 19.292, y: 6.294))
            p.addCurve(to: .init(x: 20, y: 8), control1: .init(x: 19.74614, y: 6.74544), control2: .init(x: 20.00104, y: 7.35965))
            p.addLine(to: .init(x: 20, y: 20))
            p.addCurve(to: .init(x: 18, y: 22), control1: .init(x: 20, y: 21.10457), control2: .init(x: 19.10457, y: 22))
            p.closeSubpath()
            p.move(to: .init(x: 14, y: 2))
            p.addLine(to: .init(x: 14, y: 7))
            p.addCurve(to: .init(x: 15, y: 8), control1: .init(x: 14, y: 7.55228), control2: .init(x: 14.44772, y: 8))
            p.addLine(to: .init(x: 20, y: 8))
            p.move(to: .init(x: 12, y: 18))
            p.addLine(to: .init(x: 12, y: 12))
            p.move(to: .init(x: 9, y: 15))
            p.addLine(to: .init(x: 12, y: 18))
            p.addLine(to: .init(x: 15, y: 15))
        case .github:
            p.move(to: .init(x: 6.766, y: 11.328))
            p.addCurve(to: .init(x: 3.25, y: 7.672), control1: .init(x: 4.703, y: 11.078), control2: .init(x: 3.25, y: 9.594))
            p.addCurve(to: .init(x: 4, y: 5.484), control1: .init(x: 3.25, y: 6.891), control2: .init(x: 3.531, y: 6.047))
            p.addCurve(to: .init(x: 4.063, y: 3.422), control1: .init(x: 3.797, y: 4.969), control2: .init(x: 3.828, y: 3.875))
            p.addCurve(to: .init(x: 6.031, y: 4.125), control1: .init(x: 4.688, y: 3.344), control2: .init(x: 5.531, y: 3.672))
            p.addCurve(to: .init(x: 8.016, y: 3.844), control1: .init(x: 6.625, y: 3.938), control2: .init(x: 7.25, y: 3.844))
            p.addCurve(to: .init(x: 9.969, y: 4.109), control1: .init(x: 8.781, y: 3.844), control2: .init(x: 9.406, y: 3.938))
            p.addCurve(to: .init(x: 11.938, y: 3.422), control1: .init(x: 10.453, y: 3.672), control2: .init(x: 11.313, y: 3.344))
            p.addCurve(to: .init(x: 11.984, y: 5.469), control1: .init(x: 12.156, y: 3.844), control2: .init(x: 12.188, y: 4.937))
            p.addCurve(to: .init(x: 12.75, y: 7.672), control1: .init(x: 12.484, y: 6.062), control2: .init(x: 12.75, y: 6.859))
            p.addCurve(to: .init(x: 9.203, y: 11.312), control1: .init(x: 12.75, y: 9.594), control2: .init(x: 11.297, y: 11.047))
            p.addCurve(to: .init(x: 10.093, y: 13.266), control1: .init(x: 9.734, y: 11.656), control2: .init(x: 10.093, y: 12.406))
            p.addLine(to: .init(x: 10.093, y: 14.891))
            p.addCurve(to: .init(x: 10.953, y: 15.438), control1: .init(x: 10.093, y: 15.359), control2: .init(x: 10.484, y: 15.625))
            p.addCurve(to: .init(x: 16, y: 8.03), control1: .init(x: 13.781, y: 14.359), control2: .init(x: 16, y: 11.53))
            p.addCurve(to: .init(x: 7.984, y: 0), control1: .init(x: 16, y: 3.61), control2: .init(x: 12.406, y: 0))
            p.addCurve(to: .init(x: 0, y: 8.031), control1: .init(x: 3.563, y: 0), control2: .init(x: 0, y: 3.61))
            p.addCurve(to: .init(x: 5.172, y: 15.453), control1: .init(x: -0.00922, y: 11.34674), control2: .init(x: 2.05818, y: 14.31354))
            p.addCurve(to: .init(x: 6, y: 14.906), control1: .init(x: 5.594, y: 15.609), control2: .init(x: 6, y: 15.328))
            p.addLine(to: .init(x: 6, y: 13.656))
            p.addCurve(to: .init(x: 5.25, y: 13.812), control1: .init(x: 5.781, y: 13.75), control2: .init(x: 5.5, y: 13.812))
            p.addCurve(to: .init(x: 3.172, y: 12.203), control1: .init(x: 4.219, y: 13.812), control2: .init(x: 3.61, y: 13.25))
            p.addCurve(to: .init(x: 2.453, y: 11.484), control1: .init(x: 3, y: 11.781), control2: .init(x: 2.812, y: 11.531))
            p.addCurve(to: .init(x: 2.203, y: 11.297), control1: .init(x: 2.266, y: 11.469), control2: .init(x: 2.203, y: 11.391))
            p.addCurve(to: .init(x: 2.828, y: 10.969), control1: .init(x: 2.203, y: 11.109), control2: .init(x: 2.516, y: 10.969))
            p.addCurve(to: .init(x: 4.078, y: 11.829), control1: .init(x: 3.281, y: 10.969), control2: .init(x: 3.672, y: 11.25))
            p.addCurve(to: .init(x: 5.109, y: 12.484), control1: .init(x: 4.391, y: 12.281), control2: .init(x: 4.718, y: 12.484))
            p.addCurve(to: .init(x: 6.109, y: 11.984), control1: .init(x: 5.5, y: 12.484), control2: .init(x: 5.75, y: 12.344))
            p.addCurve(to: .init(x: 6.766, y: 11.328), control1: .init(x: 6.375, y: 11.719), control2: .init(x: 6.579, y: 11.484))
        case .help:
            p.addEllipse(in: CGRect(x: 2, y: 2, width: 20, height: 20))
            p.move(to: .init(x: 9, y: 9.5))
            p.addCurve(to: .init(x: 12, y: 7), control1: .init(x: 9, y: 8.11929), control2: .init(x: 10.34315, y: 7))
            p.addCurve(to: .init(x: 15, y: 9.5), control1: .init(x: 13.65685, y: 7), control2: .init(x: 15, y: 8.11929))
            p.addCurve(to: .init(x: 12, y: 13), control1: .init(x: 15, y: 11.5), control2: .init(x: 13, y: 11.5))
            p.move(to: .init(x: 12, y: 17))
            p.addLine(to: .init(x: 12.01, y: 17))
        case .feedback:
            p.move(to: .init(x: 22, y: 17))
            p.addCurve(to: .init(x: 20, y: 19), control1: .init(x: 22, y: 18.10457), control2: .init(x: 21.10457, y: 19))
            p.addLine(to: .init(x: 6.828, y: 19))
            p.addCurve(to: .init(x: 5.414, y: 19.586), control1: .init(x: 6.29761, y: 19.00011), control2: .init(x: 5.78899, y: 19.2109))
            p.addLine(to: .init(x: 3.212, y: 21.788))
            p.addCurve(to: .init(x: 2.43831, y: 21.94187), control1: .init(x: 3.00894, y: 21.99102), control2: .init(x: 2.70359, y: 22.05175))
            p.addCurve(to: .init(x: 2, y: 21.286), control1: .init(x: 2.17302, y: 21.83199), control2: .init(x: 2.00004, y: 21.57314))
            p.addLine(to: .init(x: 2, y: 5))
            p.addCurve(to: .init(x: 4, y: 3), control1: .init(x: 2, y: 3.89543), control2: .init(x: 2.89543, y: 3))
            p.addLine(to: .init(x: 20, y: 3))
            p.addCurve(to: .init(x: 22, y: 5), control1: .init(x: 21.10457, y: 3), control2: .init(x: 22, y: 3.89543))
            p.addLine(to: .init(x: 22, y: 17))
            p.closeSubpath()
        case .info:
            p.addEllipse(in: CGRect(x: 2, y: 2, width: 20, height: 20))
            p.move(to: .init(x: 12, y: 16))
            p.addLine(to: .init(x: 12, y: 12))
            p.move(to: .init(x: 12, y: 8))
            p.addLine(to: .init(x: 12.01, y: 8))
        case .mail:
            p.move(to: .init(x: 22, y: 7))
            p.addLine(to: .init(x: 13.009, y: 12.727))
            p.addCurve(to: .init(x: 11, y: 12.727), control1: .init(x: 12.38791, y: 13.08774), control2: .init(x: 11.62109, y: 13.08774))
            p.addLine(to: .init(x: 2, y: 7))
            p.addRoundedRect(in: CGRect(x: 2, y: 4, width: 20, height: 16), cornerSize: CGSize(width: 2, height: 2))
        case .logout:
            p.move(to: .init(x: 16, y: 17))
            p.addLine(to: .init(x: 21, y: 12))
            p.addLine(to: .init(x: 16, y: 7))
            p.move(to: .init(x: 21, y: 12))
            p.addLine(to: .init(x: 9, y: 12))
            p.move(to: .init(x: 9, y: 21))
            p.addLine(to: .init(x: 5, y: 21))
            p.addCurve(to: .init(x: 3, y: 19), control1: .init(x: 3.89543, y: 21), control2: .init(x: 3, y: 20.10457))
            p.addLine(to: .init(x: 3, y: 5))
            p.addCurve(to: .init(x: 5, y: 3), control1: .init(x: 3, y: 3.89543), control2: .init(x: 3.89543, y: 3))
            p.addLine(to: .init(x: 9, y: 3))
        case .next:
            p.move(to: .init(x: 9, y: 18))
            p.addLine(to: .init(x: 15, y: 12))
            p.addLine(to: .init(x: 9, y: 6))
        case .close:
            p.move(to: .init(x: 18, y: 6))
            p.addLine(to: .init(x: 6, y: 18))
            p.move(to: .init(x: 6, y: 6))
            p.addLine(to: .init(x: 18, y: 18))
        case .check:
            p.move(to: .init(x: 232.49, y: 80.49))
            p.addLine(to: .init(x: 104.49, y: 208.49))
            p.addCurve(to: .init(x: 95.99, y: 212.01946), control1: .init(x: 102.23838, y: 210.74945), control2: .init(x: 99.17982, y: 212.01946))
            p.addCurve(to: .init(x: 87.49, y: 208.49), control1: .init(x: 92.80018, y: 212.01946), control2: .init(x: 89.74162, y: 210.74945))
            p.addLine(to: .init(x: 31.49, y: 152.49))
            p.addCurve(to: .init(x: 31.49, y: 135.49), control1: .init(x: 26.79558, y: 147.79558), control2: .init(x: 26.79558, y: 140.18442))
            p.addCurve(to: .init(x: 48.49, y: 135.49), control1: .init(x: 36.18442, y: 130.79558), control2: .init(x: 43.79558, y: 130.79558))
            p.addLine(to: .init(x: 96, y: 183))
            p.addLine(to: .init(x: 215.51, y: 63.51))
            p.addCurve(to: .init(x: 232.51, y: 63.51), control1: .init(x: 220.20442, y: 58.81558), control2: .init(x: 227.81558, y: 58.81558))
            p.addCurve(to: .init(x: 232.51, y: 80.51), control1: .init(x: 237.20442, y: 68.20442), control2: .init(x: 237.20442, y: 75.81558))
            p.addLine(to: .init(x: 232.49, y: 80.49))
            p.closeSubpath()
        case .external:
            p.move(to: .init(x: 5, y: 12))
            p.addLine(to: .init(x: 19, y: 12))
            p.move(to: .init(x: 12, y: 5))
            p.addLine(to: .init(x: 19, y: 12))
            p.addLine(to: .init(x: 12, y: 19))
        case .plus:
            p.move(to: .init(x: 12, y: 5))
            p.addLine(to: .init(x: 12, y: 19))
            p.move(to: .init(x: 5, y: 12))
            p.addLine(to: .init(x: 19, y: 12))
        }
        return p
    }
}

/* lucide
ISC License

Copyright (c) 2026 Lucide Icons and Contributors

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.

---

The following Lucide icons are derived from the Feather project:

airplay, alert-circle, alert-octagon, alert-triangle, aperture, arrow-down-circle, arrow-down-left, arrow-down-right, arrow-down, arrow-left-circle, arrow-left, arrow-right-circle, arrow-right, arrow-up-circle, arrow-up-left, arrow-up-right, arrow-up, at-sign, calendar, cast, check, chevron-down, chevron-left, chevron-right, chevron-up, chevrons-down, chevrons-left, chevrons-right, chevrons-up, circle, clipboard, clock, code, columns, command, compass, corner-down-left, corner-down-right, corner-left-down, corner-left-up, corner-right-down, corner-right-up, corner-up-left, corner-up-right, crosshair, database, divide-circle, divide-square, dollar-sign, download, external-link, feather, frown, hash, headphones, help-circle, info, italic, key, layout, life-buoy, link-2, link, loader, lock, log-in, log-out, maximize, meh, minimize, minimize-2, minus-circle, minus-square, minus, monitor, moon, more-horizontal, more-vertical, move, music, navigation-2, navigation, octagon, pause-circle, percent, plus-circle, plus-square, plus, power, radio, rss, search, server, share, shopping-bag, sidebar, smartphone, smile, square, table-2, tablet, target, terminal, trash-2, trash, triangle, tv, type, upload, x-circle, x-octagon, x-square, x, zoom-in, zoom-out

The MIT License (MIT) (for the icons listed above)

Copyright (c) 2013-present Cole Bemis

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
/* fluent
MIT License

Copyright (c) 2020 Microsoft Corporation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
/* primer
MIT License

Copyright (c) 2026 GitHub Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
/* phosphor
MIT License

Copyright (c) 2023 Phosphor Icons

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
