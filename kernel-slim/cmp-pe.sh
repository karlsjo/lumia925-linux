for f in /mnt/c/Users/karls/Lumia925/kernel-slim/LL11-old.efi /mnt/c/Users/karls/Lumia925/kernel-slim/LL11-925.efi; do
  echo "== $f"; /opt/llvm-mingw/bin/llvm-readobj --file-headers $f | grep -E "Machine|Characteristics|Subsystem|SubsystemVersion|OperatingSystemVersion|DLLCharacteristics|ImageBase|AddressOfEntryPoint" | tr -s ' ' | tr '\n' ';'; echo
  /opt/llvm-mingw/bin/llvm-readobj --coff-basereloc $f | grep -oE "Type: [A-Z]+" | sort | uniq -c | tr '\n' ' '; echo
done
