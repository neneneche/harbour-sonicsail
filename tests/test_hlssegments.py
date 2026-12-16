"""Verify download ordering with a real fragmented MP4 HLS fixture."""

import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def assemble_hls(assembler, root, source):
    playlist = root / "track.m3u8"
    out = root / "from-hls.m4a"
    subprocess.check_call(["ffmpeg", "-v", "error", "-nostdin", *source, "-f", "hls",
                           "-hls_segment_type", "fmp4", "-hls_time", "0.25", playlist])
    run = lambda: subprocess.check_call([assembler, playlist, out])
    run()
    expected = (root / "init.mp4").read_bytes() + b"".join(
        (root / entry).read_bytes() for entry in playlist.read_text().splitlines()
        if entry.endswith(".m4s"))
    assert out.read_bytes() == expected
    # A repeated reference must not insert the same initialization segment twice.
    original = playlist.read_text()
    entries = original.splitlines()
    last_segment = max(i for i, line in enumerate(entries) if line.endswith(".m4s"))
    entries.insert(last_segment, next(line for line in entries if line.startswith("#EXT-X-MAP:")))
    playlist.write_text("\n".join(entries))
    run()
    assert out.read_bytes() == expected

    for bad_map in ('#EXT-X-MAP:URI="init.mp4",BYTERANGE="40@0"',
                    '#EXT-X-MAP:URI="other.mp4"'):
        playlist.write_text(original.replace("#EXT-X-ENDLIST", bad_map + "\n#EXT-X-ENDLIST"))
        assert subprocess.call([assembler, playlist, out]) != 0
        assert out.read_bytes() == expected
    return out


def main(assembler):
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        samples = root / "samples.pcm"
        samples.write_bytes(struct.pack("<h", 0) * 44100)
        out = assemble_hls(assembler, root, ("-f", "s16le", "-ar", "44100", "-i", samples))
        assert out.read_bytes()[4:8] == b"ftyp"
        probe = json.loads(subprocess.check_output(["ffprobe", "-v", "error", "-show_format",
                                                   "-show_streams", "-of", "json", out]))
        assert probe["streams"][0]["codec_name"] == "aac"
        assert 0.9 < float(probe["format"]["duration"]) < 1.1
        subprocess.check_call(["ffmpeg", "-v", "error", "-i", out, "-f", "null", "-"])
    print("HLS: init segment, media ordering, duration and AAC decode verified")


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()))
