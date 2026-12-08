#!/bin/bash
# Install gui/firefox-user.js into the phone's Firefox profile and gui/lumia-firefox as
# /usr/local/bin/firefox. Usage: bash gui/install-firefox-prefs.sh [host]
# Firefox reads user.js at start: restart Firefox afterwards.
set -e
HOST=${1:-192.168.0.139}
DIR=$(cd "$(dirname "$0")" && pwd)
tr -d '\r' < "$DIR/firefox-user.js" | ssh root@$HOST '
	set -e
	P=$(ls -d /root/.mozilla/firefox/*.default-release | head -1)
	[ -f "$P/user.js.pre-mem" ] || cp "$P/user.js" "$P/user.js.pre-mem"
	cat > "$P/user.js"
	echo "user.js -> $P"'
tr -d '\r' < "$DIR/lumia-firefox" | ssh root@$HOST '
	set -e
	[ -f /root/lumia-firefox.pre-oom ] || cp /usr/local/bin/firefox /root/lumia-firefox.pre-oom
	cat > /usr/local/bin/firefox.new && chmod 755 /usr/local/bin/firefox.new
	mv /usr/local/bin/firefox.new /usr/local/bin/firefox
	sync
	echo "wrapper -> /usr/local/bin/firefox"'
