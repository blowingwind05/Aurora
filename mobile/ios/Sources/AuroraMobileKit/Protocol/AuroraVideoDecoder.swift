// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import CoreMedia
import CoreVideo
import Foundation
import VideoToolbox

extension CMSampleBuffer {
    /// Mutate Core Media's own attachment dictionary, without bridging it to a Swift copy.
    func setVideoFlag(_ key: CFString) -> Bool {
        guard let array = CMSampleBufferGetSampleAttachmentsArray(self, createIfNecessary: true),
              CFArrayGetCount(array) == 1, let entry = CFArrayGetValueAtIndex(array, 0) else { return false }
        let flags = unsafeBitCast(entry, to: CFMutableDictionary.self)
        CFDictionarySetValue(flags, Unmanaged.passUnretained(key).toOpaque(),
                             Unmanaged.passUnretained(kCFBooleanTrue).toOpaque())
        return true
    }
}

enum AuroraVideoCodec: Equatable, Sendable {
    case h264, hevc

    init?(format: Int32) {
        switch format {
        case Int32(AURORA_VF_H264_MAIN): self = .h264
        case Int32(AURORA_VF_H265_MAIN), Int32(AURORA_VF_H265_MAIN10): self = .hevc
        default: return nil
        }
    }

    static func plan(preference: UInt8, server: Int32, hdr: Bool, hevc: Bool) -> aurora_video_plan_t {
        // No AV1 parser or verified 4:4:4 output on this decoder.
        aurora_video_plan_build(Int32(preference), UInt32(bitPattern: server), false, hevc, hdr, false)
    }
}

// VTIsHardwareDecodeSupported only identifies a codec family. Probe an actual
// 128x128 SDR 4:4:4 IDR (solid blue, x264/x265, SEI removed) on this device.
struct ChromaSupport: Sendable {
    var h264 = false
    var hevc = false

    func available(_ codec: VideoCodecOption, hdr: Bool) -> Bool {
        guard !hdr else { return false } // No verified Main 4:4:4 10 path.
        switch codec {
        case .auto: return h264 || hevc
        case .h264: return h264
        case .hevc: return hevc
        case .av1: return false
        }
    }

    static func probe() -> Self {
        func check(_ codec: AuroraVideoCodec, _ sample: String) -> Bool {
            let timing = CMSampleTimingInfo(duration: CMTime(value: 1, timescale: 60),
                                            presentationTimeStamp: .zero, decodeTimeStamp: .invalid)
            guard let data = Data(base64Encoded: sample),
                  let image = AuroraVideoDecoder(codec: codec).decode(data, isIDR: true, timing: timing)
            else { return false }
            return VideoChroma.output(image) == .c444
        }
        return Self(
            h264: check(.h264, "AAAAAWf0AAuRmyhAjQgAAAMACAAAAwGQeKFMsAAAAAFo6+PESEQAAAABZYiEACv//vXb8yyn9JfApoLh3wKNQ7//B7ZT0Z0Yq4gC/LwzYAgp"),
            hevc: VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC) &&
                check(.hevc, "AAAAAUABDAH//wQIAAADAJ4IAAADAAAelZgJAAAAAUIBAQQIAAADAJ4IAAADAAAekAIEBAssrNJJlc0BAAADAAEAAAMAGQgAAAABRAHBcoYMQiQAAAABKAGvHYD3z4D/+JD6O3eHlpa6+s1htePBjw=="))
    }
}

extension VideoChroma {
    static func output(_ image: CVPixelBuffer) -> Self? {
        guard CVPixelBufferGetPlaneCount(image) >= 2 else { return nil }
        let w = CVPixelBufferGetWidthOfPlane(image, 0), h = CVPixelBufferGetHeightOfPlane(image, 0)
        let cw = CVPixelBufferGetWidthOfPlane(image, 1), ch = CVPixelBufferGetHeightOfPlane(image, 1)
        if cw == w && ch == h { return .c444 }
        if cw * 2 == w && ch * 2 == h { return .c420 }
        return nil
    }
}

/// One Moonlight decode unit contains one picture, possibly several slices.
/// Keep SEI (including HDR metadata) in the access unit, and configure VT separately.
struct AuroraVideoAccessUnit {
    let parameters: [Data]
    let picture: Data
    let randomAccess: Bool

    init?(_ annexB: Data, codec: AuroraVideoCodec) {
        guard !annexB.isEmpty, annexB.count <= 32 * 1024 * 1024 else { return nil }
        var sets: [Data] = []
        var payload = Data()
        payload.reserveCapacity(annexB.count)
        var sync: Bool?
        let valid = annexB.withUnsafeBytes { (raw: UnsafeRawBufferPointer) -> Bool in
            let bytes = raw.bindMemory(to: UInt8.self)
            guard let base = bytes.baseAddress else { return false }
            var start: Int?
            var zeroes = 0
            var count = 0

            func consume(_ lower: Int, _ upper: Int) -> Bool {
                let size = upper - lower
                guard size > (codec == .h264 ? 1 : 2), count < 4096, bytes[lower] & 0x80 == 0 else { return false }
                count += 1
                let type: UInt8
                let parameter: Bool
                let slice: Bool
                let key: Bool
                switch codec {
                case .h264:
                    type = bytes[lower] & 31
                    guard (1...23).contains(type) else { return false }
                    parameter = type == 7 || type == 8
                    slice = (1...5).contains(type)
                    key = type == 5
                case .hevc:
                    guard bytes[lower + 1] & 7 != 0 else { return false }
                    type = (bytes[lower] >> 1) & 63
                    parameter = (32...34).contains(type)
                    slice = type <= 31
                    key = (16...21).contains(type)
                }
                if parameter {
                    // The bridge supplies SPS/PPS or VPS/SPS/PPS in order on an IDR.
                    let first = codec == .h264 ? 7 : 32
                    guard sync == nil, size <= 65535, Int(type) == first + sets.count else { return false }
                    sets.append(Data(bytes: base + lower, count: size))
                } else {
                    if slice {
                        guard sync == nil || sync == key else { return false }
                        sync = key
                    }
                    var length = UInt32(size).bigEndian
                    withUnsafeBytes(of: &length) { payload.append(contentsOf: $0) }
                    payload.append(base + lower, count: size)
                }
                return true
            }

            for i in bytes.indices {
                if bytes[i] == 0 {
                    zeroes += 1
                    continue
                }
                if bytes[i] == 1 && zeroes >= 2 {
                    if let start {
                        guard consume(start, i - zeroes) else { return false }
                    } else if i != zeroes { return false }
                    start = i + 1
                } else if start == nil { return false }
                zeroes = 0
            }
            guard let start else { return false }
            return consume(start, bytes.count - zeroes)
        }
        guard valid, let sync, sets.isEmpty || (sync && sets.count == (codec == .h264 ? 2 : 3)) else { return nil }
        parameters = sets
        picture = payload
        randomAccess = sync
    }

    func description(for codec: AuroraVideoCodec) -> CMVideoFormatDescription? {
        guard parameters.count == (codec == .h264 ? 2 : 3) else { return nil }
        let sizes = parameters.map(\.count)
        let joined = parameters.reduce(into: Data()) { $0.append($1) }
        return joined.withUnsafeBytes { (raw: UnsafeRawBufferPointer) -> CMVideoFormatDescription? in
            guard let base = raw.bindMemory(to: UInt8.self).baseAddress else { return nil }
            var pointers = [base, base + sizes[0]]
            if codec == .hevc { pointers.append(base + sizes[0] + sizes[1]) }
            var format: CMVideoFormatDescription?
            let status: OSStatus
            switch codec {
            case .h264:
                status = CMVideoFormatDescriptionCreateFromH264ParameterSets(
                    allocator: nil, parameterSetCount: sizes.count, parameterSetPointers: pointers,
                    parameterSetSizes: sizes, nalUnitHeaderLength: 4, formatDescriptionOut: &format)
            case .hevc:
                status = CMVideoFormatDescriptionCreateFromHEVCParameterSets(
                    allocator: nil, parameterSetCount: sizes.count, parameterSetPointers: pointers,
                    parameterSetSizes: sizes, nalUnitHeaderLength: 4, extensions: nil, formatDescriptionOut: &format)
            }
            return status == noErr ? format : nil
        }
    }

    func sample(format: CMVideoFormatDescription, timing: CMSampleTimingInfo) -> CMSampleBuffer? {
        var block: CMBlockBuffer?
        var size = picture.count
        guard CMBlockBufferCreateWithMemoryBlock(allocator: nil, memoryBlock: nil, blockLength: size,
            blockAllocator: kCFAllocatorDefault, customBlockSource: nil, offsetToData: 0, dataLength: size,
            flags: 0, blockBufferOut: &block) == noErr, let block else { return nil }
        let status = picture.withUnsafeBytes { raw in
            CMBlockBufferReplaceDataBytes(with: raw.baseAddress!, blockBuffer: block,
                                          offsetIntoDestination: 0, dataLength: size)
        }
        var sample: CMSampleBuffer?
        var time = timing
        guard status == noErr, CMSampleBufferCreateReady(allocator: nil, dataBuffer: block,
            formatDescription: format, sampleCount: 1, sampleTimingEntryCount: 1, sampleTimingArray: &time,
            sampleSizeEntryCount: 1, sampleSizeArray: &size, sampleBufferOut: &sample) == noErr,
            let sample, randomAccess || sample.setVideoFlag(kCMSampleAttachmentKey_NotSync) else { return nil }
        return sample
    }
}

/// Used only on the serial decoder queue. No temporal reordering for these low-latency streams.
final class AuroraVideoDecoder {
    let codec: AuroraVideoCodec
    private var parameters: [Data] = []
    private var format: CMVideoFormatDescription?
    private var session: VTDecompressionSession?

    init(codec: AuroraVideoCodec) { self.codec = codec }
    deinit { reset() }

    func reset() {
        if let session { VTDecompressionSessionInvalidate(session) }
        session = nil
        format = nil
        parameters = []
    }

    private func configure(_ unit: AuroraVideoAccessUnit) -> Bool {
        reset()
        guard let description = unit.description(for: codec) else { return false }
        let attributes = [kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any]]
        guard VTDecompressionSessionCreate(allocator: nil, formatDescription: description,
            decoderSpecification: nil, imageBufferAttributes: attributes as CFDictionary,
            outputCallback: nil, decompressionSessionOut: &session) == noErr, let session else { return false }
        VTSessionSetProperty(session, key: kVTDecompressionPropertyKey_RealTime, value: kCFBooleanTrue)
        parameters = unit.parameters
        format = description
        return true
    }

    private final class Output: @unchecked Sendable {
        var image: CVPixelBuffer?
    }

    func decode(_ data: Data, isIDR: Bool, timing: CMSampleTimingInfo) -> CVPixelBuffer? {
        guard let unit = AuroraVideoAccessUnit(data, codec: codec), unit.randomAccess == isIDR else { return nil }
        if !unit.parameters.isEmpty && unit.parameters != parameters {
            guard configure(unit) else { return nil }
        }
        guard let session, let format, let sample = unit.sample(format: format, timing: timing) else { return nil }
        // With both asynchronous and temporal flags clear, VT finishes the handler before
        // returning. The surrounding work queue keeps the RTP direct-submit callback free.
        let output = Output()
        let status = VTDecompressionSessionDecodeFrame(session, sampleBuffer: sample, flags: [],
                                                       infoFlagsOut: nil) { result, flags, image, _, _ in
            if result == noErr && !flags.contains(.frameDropped) { output.image = image }
        }
        return status == noErr ? output.image : nil
    }
}
