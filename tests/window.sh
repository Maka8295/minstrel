#!/bin/sh
# Drives the real window, drawn into memory: no screen, no sound device.
# Checks that labels sit in the middle of their boxes, that what was playing
# is there again after a restart, and the two faces of the window.
set -u
cd "$(dirname "$0")/.."
D=$(mktemp -d)
trap 'rm -r "$D"' EXIT
mkdir -p "$D/music/A" "$D/music/B" "$D/run" "$D/cfg"; chmod 700 "$D/run"
FONTS=${XDG_DATA_HOME:-$HOME/.local/share}
fail=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fail=1; }

for i in 1 2 3 4 5 6; do
	ffmpeg -v error -y -f lavfi -i "sine=f=$((200 + i * 50)):d=30:r=44100" -metadata title="Song $i" -metadata artist="Someone" \
		-metadata album="First" -metadata track="$i" "$D/music/A/$i.flac"
done
ffmpeg -v error -y -f lavfi -i "sine=d=30:r=44100" -metadata title="Elsewhere" -metadata artist="Zed" -metadata album="Second" "$D/music/B/b.flac"

run() { # script lines on stdin; $1: settings; the rest: arguments
	printf 'music_dir=%s\nwin_w=1219\nwin_h=697\n%b' "$D/music" "$1" > "$D/cfg/config"; shift
	cat > "$D/s"
	# (the data directory is only there for the fonts in it)
	env -u WAYLAND_DISPLAY -u DISPLAY HOME="$D" XDG_DATA_HOME="$FONTS" XDG_RUNTIME_DIR="$D/run" MINSTREL_CONFIG_DIR="$D/cfg" MINSTREL_DATA_DIR="$D/data" \
		SDL_VIDEODRIVER=dummy timeout 60 ./minstrel "$@" --script "$D/s"
}
field() { sed -n "s/^$1 //p" "$2" | sed -n "${3:-1}p"; }

# ---------- labels ----------
for scale in 1 1.5; do
	printf 'wait 1500\nshot %s\nquit\n' "$D/shot.png" | run "ui_scale=$scale\n" --output null
	ffmpeg -v error -y -i "$D/shot.png" -f rawvideo -pix_fmt rgb24 "$D/shot.rgb"
	if python3 - "$D/shot.rgb" "$scale" <<'PY'; then ok "labels are in the middle of their boxes at ${scale}x"; else bad "labels at ${scale}x"; fi
import sys
d = open(sys.argv[1], 'rb').read(); k = float(sys.argv[2]); W, H = 1219, 697
R = lambda v: int(v * k + 0.5)
def rows(x, y, w, h):
    """the box in pixels, and the rows inside it where something bright is drawn"""
    x0, x1, y0, y1 = R(x + 6), R(x + w - 3), R(y), R(y + h)
    back = max(d[((y0 + 3) * W + x1 - 4) * 3:((y0 + 3) * W + x1 - 4) * 3 + 3])
    lit = [r for r in range(y0 + R(3), y1 - R(3)) if any(max(d[(r * W + c) * 3:(r * W + c) * 3 + 3]) > back + 45 for c in range(x0, x1))]
    return lit[0] - y0, y1 - 1 - lit[-1]
w = W / k
search_w = 170 if w < 900 else 230
bad = 0
# "Shuffle" and "Search" have no letters below the line: as much above as below
for name, box in (('Shuffle', (w - 16 - 84, 88, 84, 26)), ('Search', (w - search_w - 54 + 26, 25, search_w - 26, 28))):
    above, below = rows(*box)
    if abs(above - below) > 1:
        print(f'  {name}: {above} above, {below} below'); bad = 1
sys.exit(bad)
PY
done

# ---------- what was playing ----------
# (the first row of the table is at y 162; the songs are sorted by artist)
run "shuffle=1\n" --output null > "$D/out1" <<X
wait 1200
dclick 600 210
wait 300
cmd seek 12
wait 700
cmd status
quit
X
if [ -f "$D/data/session" ] && [ "$(field title "$D/out1")" = "Song 3" ]; then :; else bad "session: nothing saved"; fi
expect=$(python3 - "$D/data/session" <<'PY'
import sys
L = open(sys.argv[1], encoding='utf-8').read().split('\n')
n = next(i for i, l in enumerate(L) if l.startswith('list ')); at = int(next(l for l in L if l.startswith('order ')).split()[1])
rows = [l.split(' ', 1) for l in L[n + 1:n + 1 + int(L[n].split()[1])]]
names = [r[1].rsplit('/', 1)[1] for r in rows]
print(' '.join('Elsewhere' if names[int(r[0])] == 'b.flac' else 'Song_' + names[int(r[0])][0] for r in rows[at + 1:at + 4]))
PY
)
run "shuffle=1\n" --output "file:$D/sound.raw" > "$D/out2" <<X
wait 1500
cmd status
quit
X
[ "$(field status "$D/out2")" = paused ] && [ "$(field title "$D/out2")" = "Song 3" ] && [ "$(field position "$D/out2")" = "$(field position "$D/out1")" ] \
	&& ok "the song comes back, paused, at the same second" || bad "session: $(tr '\n' ' ' < "$D/out2")"
[ ! -e "$D/sound.raw" ] && ok "the sound device is left alone until play is pressed" || bad "device opened while paused"
run "shuffle=1\n" --output null > "$D/out3" <<X
wait 1200
cmd play
wait 400
cmd status
cmd next
wait 300
cmd status
cmd next
wait 300
cmd status
cmd next
wait 300
cmd status
quit
X
got=$(sed -n 's/^title //p' "$D/out3" | tr ' ' '_' | tail -3 | tr '\n' ' ')
[ "$(field status "$D/out3")" = playing ] && [ "$got" = "$expect " ] \
	&& ok "the list goes on in the order it had" || bad "order: got $got, not $expect"

# a session that is damaged, or whose song is gone, is no reason to stumble
cp "$D/data/session" "$D/good"
n=0
for junk in '' 'minstrel-session 1' 'minstrel-session 1\ntrack /nowhere.flac\nposition 5\norder 0\nlist 1\n0 /nowhere.flac\n' \
	"minstrel-session 1\ntrack $D/music/A/1.flac\nposition 99999999\norder 77\nlist 3\n0 $D/music/A/1.flac\n7 x\n" \
	"minstrel-session 1\ntrack $D/music/A/1.flac\norder -4\nlist 2\n1 $D/music/A/1.flac\n0 $D/music/A/2.flac\nqueue\nqueue /none\n" 'garbage\nlist 100000\n'; do
	printf '%b' "$junk" > "$D/data/session"
	printf 'wait 900\ncmd play\nwait 300\ncmd next\nwait 200\ncmd status\nquit\n' | run "" --output null > "$D/out4" || n=$((n + 1))
	[ "$(field status "$D/out4")" = playing ] || n=$((n + 1))
done
[ $n = 0 ] && ok "damaged sessions are shrugged off" || bad "damaged session ($n)"
printf 'minstrel-session 1\ntrack /mnt/away/x.flac\nposition 5\norder 0\n' > "$D/data/session"
printf 'wait 900\nquit\n' | run "" --output null
grep -q /mnt/away/x.flac "$D/data/session" && ok "a song on an absent drive is not forgotten" || bad "absent drive"

# ---------- the two faces ----------
cp "$D/good" "$D/data/session"
run "" --output null > "$D/out5" <<X
wait 900
cmd simple
wait 300
cmd status
key ctrl+m
wait 200
cmd status
key ctrl+m
wait 200
key ctrl+2
wait 200
cmd status
key ctrl+m
wait 200
quit
X
[ "$(sed -n 's/^simple //p' "$D/out5" | tr '\n' ' ')" = "1 0 0 " ] && grep -q '^simple=1' "$D/cfg/config" \
	&& ok "the simple player and the library trade places" || bad "faces: $(sed -n 's/^simple //p' "$D/out5" | tr '\n' ' ')"

# ---------- a playlist in the simple player ----------
# two songs of one album, three of another, one of a third, two more of the first
mkdir -p "$D/music/C" "$D/data/playlists"
for i in 1 2 3; do
	ffmpeg -v error -y -f lavfi -i "sine=f=$((500 + i * 50)):d=30:r=44100" -metadata title="Third $i" -metadata artist="Else" \
		-metadata album="Third" -metadata track="$i" "$D/music/C/$i.flac"
done
{ echo "#EXTM3U"; for f in A/1 A/2 C/1 C/2 C/3 B/b A/5 A/6; do echo "$D/music/$f.flac"; done; } > "$D/data/playlists/Mix.m3u8"
unlink "$D/data/session"
where() { # the song, the list and the place in it, for each "cmd status"
	awk '/^title /{t=substr($0,7)} /^list /{l=substr($0,6)} /^place /{p=$2} /^songs /{printf "%s@%s:%s/%s ", t, l, p, $2}' "$1" | tr -s ' ' | sed 's/Song /S/g; s/Third /T/g; s/Elsewhere/E/g'
}
# the menu is at 14,46 as long as nothing was played; its rows are 24 high.
# With a playlist the list begins at y 286: headings are 44 high, with a gap
# of 18 above all but the first, songs 24
run "simple=1\n" --output null > "$D/out6" <<X
wait 1200
click 40 29
wait 100
click 60 143
wait 500
cmd status
cmd next
wait 200
cmd status
key ctrl+p
wait 200
dclick 900 476
wait 300
cmd status
key ctrl+p
wait 200
dclick 900 346
wait 300
cmd status
key ctrl+p
wait 200
dclick 900 420
wait 300
cmd status
key down
key down
key return
wait 300
cmd status
quit
X
got=$(where "$D/out6")
[ "$got" = "S1@Mix:1/8 S2@Mix:2/8 T2@Mix:4/8 T3@Mix:5/8 T1@Mix:3/8 T3@Mix:5/8 " ] \
	&& ok "any song of a playlist can be picked, and the playlist goes on" || bad "picking from a playlist: $got"
# (the song menu is too tall for the room below the pointer and moves up: its
# second row, "Play Just This Album", is at y 266)
run "simple=1\nsimple_list=1\n" --output null > "$D/out7" <<X
wait 1200
cmd status
cmd play
cmd shuffle
wait 200
dclick 900 342
wait 300
cmd status
cmd prev
wait 300
cmd status
cmd shuffle
wait 100
rclick 900 366
wait 100
click 940 266
wait 300
cmd status
cmd next
wait 200
cmd status
quit
X
got=$(where "$D/out7")
[ "$got" = "T3@Mix:5/8 S1@Mix:2/8 T3@Mix:1/8 S2@First:2/6 S3@First:3/6 " ] \
	&& ok "shuffled, \"previous\" leads back; an album can be played on its own" || bad "shuffle and album: $got"
# saved by a version that did not keep the name
cp "$D/good" "$D/data/session"
{ printf 'minstrel-session 1\ntrack %s\nposition 3000\norder 3\nlist 8\n' "$D/music/C/2.flac"; i=0
  for f in A/1 A/2 C/1 C/2 C/3 B/b A/5 A/6; do echo "$i $D/music/$f.flac"; i=$((i + 1)); done; } > "$D/data/session"
printf 'wait 900\ncmd status\nquit\n' | run "simple=1\n" --output null > "$D/out8"
printf 'wait 900\ncmd status\nquit\n' | run "simple=1\n" --output null > "$D/out9"
[ "$(where "$D/out8")$(where "$D/out9")" = "T2@Mix:4/8 T2@Mix:4/8 " ] && grep -q '^name Mix$' "$D/data/session" \
	&& ok "the playlist keeps its name over a restart" || bad "name: $(where "$D/out8")$(where "$D/out9")"
exit $fail
