#!/bin/sh
# Scans a generated folder with the real program (no window, no sound) and
# checks how cue sheets are applied.
set -u
cd "$(dirname "$0")/.."
D=$(mktemp -d)
trap 'rm -r "$D"' EXIT
M="$D/music"; mkdir -p "$M/album" "$M/song" "$M/lp" "$D/run"; chmod 700 "$D/run"
fail=0
ffmpeg -v error -y -f lavfi -i "sine=d=30:r=44100" "$M/album/a.flac"
printf 'TITLE "Whole"\nFILE "a.wav" WAVE\n TRACK 01 AUDIO\n  INDEX 01 00:00:00\n TRACK 02 AUDIO\n  INDEX 00 00:09:00\n  INDEX 01 00:10:00\n' > "$M/album/a.cue"
# one song that carries the sheet of its whole album in a tag
CUE=$(printf 'FILE "x.wav" WAVE\n TRACK 01 AUDIO\n  INDEX 01 00:00:00\n TRACK 02 AUDIO\n  INDEX 01 05:00:00\n')
ffmpeg -v error -y -f lavfi -i "sine=d=12:r=44100" -metadata title="Just One" -metadata CUESHEET="$CUE" "$M/song/s.flac"
# a sheet whose times start over: the first two are another record's
ffmpeg -v error -y -f lavfi -i "sine=d=20:r=44100" "$M/lp/b.flac"
printf 'FILE "b.flac" WAVE\n TRACK 01 AUDIO\n  INDEX 01 00:00:00\n TRACK 02 AUDIO\n  INDEX 01 09:00:00\n TRACK 03 AUDIO\n  INDEX 01 00:00:00\n TRACK 04 AUDIO\n  INDEX 01 00:08:00\n' > "$M/lp/b.cue"
# a name that begins with dots is not a hidden file
ffmpeg -v error -y -f lavfi -i "sine=d=5:r=44100" "$M/...And Oceans.flac"
ffmpeg -v error -y -f lavfi -i "sine=d=5:r=44100" "$M/.hidden.flac"
# cue sheets in Windows-1252 and in Shift-JIS, neither of which says so
mkdir -p "$M/west" "$M/east"
ffmpeg -v error -y -f lavfi -i "sine=d=9:r=44100" "$M/west/w.flac"; cp "$M/west/w.flac" "$M/east/e.flac"
printf 'TITLE "Livets tr\344dg\345rd"\nFILE "w.flac" WAVE\n TRACK 01 AUDIO\n  TITLE "Life\222s \326verture"\n  INDEX 01 00:00:00\n TRACK 02 AUDIO\n  TITLE "s\345lipsism"\n  INDEX 01 00:04:00\n' > "$M/west/w.cue"
printf 'TITLE "\203h\203\211\203S\203\223"\nFILE "e.flac" WAVE\n TRACK 01 AUDIO\n  TITLE "\217\230\217\315"\n  INDEX 01 00:00:00\n TRACK 02 AUDIO\n  TITLE "SOULS \207V"\n  INDEX 01 00:04:00\n' > "$M/east/e.cue"
mkdir -p "$D/cfg"; printf 'music_dir=%s\n' "$M" > "$D/cfg/config"
printf 'wait 2500\nquit\n' > "$D/s"
env -u WAYLAND_DISPLAY -u DISPLAY HOME="$D" XDG_RUNTIME_DIR="$D/run" MINSTREL_CONFIG_DIR="$D/cfg" MINSTREL_DATA_DIR="$D/data" \
	SDL_VIDEODRIVER=dummy timeout 30 ./minstrel --output null --script "$D/s"
got=$(python3 - "$D/data/library" <<'PY'
import sys
r = [l.rstrip('\n').split('\x1f') for l in open(sys.argv[1], encoding='utf-8')][1:]
print(' '.join(sorted('%s:%s:%s' % (x[1].split('/')[-1].replace(' ', '_'), x[9], round(int(x[14]) / 1000)) for x in r)))
PY
)
want="...And_Oceans.flac:0:5 a.flac:1:10 a.flac:2:20 b.flac:3:8 b.flac:4:12 e.flac:1:4 e.flac:2:5 s.flac:0:12 w.flac:1:4 w.flac:2:5"
names=$(python3 -c "
import sys
r = [l.rstrip('\\n').split('\\x1f') for l in open(sys.argv[1], encoding='utf-8')][1:]
print(' | '.join(sorted(x[4] + '/' + x[2] for x in r if x[1][-6:] in ('w.flac', 'e.flac'))))" "$D/data/library")
if [ "$names" = "Livets trädgård/Life’s Överture | Livets trädgård/sålipsism | ドラゴン/SOULS Ⅲ | ドラゴン/序章" ]; then
	echo "ok   cue sheets are read in the encoding they were written in"
else
	echo "FAIL encodings: $names"; fail=1
fi
# another folder: the old songs leave, except one a playlist uses
mkdir -p "$D/other" && cp "$M/song/s.flac" "$D/other/new.flac"
printf '%s\n' "$M/album/a.flac	02" > "$D/pl"; printf '%b' "$(cat "$D/pl")\n" > "$D/data/playlists/Keep.m3u8"
sed -i "s#^music_dir=.*#music_dir=$D/other#" "$D/cfg/config"
env -u WAYLAND_DISPLAY -u DISPLAY HOME="$D" XDG_RUNTIME_DIR="$D/run" MINSTREL_CONFIG_DIR="$D/cfg" MINSTREL_DATA_DIR="$D/data" \
	SDL_VIDEODRIVER=dummy timeout 30 ./minstrel --output null --script "$D/s"
here=$(python3 -c "
import sys
r = [l.rstrip('\n').split('\x1f') for l in open(sys.argv[1], encoding='utf-8')][1:]
print(' '.join(sorted({x[1].split('/')[-1] for x in r if x[30] == '0'})))" "$D/data/library")
if [ "$here" = "a.flac new.flac" ]; then echo "ok   changing the folder keeps only what playlists use"; else echo "FAIL folder change: $here"; fail=1; fi
if [ "$got" = "$want" ]; then echo "ok   cue sheets cut only the files they fit"; else echo "FAIL cue sheets: $got"; fail=1; fi
exit $fail
