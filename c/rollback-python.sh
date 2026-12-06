#!/bin/sh
# Run ON THE PHONE to go back to the Python versions saved when the C programs were installed
# (/usr/local/lib/lumia-py). Then reboot (or restart the daemons / X).
#   sh rollback-python.sh            all
#   sh rollback-python.sh lumia-wifi lumia-touchd ...
B=/usr/local/lib/lumia-py
[ $# -gt 0 ] || set -- $(ls $B)
for p in "$@"; do
    [ -e $B/$p ] && cp $B/$p /usr/local/bin/$p.new && chmod 755 /usr/local/bin/$p.new && mv /usr/local/bin/$p.new /usr/local/bin/$p && echo "restored $p"
done
