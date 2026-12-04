#!/usr/bin/env python3
"""Gera executaveis PE32 minimos para testar o WinVM (sem precisar de MinGW).

Uso: mkpe.py --asm prog.asm --out prog.exe [--import dll:func ...]
                 [--base 0x400000] [--no-reloc] [--subsystem 3]

O assembly (NASM, sintaxe Intel, `bits 32`) recebe `org` automatico e as
constantes `IAT_<func>` com o endereco virtual da entrada da IAT de cada
funcao importada (use: call [IAT_ExitProcess]). A secao .data comeca em
DATA (rotulo `data_start`).
"""
import argparse, os, struct, subprocess, sys, tempfile

def align(v, a):
    return (v + a - 1) // a * a

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--asm", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--import", dest="imports", action="append", default=[])
    ap.add_argument("--base", default="0x400000")
    ap.add_argument("--subsystem", type=int, default=3)
    ap.add_argument("--no-reloc", action="store_true")
    ap.add_argument("--data-size", type=int, default=0x1000)
    a = ap.parse_args()
    base = int(a.base, 0)

    # agrupa importacoes por DLL
    dlls = {}
    for item in a.imports:
        dll, fn = item.split(":", 1)
        dlls.setdefault(dll, []).append(fn)

    text_rva, idata_rva, data_rva = 0x1000, 0x2000, 0x3000
    # layout da .idata: descritores | ILT/IAT por dll | nomes
    ndesc = len(dlls) + 1
    pos = ndesc * 20
    iat_of = {}          # func -> rva da entrada da IAT
    blobs = []           # (rva, bytes)
    desc = b""
    names = b""
    thunk_area = pos
    for dll, fns in dlls.items():
        thunk_area += 0  # ILT depois IAT
    # primeiro passa: calcula tamanhos
    ilt_pos = {}
    cur = pos
    for dll, fns in dlls.items():
        ilt_pos[dll] = cur
        cur += 4 * (len(fns) + 1)
    iat_pos = {}
    for dll, fns in dlls.items():
        iat_pos[dll] = cur
        cur += 4 * (len(fns) + 1)
    name_pos = cur
    idata = bytearray(0x1000)
    cur = name_pos
    for dll, fns in dlls.items():
        dll_name_rva = idata_rva + cur
        nm = dll.encode() + b"\0"
        idata[cur:cur + len(nm)] = nm
        cur += len(nm)
        for i, fn in enumerate(fns):
            if cur & 1: cur += 1
            hn = struct.pack("<H", 0) + fn.encode() + b"\0"
            idata[cur:cur + len(hn)] = hn
            rva = idata_rva + cur
            struct.pack_into("<I", idata, ilt_pos[dll] + 4 * i, rva)
            struct.pack_into("<I", idata, iat_pos[dll] + 4 * i, rva)
            iat_of[fn] = idata_rva + iat_pos[dll] + 4 * i
            cur += len(hn)
        struct.pack_into("<IIIII", idata, len(desc) if False else list(dlls).index(dll) * 20,
                         idata_rva + ilt_pos[dll], 0, 0, dll_name_rva,
                         idata_rva + iat_pos[dll])
    idata = bytes(idata[:align(cur, 4)])

    # assembla com NASM
    with tempfile.TemporaryDirectory() as tmp:
        inc = os.path.join(tmp, "pe.inc")
        with open(inc, "w") as f:
            f.write("bits 32\n")
            f.write("%%define BASE 0x%X\n" % base)
            f.write("%%define data_start 0x%X\n" % (base + data_rva))
            for fn, rva in iat_of.items():
                f.write("IAT_%s equ 0x%X\n" % (fn, base + rva))
            f.write("org 0x%X\n" % (base + text_rva))
        src = open(a.asm).read()
        full = os.path.join(tmp, "full.asm")
        with open(full, "w") as f:
            f.write('%include "pe.inc"\n' + src)
        binf = os.path.join(tmp, "out.bin")
        r = subprocess.run(["nasm", "-f", "bin", "-I", tmp + "/", full, "-o", binf,
                            "-l", os.path.join(tmp, "l.lst")],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit(r.stderr)
        text = open(binf, "rb").read()
        # relocacoes: procura DWORDs que parecem enderecos na imagem
        reloc_rvas = []
        if not a.no_reloc:
            lst = open(os.path.join(tmp, "l.lst")).read()
            for line in lst.splitlines():
                if "RELOC" in line.upper() and "; reloc" in line:
                    pass
            # o programa marca locais relocaveis com `dd`/imm via marcador
            for i in range(len(text) - 3):
                v = struct.unpack_from("<I", text, i)[0]
                if base + 0x1000 <= v < base + 0x4000 and text[i - 1:i] in (
                        b"\xb8", b"\xb9", b"\xba", b"\xbb", b"\xbe", b"\xbf",
                        b"\x68", b"\xa1", b"\xa3"):
                    reloc_rvas.append(text_rva + i)
                elif base + 0x1000 <= v < base + 0x4000 and text[i - 2:i] in (
                        b"\xff\x15", b"\xff\x25", b"\x8b\x0d", b"\x8b\x15",
                        b"\x89\x0d", b"\x89\x15", b"\x8d\x05"):
                    reloc_rvas.append(text_rva + i)
    data = bytes(a.data_size)
    reloc = b""
    reloc_rva = 0x4000
    if not a.no_reloc and reloc_rvas:
        pages = {}
        for r in reloc_rvas:
            pages.setdefault(r & ~0xFFF, []).append(r & 0xFFF)
        for page, offs in sorted(pages.items()):
            ents = [(3 << 12) | o for o in offs]
            if len(ents) % 2:
                ents.append(0)
            reloc += struct.pack("<II", page, 8 + 2 * len(ents))
            reloc += b"".join(struct.pack("<H", e) for e in ents)

    sections = [(b".text", text_rva, text, 0x60000020),
                (b".idata", idata_rva, idata, 0xC0000040),
                (b".data", data_rva, data, 0xC0000040)]
    if reloc:
        sections.append((b".reloc", reloc_rva, reloc, 0x42000040))
    nsec = len(sections)
    hdr_size = 0x200
    raw_pos = hdr_size
    raws = []
    for name, rva, blob, ch in sections:
        rsize = align(len(blob), 0x200)
        raws.append((raw_pos, rsize))
        raw_pos += rsize
    size_of_image = align(max(s[1] + len(s[2]) for s in sections), 0x1000)
    dd = [(0, 0)] * 16
    dd[1] = (idata_rva, len(idata)) if dlls else (0, 0)
    if reloc:
        dd[5] = (reloc_rva, len(reloc))
    chars = 0x0102 | (0x0200 if False else 0)
    if not reloc:
        chars |= 0x0001  # RELOCS_STRIPPED
    coff = struct.pack("<HHIIIHH", 0x14C, nsec, 0, 0, 0, 0xE0, chars)
    opt = struct.pack("<HBBIIIIIIIIIHHHHHHIIIIHHIIIII",
        0x10B, 6, 0, align(len(text), 0x200), 0, 0, text_rva, text_rva, data_rva,
        base, 0x1000, 0x200, 4, 0, 0, 0, 4, 0, 0, size_of_image, hdr_size, 0,
        a.subsystem, 0, 0x100000, 0x1000, 0x100000, 0x1000, 0)
    opt += struct.pack("<I", 16)
    opt += b"".join(struct.pack("<II", *d) for d in dd)
    assert len(opt) == 0xE0, len(opt)
    dos = bytearray(0x40); dos[0:2] = b"MZ"; struct.pack_into("<I", dos, 0x3C, 0x40)
    hdr = bytes(dos) + b"PE\0\0" + coff + opt
    for (name, rva, blob, ch), (rp, rs) in zip(sections, raws):
        hdr += struct.pack("<8sIIIIIIHHI", name, len(blob), rva, rs, rp, 0, 0, 0, 0, ch)
    out = hdr.ljust(hdr_size, b"\0")
    for (name, rva, blob, ch), (rp, rs) in zip(sections, raws):
        out += blob.ljust(rs, b"\0")
    open(a.out, "wb").write(out)

if __name__ == "__main__":
    main()