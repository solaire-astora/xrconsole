// Generates a 1920x1080 60 fps H.264 test clip for XRConsole's test_video mode:
// a white bar sweeps across the screen once per second over 8 colour columns, and a
// row of blocks flips per frame, so dropped or repeated frames are visible.
//
//   swift tools/make_test_clip.swift out.mp4 [seconds]
import AVFoundation
import CoreVideo
import Foundation

let args = CommandLine.arguments
guard args.count >= 2 else {
    print("usage: make_test_clip.swift out.mp4 [seconds]")
    exit(1)
}
let outURL = URL(fileURLWithPath: args[1])
let seconds = args.count >= 3 ? Int(args[2]) ?? 10 : 10
let width = 1920, height = 1080, fps: Int32 = 60
try? FileManager.default.removeItem(at: outURL)

let writer = try AVAssetWriter(outputURL: outURL, fileType: .mp4)
let input = AVAssetWriterInput(mediaType: .video, outputSettings: [
    AVVideoCodecKey: AVVideoCodecType.h264,
    AVVideoWidthKey: width,
    AVVideoHeightKey: height,
    AVVideoCompressionPropertiesKey: [
        AVVideoAverageBitRateKey: 20_000_000,
        AVVideoMaxKeyFrameIntervalKey: 60,
        AVVideoAllowFrameReorderingKey: false,  // no B-frames, like a game stream
    ],
])
input.expectsMediaDataInRealTime = false
let adaptor = AVAssetWriterInputPixelBufferAdaptor(assetWriterInput: input, sourcePixelBufferAttributes: [
    kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
    kCVPixelBufferWidthKey as String: width,
    kCVPixelBufferHeightKey as String: height,
])
writer.add(input)
writer.startWriting()
writer.startSession(atSourceTime: .zero)

// BGRA colours
let columns: [(UInt8, UInt8, UInt8)] = [(191, 191, 191), (0, 191, 191), (191, 191, 0), (0, 191, 0),
                                        (191, 0, 191), (0, 0, 191), (191, 0, 0), (40, 40, 40)]

func fill(_ base: UnsafeMutablePointer<UInt8>, _ stride: Int, _ x0: Int, _ y0: Int, _ w: Int, _ h: Int,
          _ c: (UInt8, UInt8, UInt8)) {
    for y in max(0, y0)..<min(height, y0 + h) {
        let row = base + y * stride
        for x in max(0, x0)..<min(width, x0 + w) {
            let p = row + x * 4
            p[0] = c.0; p[1] = c.1; p[2] = c.2; p[3] = 255
        }
    }
}

let total = seconds * Int(fps)
for frame in 0..<total {
    while !input.isReadyForMoreMediaData { usleep(1000) }
    var pb: CVPixelBuffer?
    CVPixelBufferPoolCreatePixelBuffer(nil, adaptor.pixelBufferPool!, &pb)
    guard let buffer = pb else { fatalError("no pixel buffer") }
    CVPixelBufferLockBaseAddress(buffer, [])
    let base = CVPixelBufferGetBaseAddress(buffer)!.assumingMemoryBound(to: UInt8.self)
    let stride = CVPixelBufferGetBytesPerRow(buffer)
    let colW = width / columns.count
    for (i, c) in columns.enumerated() { fill(base, stride, i * colW, 0, colW, height, c) }
    // sweeping bar: one pass per second
    let x = (frame % Int(fps)) * (width - 40) / (Int(fps) - 1)
    fill(base, stride, x, 0, 40, height, (255, 255, 255))
    // frame-parity blocks across the bottom: 60 blocks, block (frame % 60) lit
    let blockW = width / 60
    fill(base, stride, 0, height - 60, width, 60, (0, 0, 0))
    fill(base, stride, (frame % 60) * blockW, height - 60, blockW, 60, (0, 255, 255))
    CVPixelBufferUnlockBaseAddress(buffer, [])
    adaptor.append(buffer, withPresentationTime: CMTime(value: CMTimeValue(frame), timescale: fps))
}
input.markAsFinished()
let done = DispatchSemaphore(value: 0)
writer.finishWriting { done.signal() }
done.wait()
print("wrote \(outURL.path): \(total) frames, status \(writer.status.rawValue)")
