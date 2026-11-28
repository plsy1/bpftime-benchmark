"""P6 of RULES-rec-current.md (2026-11-28): the four overrides of helper 25
in p32 rec's patched PTX (dump/rec/<sha>.ptx), each confined to the body of
_bpf_helper_ext_0025, written as ovr/<name>/<sha>.ptx (the file name is the
generated PTX's sha256, which BPFTIME_CUDA_PTX_OVERRIDE_DIR looks up).
  nosys   the membar.sys before the tail store removed
  word    the byte copy of the size word and of the record replaced by
          st.u64 of the size and two 8-byte loads and stores (16-B records
          only: the rec item's)
  nolock  the CAS on busy replaced by a move of 0 (always acquired), both
          exchanges that release busy removed
  ret     the helper returns 0 at entry (the call alone)
usage: python3 -I make_ovr.py dump/rec/<sha>.ptx ovr [variant ...]
(addendum 2: several dumps of one item go to the same variant directory)"""
import os, re, sys

src, outroot = sys.argv[1], sys.argv[2]
ptx = open(src).read()
start = ptx.index('.visible .func  (.param .b64 func_retval0) _bpf_helper_ext_0025(')
end = ptx.index('// .globl\t_bpf_helper_ext_0501', start)
body = ptx[start:end]


def sub1(text, old, new, count=1):
    n = text.count(old)
    if n != count:
        raise SystemExit('expected %d of %r, found %d' % (count, old, n))
    return text.replace(old, new)


def nosys(b):
    return sub1(b, '\t// begin inline asm\n\tmembar.sys;\n\t// end inline asm\n', '\t// override nosys: membar.sys removed\n')


def word(b):
    stores = ''.join('\tst.u8 \t[%%rd58%s], %%rd%d;\n' % ('+%d' % i if i else '', 20 if i == 0 else 58 + i) for i in range(8))
    b = sub1(b, stores, '\tst.u64 \t[%rd58], %rd20;\t// override word: the size word in one store\n')
    i0 = b.index('\tcvt.u32.u64 \t%r1, %rd20;')
    i1 = b.index('$L__BB7_19:')
    b = b[:i0] + ('\t// override word: a 16-B record in two 8-byte loads and stores\n'
                  '\tld.param.u64 \t%rd19, [_bpf_helper_ext_0025_param_3];\n'
                  '\tld.u64 \t%rd66, [%rd19];\n\tst.u64 \t[%rd58+8], %rd66;\n'
                  '\tld.u64 \t%rd67, [%rd19+8];\n\tst.u64 \t[%rd58+16], %rd67;\n') + b[i1:]
    return b


def nolock(b):
    b = sub1(b, '\tatom.cas.b32 \t%r31, [%rd47], 0, 1;\n', '\tmov.u32 \t%r31, 0;\t// override nolock: no CAS\n')
    b = sub1(b, '\tatom.exch.b32 \t%r34, [%rd47], 0;\n', '\t// override nolock: no exchange\n')
    b = sub1(b, '\tatom.exch.b32 \t%r40, [%rd47], 0;\n', '\t// override nolock: no exchange\n')
    return b


def ret(b):
    return sub1(b, '\t.reg .b64 \t%rd<83>;\n\n',
                '\t.reg .b64 \t%rd<83>;\n\n\t// override ret: the call alone\n\tmov.u64 \t%rd82, 0;\n'
                '\tst.param.b64 \t[func_retval0+0], %rd82;\n\tret;\n')


want = sys.argv[3:] or ['nosys', 'word', 'nolock', 'ret']
for name, fn in (('nosys', nosys), ('word', word), ('nolock', nolock), ('ret', ret)):
    if name not in want:
        continue
    d = os.path.join(outroot, name)
    os.makedirs(d, exist_ok=True)
    out = ptx[:start] + fn(body) + ptx[end:]
    p = os.path.join(d, os.path.basename(src))
    open(p, 'w').write(out)
    print(p, len(out) - len(ptx))
