// Run with swift on macOS. The optional capture samples only this window.
import Foundation

struct Band {
    var peak = 0
    var top: Int?
    var bottom: Int?
}

// At the center both branches paint; the two flanking patches isolate each
// branch's ink on the same scanline. Locate the patches by their controls,
// without selecting a pixel based on the answer in the middle.
func overlapInk(_ bgra: UnsafePointer<UInt8>, width: Int, height: Int, stride: Int)
    -> (redOnly: Int, blueOnly: Int, sharedRed: Int, sharedBlue: Int)? {
    let dx = 16
    guard width / 2 > 2 * dx, height > 0 else { return nil }
    var best = 23
    var result: (Int, Int, Int, Int)?
    for y in height/5..<height {
        let row = bgra + y * stride
        for x in width/2+dx..<width-dx {
            let p = row + 4 * x
            let red = p - 4 * dx, blue = p + 4 * dx
            let strength = min(Int(red[2]) - Int(max(red[0],red[1])),
                               Int(blue[0]) - Int(max(blue[1],blue[2])))
            if strength > best {
                best = strength
                result = (Int(red[2]), Int(blue[0]), Int(p[2]), Int(p[0]))
            }
        }
    }
    return result
}

struct Sample {
    let time: Double
    let bands: [Band]
    func gap(_ base: Int) -> Int? {
        guard let above = bands[base+2].bottom, let below = bands[base+1].top else { return nil }
        return below - above - 1
    }
}

// Report an interval: the actual onset can be anywhere between two delivered frames.
func insertionGap(_ frames: [Sample], start: Double, end: Double, column: Int) -> String? {
    let base = column * 3
    guard let before = frames.last(where: { $0.time < start }),
          before.bands[base].peak == 0, let closed = before.gap(base) else { return nil }
    let samples = frames.filter { $0.time >= start && $0.time < end }
    guard let last = samples.last, last.bands[base].peak > 0, let open = last.gap(base), open > closed,
          let i = samples.firstIndex(where: { $0.bands[base].peak > 0 }),
          let now = samples[i].gap(base) else { return nil }
    let previous = i == 0 ? before : samples[i-1]
    guard let old = previous.gap(base) else { return nil }
    return "between-row gap: closed \(closed) px, open \(open) px; " +
        "last invisible \(old) px, first visible \(now) px " +
        String(format: "(%.1f ms between samples)", 1000 * (samples[i].time - previous.time))
}

// Color above the strongest other channel measures visible ink, not the framework's opacity.
func bands(_ bgra: UnsafePointer<UInt8>, width: Int, height: Int, stride: Int) -> [Band] {
    var result = Array(repeating: Band(), count: 6)
    // Skip window chrome; macOS traffic lights would otherwise read as View markers.
    for y in (height / 5)..<height {
        for x in 0..<width {
            let half = width / 2
            let localX = x % half
            guard localX > half / 6, localX < half * 5 / 6 else { continue }
            let p = bgra + y * stride + 4 * x
            let (r, g, b) = (Int(p[2]), Int(p[1]), Int(p[0]))
            let channel: Int, strength: Int
            if r > max(g,b) { channel = 0; strength = r - max(g,b) }
            else if g > max(r,b) { channel = 1; strength = g - max(r,b) }
            else { channel = 2; strength = b - max(r,g) }
            guard strength >= 12 else { continue }
            let i = (x < half ? 0 : 3) + channel
            result[i].peak = max(result[i].peak, strength)
            if result[i].top == nil { result[i].top = y }
            result[i].bottom = y
        }
    }
    return result
}

if CommandLine.arguments.contains("--self-test") {
    var pixels = [UInt8](repeating: 0, count: 20 * 3 * 4)
    pixels[(20+5)*4+2] = 128
    pixels[(40+15)*4+1] = 255
    let sample = pixels.withUnsafeBufferPointer { bands($0.baseAddress!, width: 20, height: 3, stride: 80) }
    precondition(sample[0].peak == 128 && sample[0].top == 1 && sample[0].bottom == 1)
    precondition(sample[4].peak == 255 && sample[4].top == 2 && sample[5].top == nil)
    func observed(_ time: Double, _ gap: Int, _ visible: Bool) -> Sample {
        Sample(time: time, bands: [Band(peak: visible ? 200 : 0), Band(top: 11 + gap), Band(bottom: 10)])
    }
    let frames = [observed(0,6,false), observed(0.1,8,false), observed(0.2,12,true), observed(0.3,56,true)]
    precondition(insertionGap(frames, start: 0.05, end: 1, column: 0)?.contains("last invisible 8 px, first visible 12 px") == true)
    precondition(insertionGap(frames, start: 0.05, end: 0.15, column: 0) == nil)
    var patches = [UInt8](repeating: 0, count: 100 * 4)
    patches[56*4+2] = 130; patches[72*4+2] = 65
    patches[72*4] = 110; patches[88*4] = 110
    precondition(patches.withUnsafeBufferPointer {
        guard let s = overlapInk($0.baseAddress!, width: 100, height: 1, stride: 400) else { return false }
        return s.redOnly == 130 && s.blueOnly == 110 && s.sharedRed == 65 && s.sharedBlue == 110
    })
    print("Marker measurement passed")
    exit(0)
}

#if os(macOS)
import AppKit
import SwiftUI
import ScreenCaptureKit
import CoreMedia

@MainActor
final class Model: ObservableObject {
    let between = CommandLine.arguments.contains("--between")
    let overlap = CommandLine.arguments.contains("--overlap")
    @Published var shown = !CommandLine.arguments.contains("--between")
    func toggle() {
        if CommandLine.arguments.contains("--slow") {
            withAnimation(.linear(duration: 0.8)) { shown.toggle() }
        } else {
            withAnimation { shown.toggle() }
        }
    }
}

struct Fixture: View {
    @ObservedObject var model: Model
    func mark(_ color: Color, at x: CGFloat) -> some View {
        Rectangle().fill(color).frame(width: 6, height: 14).offset(x: x)
    }
    @ViewBuilder func swatches(search: Bool) -> some View {
        if model.overlap {
            let color = search ? Color(red: 1, green: 0, blue: 0) : Color(red: 0, green: 0, blue: 1)
            ZStack {
                Rectangle().fill(color).frame(width: 8, height: 12)
                Rectangle().fill(color).frame(width: 8, height: 12).offset(x: search ? -16 : 16)
            }
        }
    }
    var search: some View {
        Button("Search") { model.toggle() }.buttonStyle(.plain)
            .frame(width: 190, height: 44).overlay(mark(.red, at: -44))
            .overlay(alignment: .top) { swatches(search: true) }
    }
    var header: some View {
        Text("Results").frame(width: 190, height: 64).overlay(mark(.blue, at: -65))
            .overlay(alignment: .top) { swatches(search: false) }
    }
    var sibling: some View {
        Text("Following row").frame(width: 190, height: 32).overlay(mark(.green, at: 62))
    }
    // A fixed, centered canvas lets both surviving neighbors move. Separate marker
    // lanes keep their full heights measurable even when their y ranges intersect.
    func betweenRows(move: Bool) -> some View {
        VStack(spacing: 6) {
            ForEach(model.shown ? [0, 1, 2] : [0, 2], id: \.self) { id in
                let height: CGFloat = id == 1 ? 44 : 26
                let label = ["Above", "Inserted", "Below"][id]
                let color: Color = [.blue, .red, .green][id]
                let lane: CGFloat = [-48, 0, 48][id]
                Text(label).frame(width: 180, height: height)
                    .overlay(Rectangle().fill(color).frame(width: 5, height: height).offset(x: lane))
                    .modifier(EdgeEntry(enabled: move && id == 1))
            }
        }.frame(width: 190, height: 156)
    }
    var body: some View {
        VStack(spacing: 12) {
            Button("Toggle both") { model.toggle() }.buttonStyle(.plain)
            HStack(alignment: .top, spacing: 24) {
                if model.between {
                    VStack { Text("Default"); betweenRows(move: false) }
                    VStack { Text("Top edge"); betweenRows(move: true) }
                } else {
                VStack(spacing: 0) {
                    Text("Remove").font(.headline)
                    if model.shown { search }
                    sibling
                }
                VStack(spacing: 0) {
                    Text("Replace").font(.headline)
                    if model.shown { search } else { header }
                    sibling
                }
                }
            }
        }
        .frame(width: 440, height: model.between ? 250 : 200, alignment: .top)
        .padding(.top, 12).background(Color.black).foregroundStyle(.white)
        .preferredColorScheme(.dark)
    }
}

struct EdgeEntry: ViewModifier {
    let enabled: Bool
    @ViewBuilder func body(content: Content) -> some View {
        if enabled { content.transition(.move(edge: .top)) } else { content }
    }
}

@available(macOS 13.0, *)
final class Samples: NSObject, SCStreamOutput {
    let queue = DispatchQueue(label: "stack-transition-reference")
    var lines: [String] = []
    var start: Double?
    var seen = Set<Int>()
    var frames: [Sample] = []
    let sampleOverlap = CommandLine.arguments.contains("--overlap")
    var overlapLines: [String] = []
    func stream(_ stream: SCStream, didOutputSampleBuffer sample: CMSampleBuffer,
                of type: SCStreamOutputType) {
        guard type == .screen, let buffer = sample.imageBuffer,
              let attachments = CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: false)
                as? [[SCStreamFrameInfo: Any]], let status = attachments.first?[.status] as? Int,
              status == SCFrameStatus.complete.rawValue,
              CVPixelBufferLockBaseAddress(buffer, .readOnly) == kCVReturnSuccess else { return }
        defer { CVPixelBufferUnlockBaseAddress(buffer, .readOnly) }
        guard let base = CVPixelBufferGetBaseAddress(buffer) else { return }
        let values = bands(base.assumingMemoryBound(to: UInt8.self), width: CVPixelBufferGetWidth(buffer),
                           height: CVPixelBufferGetHeight(buffer), stride: CVPixelBufferGetBytesPerRow(buffer))
        let time = sample.presentationTimeStamp.seconds
        if start == nil { start = time }
        frames.append(Sample(time: time, bands: values))
        if sampleOverlap, let ink = overlapInk(base.assumingMemoryBound(to: UInt8.self),
                width: CVPixelBufferGetWidth(buffer), height: CVPixelBufferGetHeight(buffer),
                stride: CVPixelBufferGetBytesPerRow(buffer)) {
            overlapLines.append("\((time-start!)*1000),\(ink.redOnly),\(ink.blueOnly),\(ink.sharedRed),\(ink.sharedBlue)")
        }
        let i = lines.count
        for (index, value) in values.enumerated() {
            if value.peak > 0 { seen.insert(index) }
            let top = value.top.map(String.init) ?? "", bottom = value.bottom.map(String.init) ?? ""
            lines.append("\(i/6),\((time-start!)*1000),\(index/3),\(index%3),\(value.peak),\(top),\(bottom)")
        }
    }
}

@available(macOS 13.0, *)
@MainActor func capture(_ window: NSWindow, _ model: Model, to url: URL) async throws {
    let content = try await SCShareableContent.excludingDesktopWindows(false, onScreenWindowsOnly: true)
    guard let own = content.windows.first(where: { $0.windowID == CGWindowID(window.windowNumber) })
        else { throw NSError(domain: "Fixture window unavailable to Screen Recording", code: 1) }
    let config = SCStreamConfiguration()
    config.width = Int(own.frame.width); config.height = Int(own.frame.height)
    config.pixelFormat = kCVPixelFormatType_32BGRA
    config.minimumFrameInterval = CMTime(value: 1, timescale: 60)
    config.showsCursor = false
    let sink = Samples()
    let stream = SCStream(filter: SCContentFilter(desktopIndependentWindow: own), configuration: config, delegate: nil)
    try stream.addStreamOutput(sink, type: .screen, sampleHandlerQueue: sink.queue)
    try await stream.startCapture()
    var events: [(time: Double, shown: Bool)] = []
    for delay in [700, 1250, 1250, 120] {
        try await Task.sleep(nanoseconds: UInt64(delay) * 1_000_000)
        let time = CMClockGetTime(CMClockGetHostTimeClock()).seconds
        model.toggle()
        events.append((time, model.shown))
    }
    try await Task.sleep(nanoseconds: 1_250_000_000)
    try await stream.stopCapture()
    let between = model.between
    let required = between ? Array(0..<6) : [0,1,3,4,5]
    let origin: Double = try sink.queue.sync {
        guard let first = sink.start, required.allSatisfy(sink.seen.contains) else {
            throw NSError(domain: "Missing reference markers", code: 2)
        }
        try (["frame,time_ms,column,channel,peak,top_y,bottom_y"] + sink.lines)
            .joined(separator: "\n").write(to: url, atomically: true, encoding: .utf8)
        if sink.sampleOverlap {
            let path = url.deletingPathExtension().appendingPathExtension("overlap.csv")
            try (["time_ms,red_only,blue_only,shared_red,shared_blue"] + sink.overlapLines)
                .joined(separator: "\n").write(to: path, atomically: true, encoding: .utf8)
            print("Same-pixel observations: \(sink.overlapLines.count)")
        }
        if between {
            for (i, name) in ["default", "edge"].enumerated() {
                let report = insertionGap(sink.frames, start: events[0].time, end: events[1].time, column: i)
                print("\(name): \(report ?? "inconclusive: missing baseline, motion or visible endpoint")")
            }
        }
        return first
    }
    let metadata: [String: Any] = [
        "os": ProcessInfo.processInfo.operatingSystemVersionString,
        "case": model.between ? "between" : model.overlap ? "replace-overlap" : "remove-replace",
        "events": events.map { ["time_ms": ($0.time - origin) * 1000, "shown": $0.shown] as [String: Any] },
        "animation": CommandLine.arguments.contains("--slow") ? "linear 800 ms" : "default",
        "reduceMotion": NSWorkspace.shared.accessibilityDisplayShouldReduceMotion,
        "captureSize": [config.width, config.height], "requestedHz": 60
    ]
    try JSONSerialization.data(withJSONObject: metadata, options: [.prettyPrinted, .sortedKeys])
        .write(to: url.deletingPathExtension().appendingPathExtension("json"), options: .atomic)
}

@MainActor final class Delegate: NSObject, NSApplicationDelegate {
    let model = Model()
    var window: NSWindow?
    func applicationDidFinishLaunching(_ notification: Notification) {
        let window = NSWindow(contentViewController: NSHostingController(rootView: Fixture(model: model)))
        self.window = window
        window.title = "Stack transition reference"
        window.center(); window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        if let index = CommandLine.arguments.firstIndex(of: "--capture") {
            guard #available(macOS 13, *), index + 1 < CommandLine.arguments.count else {
                fputs("--capture requires macOS 13+ and an output CSV path\n", stderr); exit(2)
            }
            Task {
                do {
                    try await capture(window, model, to: URL(fileURLWithPath: CommandLine.arguments[index+1]))
                    NSApp.terminate(nil)
                } catch { fputs("Capture failed: \(error)\n", stderr); exit(1) }
            }
        }
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}
MainActor.assumeIsolated {
    let app = NSApplication.shared
    let delegate = Delegate()
    app.setActivationPolicy(.regular)
    app.delegate = delegate
    withExtendedLifetime(delegate) { app.run() }
}
#else
fputs("The visual reference requires SwiftUI on macOS. Use --self-test to check the sampler.\n", stderr)
exit(2)
#endif
