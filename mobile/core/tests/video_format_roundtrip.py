# SPDX-License-Identifier: GPL-3.0-only
"""Run with PyAV and the path to aurora_format_test. No network or physical GPU required."""
from fractions import Fraction
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

import av


def encode(codec, pixel_format):
    enc = av.CodecContext.create(codec, "w")
    enc.width, enc.height = 320, 208
    enc.pix_fmt = pixel_format
    enc.time_base = Fraction(1, 60)
    enc.thread_count = 1
    enc.options = {
        "libx264": {"preset": "ultrafast", "tune": "zerolatency"},
        "libx265": {"preset": "ultrafast", "x265-params": "pools=none:frame-threads=1:log-level=error"},
        "libsvtav1": {"preset": "12", "svtav1-params": "lp=1"},
    }[codec]
    frame = av.VideoFrame(enc.width, enc.height, pixel_format)
    frame.pts = 0
    for i, plane in enumerate(frame.planes):
        sample = bytes([96 if not i else 128])
        if "10le" in pixel_format:
            sample = struct.pack("<H", sample[0] * 4)
        plane.update(sample * (plane.buffer_size // len(sample)))
    packets = [*enc.encode(frame), *enc.encode(None)]
    assert len(packets) == 1 and packets[0].is_keyframe
    return bytes(packets[0])


def main(executable, av1_samples=None):
    modes = [
        (1, "libx264", "h264", "yuv420p"),
        (0x100, "libx265", "hevc", "yuv420p"),
        (0x1000, "libsvtav1", "libdav1d", "yuv420p"),
        (0x400, "libx265", "hevc", "yuv444p"),
        (0x800, "libx265", "hevc", "yuv444p10le"),
        (0x200, "libx265", "hevc", "yuv420p10le"),
        (0x2000, "libsvtav1", "libdav1d", "yuv420p10le"),
        (4, "libx264", "h264", "yuv444p"),
    ]
    payloads = {vf: encode(codec, fmt) for vf, codec, _, fmt in modes}
    sizes = {vf: (320, 208) for vf in payloads}
    if av1_samples:
        for vf, fmt in ((0x4000, "yuv444p"), (0x8000, "yuv444p10le")):
            with av.open(str(Path(av1_samples) / (fmt + ".obu")), format="obu") as stream:
                packet = next(p for p in stream.demux(video=0) if p.is_keyframe)
                payloads[vf] = bytes(packet)
                source_pic = packet.decode() + stream.streams.video[0].codec_context.decode(None)
                assert len(source_pic) == 1 and source_pic[0].format.name == fmt
                sizes[vf] = source_pic[0].width, source_pic[0].height
                modes.append((vf, "external", "libdav1d", fmt))
    sequence = modes + modes[-2::-1]
    with tempfile.TemporaryDirectory() as tmp:
        source, result = Path(tmp) / "in", Path(tmp) / "out"
        with source.open("wb") as packets:
            for vf, *_ in sequence:
                packets.write(struct.pack("=II", vf, len(payloads[vf])))
                packets.write(payloads[vf])
        subprocess.run([executable, source, result], check=True, timeout=30)
        with result.open("rb") as frames:
            for vf, _, decoder, fmt in sequence:
                actual, size = struct.unpack("=II", frames.read(8))
                assert actual == vf
                dec = av.CodecContext.create(decoder, "r")
                pics = [*dec.decode(av.Packet(frames.read(size))), *dec.decode(None)]
                assert len(pics) == 1
                pic = pics[0]
                assert (pic.width, pic.height) == sizes[vf] and pic.format.name == fmt
                print(decoder, fmt, "OK")
            assert not frames.read(1)


if __name__ == "__main__":
    main(*sys.argv[1:])
