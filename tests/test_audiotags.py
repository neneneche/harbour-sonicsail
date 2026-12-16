"""Round-trip generated audio through the C++ writers and independent readers."""

import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from test_hlssegments import assemble_hls


def run(*args):
    return subprocess.check_output(args)


def ffmpeg(*args):
    return run("ffmpeg", "-v", "error", "-nostdin", *args)


def verify(path, jpeg):
    info = json.loads(run("ffprobe", "-v", "error", "-show_format", "-show_streams",
                          "-of", "json", path))
    tags = info["format"]["tags"]
    for key, value in {
        "title": "Sail ä", "artist": "Test artist", "album_artist": "Test album artist",
        "album": "Test album", "genre": "Test genre", "date": "2026-01-02",
        "track": "7", "comment": "https://soundcloud.com/example/track",
    }.items():
        assert tags[key] == value, (key, tags)
    assert 0.9 < float(info["format"]["duration"]) < 1.1, info["format"]
    art = next(s for s in info["streams"] if s["disposition"]["attached_pic"])
    assert art["codec_name"] == "mjpeg", art
    assert ffmpeg("-i", path, "-map", f"0:{art['index']}", "-c", "copy", "-f", "mjpeg",
                  "pipe:1") == jpeg.read_bytes()


def audio(path):
    return ffmpeg("-i", path, "-map", "0:a:0", "-f", "s16le", "pipe:1")


def offset_tables(data):
    def walk(start, end):
        while start < end:
            size, kind = struct.unpack_from(">I4s", data, start)
            assert size >= 8 and start + size <= end
            if kind in (b"moov", b"trak", b"mdia", b"minf", b"stbl"):
                yield from walk(start + 8, start + size)
            if kind in (b"stco", b"co64"):
                count, = struct.unpack_from(">I", data, start + 12)
                yield struct.unpack_from(f">{count}{'I' if kind == b'stco' else 'Q'}",
                                         data, start + 16)
            start += size
    return list(walk(0, len(data)))


def with_co64(data):
    """Widen the chunk table in a fixture with moov after the media."""
    def walk(start, end):
        output = bytearray()
        while start < end:
            size, kind = struct.unpack_from(">I4s", data, start)
            payload = data[start + 8:start + size]
            if kind in (b"moov", b"trak", b"mdia", b"minf", b"stbl"):
                payload = walk(start + 8, start + size)
            elif kind == b"stco":
                count, = struct.unpack_from(">I", payload, 4)
                offsets = struct.unpack_from(f">{count}I", payload, 8)
                payload = payload[:8] + struct.pack(f">{count}Q", *offsets)
                kind = b"co64"
            output.extend(struct.pack(">I4s", len(payload) + 8, kind) + payload)
            start += size
        return bytes(output)
    return walk(0, len(data))


def main(writer, assembler):
    def tag(path):
        run(writer, path, jpeg)

    def unchanged_on_failure(path, data):
        path.write_bytes(data)
        assert subprocess.call([writer, path, jpeg]) != 0
        assert path.read_bytes() == data

    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        jpeg = root / "cover.jpg"
        rgb = root / "cover.rgb"
        rgb.write_bytes(b"\0\0\xff" * (32 * 32))
        ffmpeg("-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", "32x32",
               "-i", rgb, "-frames:v", "1", "-threads", "1", jpeg)
        samples = root / "tone.pcm"
        samples.write_bytes(b"".join(struct.pack("<h", int(4000 * math.sin(i * 2 * math.pi / 100)))
                                     for i in range(44100)))
        src = ("-f", "s16le", "-ar", "44100", "-ac", "1", "-i", samples)
        for name, options in (
            ("fast-start.m4a", ("-movflags", "+faststart")),
            ("moov-last.m4a", ()),
            ("co64.m4a", ()),
            ("track.mp3", ()),
            ("track.mp4", ("-movflags", "+empty_moov+frag_keyframe+default_base_moof+skip_trailer")),
        ):
            path = root / name
            if path.suffix == ".mp3":
                # MPEG-1 Layer III, 128 kb/s at 44.1 kHz; zero side info/data is silence.
                frame = bytes.fromhex("fffb90c4") + bytes(413)
                path.write_bytes(b"ID3\x04\0\0" + bytes(4) + frame * 40)
            else:
                ffmpeg(*src, *options, path)
            original = path.read_bytes()
            if name == "co64.m4a":
                original = with_co64(original)
                path.write_bytes(original)
            pcm = audio(path)
            assert pcm
            tag(path)
            verify(path, jpeg)
            assert audio(path) == pcm, name
            if path.suffix == ".m4a":
                offsets = offset_tables(original)
                assert offsets and offsets[0]
                tagged = path.read_bytes()
                assert offset_tables(tagged) == offsets
                for offset in offsets[0]:
                    assert original[offset:offset + 16] == tagged[offset:offset + 16]
            tag(path)
            verify(path, jpeg)
            assert audio(path) == pcm, name
            if name == "track.mp4":
                # Simulate an old HLS download without its initialization segment.
                moof = original.index(b"moof") - 4
                unchanged_on_failure(root / "no-init.m4a", original[moof:])
                tfhd = original.index(b"tfhd")
                absolute = bytearray(original)
                absolute[tfhd + 7] |= 1  # base-data-offset-present
                unchanged_on_failure(root / "absolute.m4a", absolute)
        hls = assemble_hls(assembler, root, src)
        assert hls.read_bytes()[4:8] == b"ftyp"
        pcm = audio(hls)
        assert pcm
        tag(hls)
        verify(hls, jpeg)
        assert audio(hls) == pcm
        unchanged_on_failure(root / "bad.m4a", b"\x00\x00\x00\x30ftypbad")
        unchanged_on_failure(root / "ogg.mp3", b"OggS" + bytes(32))
    print("AudioTags: MP4 and MP3 tags, JPEG, offsets, PCM and fallback verified")


if __name__ == "__main__":
    if len(sys.argv) != 3 or not all(shutil.which(x) for x in ("ffmpeg", "ffprobe")):
        sys.exit("usage: python3 test_audiotags.py /path/to/audiotags-test /path/to/hlssegments-test (requires ffmpeg and ffprobe)")
    main(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()))
