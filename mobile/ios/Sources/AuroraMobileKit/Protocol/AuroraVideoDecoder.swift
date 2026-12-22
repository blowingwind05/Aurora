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
    case h264, hevc, av1

    var option: VideoCodecOption {
        switch self {
        case .h264: return .h264
        case .hevc: return .hevc
        case .av1: return .av1
        }
    }

    static var hardwareAV1: Bool {
        if #available(iOS 17, macOS 14, *) { return VTIsHardwareDecodeSupported(kCMVideoCodecType_AV1) }
        return false
    }

    static let av1Mask = UInt32(AURORA_VF_AV1_MAIN8 | AURORA_VF_AV1_MAIN10 |
                                AURORA_VF_AV1_HIGH8_444 | AURORA_VF_AV1_HIGH10_444)

    init?(format: Int32) {
        switch Int32(aurora_video_base_format(UInt32(bitPattern: format))) {
        case Int32(AURORA_VF_AV1_MAIN8), Int32(AURORA_VF_AV1_MAIN10): self = .av1
        case Int32(AURORA_VF_H264_MAIN): self = .h264
        case Int32(AURORA_VF_H265_MAIN), Int32(AURORA_VF_H265_MAIN10): self = .hevc
        default: return nil
        }
    }

    // The launch request passes a base bit plus sampling. Setup returns the full VF.
    static func automatic(server: Int32, local: UInt32, intent: VideoIntent) -> aurora_video_plan_t {
        let available = aurora_video_formats_for_server(UInt32(bitPattern: server)) & local
        var chosen = intent.pick(available: available, current: 0)
        if chosen == 0 {
            chosen = aurora_video_pick_format(available, 0, false, 420, true)
        }
        // Unknown legacy peers may still use AVC. Never invent support on a
        // host that explicitly advertised only incompatible formats.
        if chosen == 0 && server == 0 { chosen = local & UInt32(AURORA_VF_H264_MAIN) }
        return aurora_video_plan_t(formats: Int32(aurora_video_base_format(chosen)),
                                   codec: aurora_video_format_codec(chosen),
                                   hdr: aurora_video_format_hdr(chosen),
                                   yuv444: aurora_video_format_chroma(chosen) == 444)
    }
}

// Family-level hardware support is insufficient for an initial 444 offer.
// Probe the exact profile and verify both decoded plane geometry and depth.
struct ChromaSupport: Sendable {
    var h264 = false
    var hevc = false
    var hevc10 = false
    var av1Formats: UInt32 = 0

    // libaom realtime, 256x144, one independently decodable frame per profile.
    static let av1Probes: [(UInt32, String)] = [
        (UInt32(AURORA_VF_AV1_MAIN8), "CgsAAAADv/x5tfIAgDIvEACEAAIIIIgAAMG05cBvdcML/yzTwZx61Y2Y37zs2wbQ7SLcDNCpEJIPkwZgfHQ="),
        (UInt32(AURORA_VF_AV1_MAIN10), "CgsAAAADv/x5tfKAgDIyEACE4AYYYYgAAMMuZyqGKrymmjuGWrmDcrpfwwrhWUPaU7ToxpHaOKGMU3h6l1j91Yo="),
        (UInt32(AURORA_VF_AV1_HIGH8_444), "CgogAAADv/x5tfIEMjAQAIQAAgggiAAAwbTlwG90fSoqw4YlK2JUFJTtXHT3K4ObhakQme0W3T5nMLBluIA="),
        (UInt32(AURORA_VF_AV1_HIGH10_444), "CgogAAADv/x5tfKEMjMQAITgBhhhiAAAwy5nKoYoPEmrA8vHAiXbyAMDz6uRCtbEJvGmtjJywteUT58FT2hevMA=")
    ]

    func formats(hardwareHEVC: Bool) -> UInt32 {
        var result = UInt32(AURORA_VF_H264_MAIN) | (av1Formats & AuroraVideoCodec.av1Mask)
        if h264 { result |= UInt32(AURORA_VF_H264_HIGH8_444) }
        if hardwareHEVC {
            result |= UInt32(AURORA_VF_H265_MAIN | AURORA_VF_H265_MAIN10)
            if hevc { result |= UInt32(AURORA_VF_H265_REXT8_444) }
            if hevc10 { result |= UInt32(AURORA_VF_H265_REXT10_444) }
        }
        return result
    }

    func available(_ codec: VideoCodecOption, hdr: Bool) -> Bool {
        let av1 = av1Formats & UInt32(hdr ? AURORA_VF_AV1_HIGH10_444 : AURORA_VF_AV1_HIGH8_444) != 0
        switch codec {
        case .auto: return hdr ? hevc10 || av1 : h264 || hevc || av1
        case .h264: return !hdr && h264
        case .hevc: return hdr ? hevc10 : hevc
        case .av1: return av1
        }
    }

    static func probe() -> Self {
        func check(_ codec: AuroraVideoCodec, _ sample: String, tenBit: Bool = false, chroma: VideoChroma = .c444) -> Bool {
            let timing = CMSampleTimingInfo(duration: CMTime(value: 1, timescale: 60),
                                            presentationTimeStamp: .zero, decodeTimeStamp: .invalid)
            guard let data = Data(base64Encoded: sample),
                  let image = AuroraVideoDecoder(codec: codec).decode(data, isIDR: true, timing: timing),
                  VideoChroma.output(image) == chroma, VideoChroma.tenBit(image) == tenBit,
                  AuroraStreamVideo.displaySample(image, timing: timing) != nil else { return false }
            return true
        }
        var verified: UInt32 = 0
        if AuroraVideoCodec.hardwareAV1 {
            for (vf, bytes) in av1Probes {
                if check(.av1, bytes, tenBit: aurora_video_format_hdr(vf),
                         chroma: aurora_video_format_chroma(vf) == 444 ? .c444 : .c420) {
                    verified |= vf
                }
            }
        }
        return Self(
            h264: check(.h264, "AAAAAWf0AAuRmyhAjQgAAAMACAAAAwGQeKFMsAAAAAFo6+PESEQAAAABZYiEACv//vXb8yyn9JfApoLh3wKNQ7//B7ZT0Z0Yq4gC/LwzYAgp"),
            hevc: VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC) &&
                check(.hevc, "AAAAAUABDAH//wQIAAADAJ4IAAADAAAelZgJAAAAAUIBAQQIAAADAJ4IAAADAAAekAIEBAssrNJJlc0BAAADAAEAAAMAGQgAAAABRAHBcoYMQiQAAAABKAGvHYD3z4D/+JD6O3eHlpa6+s1htePBjw=="),
            // 128x128 BT.2020/PQ Range Extensions IDR, generated with x265.
            hevc10: VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC) &&
                check(.hevc, "AAAAAUABDAH//wQIAAADAJwIAAADAAA8lZgJAAAAAUIBAQQIAAADAJwIAAADAAA8kAIEBAmyys0kmV4C1AgIJBAAAAMAEAAAAwPAgAAAAAFEAcFyhgxCJAAAASgBrwpg+jaCP/sbobw3uKC2lkNcS8dCRg==", tenBit: true), av1Formats: verified)
    }
}

extension VideoChroma {
    static func tenBit(_ image: CVPixelBuffer) -> Bool {
        switch CVPixelBufferGetPixelFormatType(image) {
        case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, kCVPixelFormatType_420YpCbCr10BiPlanarFullRange,
             kCVPixelFormatType_444YpCbCr10, 0x78343434, 0x78663434: // v410, x444, xf44
            return true
        default: return false
        }
    }

    static func output(_ image: CVPixelBuffer) -> Self? {
        switch CVPixelBufferGetPixelFormatType(image) {
        case kCVPixelFormatType_444YpCbCr8, kCVPixelFormatType_444YpCbCr10: return .c444
        default: break
        }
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
    private var av1Width: Int32 = 0
    private var av1Height: Int32 = 0

    init?(_ annexB: Data, codec: AuroraVideoCodec) {
        guard !annexB.isEmpty, annexB.count <= 32 * 1024 * 1024 else { return nil }
        if codec == .av1 {
            var info = aurora_ios_av1_t()
            guard annexB.withUnsafeBytes({ (raw: UnsafeRawBufferPointer) in
                aurora_ios_av1_parse(raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &info)
            }) else { return nil }
            if info.sequence_size > 0 {
                var prefix = info.config_prefix.bigEndian
                var config = withUnsafeBytes(of: &prefix) { Data($0) }
                config.append(contentsOf: annexB.dropFirst(info.sequence_offset).prefix(info.sequence_size))
                parameters = [config]
            } else {
                parameters = []
            }
            // AV1 samples retain sized OBUs, including in-band sequence and HDR metadata.
            picture = info.sample_offset == 0 ? annexB : Data(annexB.dropFirst(info.sample_offset))
            randomAccess = info.key
            av1Width = info.width
            av1Height = info.height
            return
        }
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
                case .av1: return false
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
        if codec == .av1 {
            guard #available(iOS 17, macOS 14, *), parameters.count == 1, av1Width > 0, av1Height > 0 else { return nil }
            let atoms = ["av1C": parameters[0]]
            let extensions = [kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms as String: atoms]
            var description: CMVideoFormatDescription?
            guard CMVideoFormatDescriptionCreate(allocator: nil, codecType: kCMVideoCodecType_AV1,
                width: av1Width, height: av1Height, extensions: extensions as CFDictionary,
                formatDescriptionOut: &description) == noErr else { return nil }
            return description
        }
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
            case .av1: return nil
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
        guard let description = unit.description(for: codec) else { return false }
        if let session, VTDecompressionSessionCanAcceptFormatDescription(session, formatDescription: description) {
            parameters = unit.parameters
            format = description
            return true
        }
        reset()
        let attributes = [kCVPixelBufferIOSurfacePropertiesKey as String: [:] as [String: Any]]
        var specification: CFDictionary?
        if codec == .av1 {
            guard #available(iOS 17, macOS 14, *), AuroraVideoCodec.hardwareAV1 else { return false }
            specification = [kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder as String: true] as CFDictionary
        }
        guard VTDecompressionSessionCreate(allocator: nil, formatDescription: description,
            decoderSpecification: specification, imageBufferAttributes: attributes as CFDictionary,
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
        if let image = decodeSample(unit, timing: timing) { return image }
        // A session may accept the format description and still reject the
        // first picture. A static desktop might never send another picture.
        guard isIDR, !unit.parameters.isEmpty else { return nil }
        reset()
        guard configure(unit) else { return nil }
        return decodeSample(unit, timing: timing)
    }

    private func decodeSample(_ unit: AuroraVideoAccessUnit, timing: CMSampleTimingInfo) -> CVPixelBuffer? {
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
