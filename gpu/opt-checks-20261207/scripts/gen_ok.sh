#!/bin/bash
# gen_ok.sh (RULES-ok.md): every rung of K1-K7 for both cells, from dumpv/ into ovrv/.
set -e
cd "$(dirname "$0")"
for C in ludi tgk; do
  gen() { o=$1; shift; python3 -I make_ok.py dumpv/${o}_$C/*.ptx ovrv/${o}_$C $o "$@"; }
  gen mo1530l reg nogate
  gen mo1531 nogate cgate one sm
  gen mo1531k sm
  gen mo1533 crow weak
  gen mo1534 weak inl inlsm
  gen empty jit
done
