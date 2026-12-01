#!/bin/bash
# diffcfg.sh [regex] -> symbols that are =y/=m in the old config but not in the slim one (optionally filtered)
old=/root/build/linux-7.3/.config; new=/root/build-slim/.config
grep -E '^CONFIG_[A-Z0-9_]+=(y|m)' $old | cut -d= -f1 | sort > /tmp/old.syms
grep -E '^CONFIG_[A-Z0-9_]+=(y|m)' $new | cut -d= -f1 | sort > /tmp/new.syms
comm -23 /tmp/old.syms /tmp/new.syms > /tmp/lost.syms
echo "lost: $(wc -l < /tmp/lost.syms)"
if [ -n "$1" ]; then grep -E "$(cat $1)" /tmp/lost.syms | sed 's/CONFIG_//' | tr '\n' ' '; echo; fi
# y -> m changes (would break boot if a boot-critical driver became a module)
join <(grep -E '^CONFIG_[A-Z0-9_]+=y' $old | sort) <(grep -E '^CONFIG_[A-Z0-9_]+=m' $new | sed 's/=m/=y/' | sort) | sed 's/^/y->m: /'
