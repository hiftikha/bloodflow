import AVFoundation
import Foundation

// Read every video frame through an independent decoder on macOS.
let asset = AVURLAsset(url: URL(fileURLWithPath: CommandLine.arguments[1]))
let reader = try AVAssetReader(asset: asset)
guard let track = asset.tracks(withMediaType: .video).first else { exit(1) }
let output = AVAssetReaderTrackOutput(track: track, outputSettings: [
    kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
])
reader.add(output)
guard reader.startReading() else { exit(2) }
var count = 0
let timestamps = CommandLine.arguments[2] == "--timestamps"
while let sample = output.copyNextSampleBuffer() {
    let pts = CMSampleBufferGetPresentationTimeStamp(sample)
    if timestamps {
        print("\(pts.value)/\(pts.timescale)")
    } else {
        guard CMTimeCompare(pts, CMTime(value: Int64(count), timescale: 30)) == 0 else { exit(3) }
    }
    count += 1
}
guard reader.status == .completed && (timestamps || count == Int(CommandLine.arguments[2])) else { exit(4) }
