#!/usr/bin/env python3
"""Converte o fonte UTF-8 do TBS para CP437 (a fonte de texto da VGA).

Uso: tbs_cp437.py ENTRADA.S SAIDA.S

Caracteres sem equivalente em CP437 (por exemplo "ã" e "õ") perdem o acento
(NFKD); o que ainda assim nao couber vira "?" e e avisado em stderr.
Os bytes de saida sao copiados literalmente para dentro de .ascii/.asciz.
"""
import pathlib
import sys
import unicodedata


def encode_char(character: str) -> bytes:
    try:
        return character.encode("cp437")
    except UnicodeEncodeError:
        pass
    stripped = unicodedata.normalize("NFKD", character)
    stripped = "".join(c for c in stripped if not unicodedata.combining(c))
    try:
        return stripped.encode("cp437") or b"?"
    except UnicodeEncodeError:
        return b"?"


def convert(text: str) -> tuple[bytes, list[str]]:
    output = bytearray()
    warnings = []
    for number, line in enumerate(text.splitlines(keepends=True), 1):
        for character in line:
            if ord(character) < 0x80:
                output.append(ord(character))
                continue
            data = encode_char(character)
            if data == b"?":
                warnings.append(f"linha {number}: U+{ord(character):04X} -> '?'")
            output.extend(data)
    return bytes(output), warnings


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit("uso: tbs_cp437.py ENTRADA.S SAIDA.S")
    source = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8")
    data, warnings = convert(source)
    for warning in warnings:
        print(f"tbs_cp437: {warning}", file=sys.stderr)
    destination = pathlib.Path(sys.argv[2])
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(data)


if __name__ == "__main__":
    main()