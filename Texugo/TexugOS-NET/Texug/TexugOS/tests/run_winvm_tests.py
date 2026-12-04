#!/usr/bin/env python3
"""Compila o harness, gera os .exe de teste com tools/mkpe.py e valida o WinVM."""
import os, re, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
T = os.path.join(ROOT, "tests", "winvm")
K = "kernel32.dll"
M = "msvcrt.dll"

def sh(*a, **k):
    # bytes + latin-1: preserva \r\n da saida do programa
    r = subprocess.run(a, capture_output=True, **k)
    r.stdout = r.stdout.decode("latin-1")
    r.stderr = r.stderr.decode("latin-1")
    return r

def main():
    tmp = tempfile.mkdtemp()
    harness = os.path.join(tmp, "test_winvm")
    src = [os.path.join(ROOT, "winvm", n) for n in
           ("winvm.c", "winvm_cpu.c", "winvm_pe.c", "winvm_api.c")]
    r = sh("gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
           "-fsanitize=address,undefined", "-g",
           os.path.join(ROOT, "tests", "test_winvm.c"), *src, "-o", harness)
    if r.returncode:
        sys.exit(r.stderr)

    def build(name, imports, base="0x400000", extra=()):
        exe = os.path.join(tmp, name + ".exe")
        args = [sys.executable, os.path.join(ROOT, "tools", "mkpe.py"),
                "--asm", os.path.join(T, name + ".asm"), "--out", exe,
                "--base", base, *extra]
        for i in imports:
            args += ["--import", i]
        r = sh(*args)
        if r.returncode:
            sys.exit("mkpe %s: %s" % (name, r.stderr))
        return exe

    def run(exe, *opts):
        r = sh(harness, exe, *opts)
        head, _, out = r.stdout.partition("---OUTPUT---\n")
        if r.returncode or "ERROR: AddressSanitizer" in r.stderr or "runtime error" in r.stderr:
            sys.exit("harness falhou:\n" + r.stderr)
        f = dict(re.findall(r"(\w+)=(\S+)", head))
        msg = re.search(r"MSG=(.*?) BASE=", head).group(1)
        return int(f["STATUS"]), int(f["EXIT"]), msg, out, f

    fails = 0
    def check(label, cond, detail=""):
        nonlocal fails
        print(("PASS  " if cond else "FAIL  ") + label + ("" if cond else "  -> " + str(detail)))
        fails += 0 if cond else 1

    hello_imports = [K + ":GetStdHandle", K + ":WriteFile", K + ":ExitProcess"]
    for base in ("0x400000", "0x10000000"):
        st, ex, msg, out, f = run(build("hello", hello_imports, base))
        check("hello base=%s" % base, st == 0 and ex == 7 and out == "Ola do TexugOS!\r\n", (st, ex, msg, out))
    check("hello relocado (base alta -> 0x10000)", f["BASE"] == "0x10000", f["BASE"])

    st, ex, msg, out, f = run(build("calc", [M + ":printf", M + ":malloc", M + ":strcpy",
                                              M + ":puts", M + ":free"]))
    want = ("fat=3628800 fib=6765 q=-14 r=-2\nstr=hello\nhello\n"
            "w=59 [   42|42   |00042|ff|FF|0xff]\ncmp ok\n")
    check("calc (aritmetica, printf, heap, strings, jcc)", st == 0 and ex == 0 and out == want, (st, ex, msg, out))

    st, ex, msg, out, f = run(build("div64", [M + ":printf"]))
    check("div/idiv 64 bits (sem libgcc) + estouro", st == 6 and out == "55555555 1\n-3 -1\n", (st, msg, out))
    st, ex, msg, out, f = run(build("err_api", [K + ":CreateFileW"]))
    check("API nao implementada", st == 5 and "CreateFileW" in msg, (st, msg))
    st, ex, msg, out, f = run(build("err_mem", []))
    check("acesso a memoria invalida", st == 3, (st, msg))
    st, ex, msg, out, f = run(build("err_div", []))
    check("divisao por zero", st == 6, (st, msg))
    st, ex, msg, out, f = run(build("err_loop", []), "--limit", "100000")
    check("limite de instrucoes", st == 7, (st, msg))
    gui_loop_imports = [ "user32.dll:RegisterClassA",
                         "user32.dll:CreateWindowA",
                         K + ":ExitProcess" ]
    st, ex, msg, out, f = run(build("gui_instruction_limit", gui_loop_imports,
                                    base="0x10000", extra=("--no-reloc",)),
                              "--limit", "100")
    check("GUI nao e encerrada pelo limite de instrucoes",
          st == 0 and ex == 42, (st, ex, msg))
    st, ex, msg, out, f = run(build("err_fpu", []))
    check("FPU recusada com mensagem", st == 4 and "x87" in msg, (st, msg))
    st, ex, msg, out, f = run(build("input", [M + ":getchar", M + ":exit"]), "--input", "AB")
    check("entrada getchar", st == 0 and ex == ord("A") + ord("B"), (st, ex, msg))
    st, ex, msg, out, f = run(build("hello", hello_imports), "--mem", "0x100000")
    check("memoria pequena (1 MiB, relocada)", st == 0 and ex == 7, (st, msg))

    # entradas invalidas
    junk = os.path.join(tmp, "junk.exe")
    open(junk, "wb").write(b"MZ" + bytes(200))
    st, *_ = run(junk)
    check("arquivo MZ invalido", st == 1, st)
    trunc = os.path.join(tmp, "trunc.exe")
    data = open(build("hello", hello_imports), "rb").read()
    open(trunc, "wb").write(data[:0x300])
    st, *_ = run(trunc)
    check("PE truncado", st == 1, st)

    print("\n%s" % ("TODOS OS TESTES PASSARAM" if not fails else "%d FALHA(S)" % fails))
    sys.exit(1 if fails else 0)

main()