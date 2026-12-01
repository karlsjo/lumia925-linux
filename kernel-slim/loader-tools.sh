#!/bin/bash
set -e
command -v osslsigncode >/dev/null || apt-get install -y -qq osslsigncode >/dev/null
mkdir -p /opt && cd /opt
V=20260922
if [ ! -x /opt/llvm-mingw/bin/clang ]; then
    f=llvm-mingw-$V-msvcrt-ubuntu-22.04-x86_64.tar.xz
    curl -fsSL -o /tmp/$f https://github.com/mstorsjo/llvm-mingw/releases/download/$V/$f
    tar -xJf /tmp/$f -C /opt && mv /opt/llvm-mingw-$V-msvcrt-ubuntu-22.04-x86_64 /opt/llvm-mingw && rm /tmp/$f
fi
/opt/llvm-mingw/bin/clang --version | head -1; osslsigncode --version | head -1
