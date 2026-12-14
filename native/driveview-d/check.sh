#!/bin/sh
# mgu-deploy "check": yt-dlp loads from ytdlp.pyz in mgu-python and the car's own Node 8 (/usr/bin/node, as the
# service) loads the JPEG decoder; offline on purpose. jap-node22 is never required (0.1.16: thumbs on it when the car
# has it, else on Node 8, so Node 8 is what has to work).
set -eu
d=$(cd "$(dirname "$0")" && pwd)
/var/opt/mgu-python/current/bin/python3 -I -c "import sys;sys.path.insert(0,'$d/ytdlp.pyz');import yt_dlp,yt_dlp_ejs"
exec /usr/bin/node -e "require('$d/vendor/jpeg-js/decoder.js');require('$d/thumb.js')"
