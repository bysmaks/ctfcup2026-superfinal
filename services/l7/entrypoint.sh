#!/bin/sh
set -e

python3 -m http.server 8000 --bind 127.0.0.1 --directory /srv/www >/dev/null 2>&1 &

exec /usr/local/bin/controllerd
