#!/usr/bin/python3
# Overview of a Windows (ARM) driver: sections, imports, exports and interesting strings.
import re, sys, pefile

p = pefile.PE(sys.argv[1])
print("machine 0x%x imagebase 0x%x entry 0x%x" % (p.FILE_HEADER.Machine, p.OPTIONAL_HEADER.ImageBase,
                                                p.OPTIONAL_HEADER.AddressOfEntryPoint))
for s in p.sections:
    print("  %-8s va 0x%06x size 0x%06x" % (s.Name.rstrip(b"\0").decode(), s.VirtualAddress, s.Misc_VirtualSize))
if hasattr(p, "DIRECTORY_ENTRY_IMPORT"):
    for d in p.DIRECTORY_ENTRY_IMPORT:
        names = [i.name.decode() if i.name else "#%d" % i.ordinal for i in d.imports]
        print("import %s: %s" % (d.dll.decode(), ", ".join(names)))
if hasattr(p, "DIRECTORY_ENTRY_EXPORT"):
    print("exports:", ", ".join((e.name or b"#%d" % e.ordinal).decode() for e in p.DIRECTORY_ENTRY_EXPORT.symbols))
data = open(sys.argv[1], "rb").read()
pat = sys.argv[2] if len(sys.argv) > 2 else r"(?i)apr|afe|asm|adm|slim|port|session|svc|q6|copp|route|open|token"
seen = set()
for m in re.finditer(rb"[\x20-\x7e]{6,}", data):
    s = m.group().decode()
    if re.search(pat, s) and s not in seen:
        seen.add(s); print("str 0x%06x %s" % (m.start(), s))
for m in re.finditer(rb"(?:[\x20-\x7e]\x00){6,}", data):
    s = m.group().decode("utf-16-le")
    if re.search(pat, s) and s not in seen:
        seen.add(s); print("wstr 0x%06x %s" % (m.start(), s))
