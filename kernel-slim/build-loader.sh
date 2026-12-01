#!/bin/bash
# Build LL11.efi in WSL from the Windows checkout (CRLF stripped) -> kernel-slim/LL11-925.efi
# LOADER_CFLAGS is passed through (e.g. -DVERBOSE for the debug build -> kernel-slim/LL11-925-verbose.efi).
set -e
# keep the self-signed key between builds (build.sh creates sign/ on first run)
mkdir -p /root/loader-sign; rm -rf /root/loader; mkdir -p /root/loader; ln -s /root/loader-sign /root/loader/sign
for f in build.sh loader.c; do tr -d '\r' < /mnt/c/Users/karls/Lumia925/src/lumia822-linux/loader/$f > /root/loader/$f; done
cd /root/loader
LLVM_MINGW=/opt/llvm-mingw LOADER_CFLAGS="${LOADER_CFLAGS:-}" bash build.sh /root/loader/LL11.efi 2>&1 | grep -vE '^[.+*-]+$'
strings -el LL11.efi | grep -i "LinuxLoader for"
case "${LOADER_CFLAGS:-}" in *VERBOSE*) n=LL11-925-verbose.efi;; *) n=LL11-925.efi;; esac
cp LL11.efi /mnt/c/Users/karls/Lumia925/kernel-slim/$n; ls -l /mnt/c/Users/karls/Lumia925/kernel-slim/$n
