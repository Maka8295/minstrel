#!/bin/sh
# Plays generated files through the real player into a file and compares
# the bytes.  Nothing here opens a sound device.
set -u
cd "$(dirname "$0")/.."
T="timeout 60 build/engine_test"
D=$(mktemp -d)
trap 'rm -r "$D"' EXIT
fail=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fail=1; }

ffmpeg -v error -y -f lavfi -i "anoisesrc=d=3:c=pink:r=44100:a=0.5" -ac 2 -sample_fmt s16 "$D/n16.flac"
ffmpeg -v error -y -f lavfi -i "anoisesrc=d=2:c=white:r=96000:a=0.5" -ac 2 -sample_fmt s32 -bits_per_raw_sample 24 "$D/n24.flac"
ffmpeg -v error -y -f lavfi -i "sine=f=1000:d=2:r=44100" -ac 2 -b:a 192k "$D/s.mp3"
ffmpeg -v error -y -i "$D/n16.flac" -f s16le "$D/ref16.raw"
ffmpeg -v error -y -i "$D/n24.flac" -f s24le "$D/ref24.raw"
ffmpeg -v error -y -i "$D/n16.flac" -af atrim=end_sample=60000 "$D/p1.flac"
ffmpeg -v error -y -i "$D/n16.flac" -af atrim=start_sample=60000 "$D/p2.flac"

TEST_BITS=16 $T "$D/a.raw" "$D/n16.flac" >/dev/null && cmp -s "$D/a.raw" "$D/ref16.raw" \
	&& ok "16-bit FLAC reaches the device unchanged" || bad "16-bit bit-perfect"
TEST_BITS=24 $T "$D/b.raw" "$D/n24.flac" >/dev/null && cmp -s "$D/b.raw" "$D/ref24.raw" \
	&& ok "24-bit 96 kHz FLAC reaches the device unchanged" || bad "24-bit bit-perfect"
TEST_BITS=16 $T "$D/c.raw" "$D/p1.flac" "$D/p2.flac" >/dev/null && cmp -s "$D/c.raw" "$D/ref16.raw" \
	&& ok "two files play without a gap or a lost sample" || bad "gapless"
TEST_BITS=16 $T "$D/d.raw" "$D/n16.flac#0-75" "$D/n16.flac#75-150" "$D/n16.flac#150-0" >/dev/null \
	&& cmp -s "$D/d.raw" "$D/ref16.raw" && ok "cue sections join exactly" || bad "cue sections"
TEST_BITS=32 $T "$D/e.raw" "$D/n16.flac" >/dev/null && python3 - "$D/e.raw" "$D/ref16.raw" <<'PY' \
	&& ok "16-bit samples widen to 32 bits exactly" || bad "widening"
import sys, array
a = array.array('i', open(sys.argv[1], 'rb').read())
b = array.array('h', open(sys.argv[2], 'rb').read())
sys.exit(0 if len(a) == len(b) and all(x == y << 16 for x, y in zip(a, b)) else 1)
PY
TEST_BITS=16 TEST_SEEK=1000 $T "$D/f.raw" "$D/n16.flac" >/dev/null && python3 - "$D/f.raw" "$D/ref16.raw" <<'PY' \
	&& ok "seeking lands on the exact sample" || bad "seek"
import sys
a = open(sys.argv[1], 'rb').read(); b = open(sys.argv[2], 'rb').read()
sys.exit(0 if a == b[44100 * 4:] else 1)
PY
MINSTREL_TEST_RATE=48000 TEST_BITS=16 $T "$D/g.raw" "$D/n16.flac" >/dev/null
n=$(($(stat -c %s "$D/g.raw") / 4))
[ "$n" -gt 143900 ] && [ "$n" -lt 144100 ] && ok "a 48 kHz-only device gets resampled audio ($n frames)" || bad "resampling ($n frames)"
TEST_BITS=16 TEST_VOLUME=0.5 $T "$D/h.raw" "$D/n16.flac" >/dev/null
cmp -s "$D/h.raw" "$D/ref16.raw" && bad "volume had no effect" || ok "lowering the volume changes the samples"
TEST_BITS=16 $T "$D/i.raw" "$D/s.mp3" >/dev/null
n=$(($(stat -c %s "$D/i.raw") / 4))
[ "$n" -gt 88000 ] && [ "$n" -lt 90500 ] && ok "MP3 decodes ($n frames)" || bad "mp3 ($n frames)"
# a lossless song straight after a lossy one at the same rate, and the other
# way round: each is handled by what it is, not by what came before it
TEST_BITS=16 $T "$D/j.raw" "$D/s.mp3" "$D/n16.flac" >/dev/null && python3 - "$D/j.raw" "$D/ref16.raw" <<'PY' \
	&& ok "a FLAC after an MP3 is still untouched" || bad "FLAC after MP3"
import sys
a = open(sys.argv[1], 'rb').read(); b = open(sys.argv[2], 'rb').read()
sys.exit(0 if a.endswith(b) else 1)
PY
cat "$D/ref16.raw" "$D/i.raw" > "$D/both.raw"
TEST_BITS=16 $T "$D/k.raw" "$D/n16.flac" "$D/s.mp3" >/dev/null && cmp -s "$D/k.raw" "$D/both.raw" \
	&& ok "an MP3 after a FLAC sounds the same as on its own" || bad "MP3 after FLAC"
exit $fail
