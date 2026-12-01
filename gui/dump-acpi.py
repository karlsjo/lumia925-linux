#!/usr/bin/env python3
"""Read-only dump of the UEFI-provided ACPI tables via /dev/mem (mmap, PROT_READ).

    dump-acpi.py <RSDP address, from dmesg "efi: ... ACPI 2.0=0x..."> [outdir]

On ARM, read() on /dev/mem only covers System RAM; the ACPI tables live in a reserved
region above it, so they must be mapped. Writes <SIG>.dat files (DSDT.dat, SSDTn.dat, ...).
"""
import mmap, os, struct, sys

PAGE = mmap.PAGESIZE


def read_phys(fd, addr, length):
    base = addr & ~(PAGE - 1)
    off = addr - base
    size = (off + length + PAGE - 1) & ~(PAGE - 1)
    m = mmap.mmap(fd, size, mmap.MAP_SHARED, mmap.PROT_READ, offset=base)
    try:
        return bytes(m[off:off + length])
    finally:
        m.close()


def table(fd, addr):
    hdr = read_phys(fd, addr, 36)
    sig, length = hdr[:4].decode("ascii", "replace"), struct.unpack_from("<I", hdr, 4)[0]
    if length < 36 or length > 4 * 1024 * 1024:
        raise ValueError(f"implausible table at {addr:#x}: {sig!r} len {length}")
    return sig, read_phys(fd, addr, length)


def main():
    rsdp_addr = int(sys.argv[1], 0)
    out = sys.argv[2] if len(sys.argv) > 2 else "/root/acpi"
    os.makedirs(out, exist_ok=True)
    fd = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
    try:
        rsdp = read_phys(fd, rsdp_addr, 36)
        if rsdp[:8] != b"RSD PTR ":
            sys.exit(f"no RSDP signature at {rsdp_addr:#x}: {rsdp[:8]!r}")
        rev = rsdp[15]
        root, width = (struct.unpack_from("<Q", rsdp, 24)[0], 8) if rev >= 2 else (0, 4)
        if not root:
            root, width = struct.unpack_from("<I", rsdp, 16)[0], 4
        print(f"RSDP rev {rev} OEM {rsdp[9:15].decode(errors='replace')!r}")
        sig, data = table(fd, root)
        open(os.path.join(out, sig + ".dat"), "wb").write(data)
        print(f"{sig} @ {root:#x} len {len(data)}")
        fmt = "<Q" if width == 8 else "<I"
        seen = {}
        for i in range((len(data) - 36) // width):
            addr = struct.unpack_from(fmt, data, 36 + i * width)[0]
            s, t = table(fd, addr)
            name = s if s not in seen else f"{s}{i}"
            seen[s] = True
            open(os.path.join(out, name + ".dat"), "wb").write(t)
            print(f"{s} @ {addr:#x} len {len(t)} -> {name}.dat  OEM {t[10:16].decode(errors='replace')!r} {t[16:24].decode(errors='replace')!r}")
            if s == "FACP":
                dsdt = struct.unpack_from("<I", t, 40)[0]
                if len(t) >= 148:
                    x = struct.unpack_from("<Q", t, 140)[0]
                    dsdt = x or dsdt
                ds, dd = table(fd, dsdt)
                open(os.path.join(out, "DSDT.dat"), "wb").write(dd)
                print(f"{ds} @ {dsdt:#x} len {len(dd)} -> DSDT.dat")
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
