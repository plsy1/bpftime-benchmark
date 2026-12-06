# Static resource use of the patched kernels (2026-12-06)

Patched PTX dumped (BPFTIME_CUDA_PTX_DUMP_DIR, pass dump2, untimed), compiled with ptxas -arch=sm_87 -O3 -v; SASS counted with cuobjdump -sass (static counts, unexecuted paths included). Scripts: compile_dumps.sh, static_table.py, opcodes.py.

```
== lud_internal
probe      regs  stack spillS spillL     SASS
original      -      -      -      -      104
empty        34      0      0      0      104
empty2       34      0      0      0      112
mo1530       36      8      0      0      128
mo1531       34      0      0      0      128
mo1532       34    632      0      0      752
mo1533       34      0      0      0      296
mo1534       34    592      0      0      216
mo1530: total +24 | local mem +2 | global mem +1 | const/shared loads +1 | calls/returns (CALL/RET) +3 | branches (BRA/BSSY/BSYNC/WARPSYNC) +0 | other +17
    top: MOV +12, IMAD +3, UMOV +2, RET +2, STL +2, ISETP +1
mo1531: total +24 | local mem +0 | global mem +2 | const/shared loads +1 | calls/returns (CALL/RET) +2 | branches (BRA/BSSY/BSYNC/WARPSYNC) +2 | other +17
    top: MOV +6, IMAD +3, ISETP +3, S2R +2, RET +2, BSYNC +1
mo1532: total +648 | local mem +26 | global mem +10 | const/shared loads +83 | calls/returns (CALL/RET) +11 | branches (BRA/BSSY/BSYNC/WARPSYNC) +75 | other +443
    top: IMAD +157, ISETP +53, BRA +48, IADD3 +40, LDC +37, MOV +35
mo1533: total +192 | local mem +0 | global mem +5 | const/shared loads +4 | calls/returns (CALL/RET) +4 | branches (BRA/BSSY/BSYNC/WARPSYNC) +17 | other +162
    top: IMAD +62, ISETP +29, BRA +15, LOP3 +11, UMOV +9, IADD3 +9
mo1534: total +112 | local mem +1 | global mem +7 | const/shared loads +2 | calls/returns (CALL/RET) +7 | branches (BRA/BSSY/BSYNC/WARPSYNC) +5 | other +90
    top: IMAD +31, IADD3 +13, LOP3 +10, ISETP +7, RET +6, MOV +5

== hotspot calculate_temp
probe      regs  stack spillS spillL     SASS
original      -      -      -      -      376
empty        36      0      0      0      376
empty2       36      0      0      0      384
mo1530       36      8      0      0      408
mo1531       36      0      0      0      400
mo1532       36    632      0      0     1016
mo1533       36      0      0      0      568
mo1534       36    592      0      0      488
mo1530: total +32 | local mem +2 | global mem +1 | const/shared loads +1 | calls/returns (CALL/RET) +3 | branches (BRA/BSSY/BSYNC/WARPSYNC) +0 | other +25
    top: IMAD +16, NOP +4, STL +2, UMOV +2, RET +2, ISETP +1
mo1531: total +24 | local mem +0 | global mem +2 | const/shared loads +1 | calls/returns (CALL/RET) +2 | branches (BRA/BSSY/BSYNC/WARPSYNC) +2 | other +17
    top: IMAD +10, ISETP +3, RET +2, S2R +2, RED +1, BSYNC +1
mo1532: total +640 | local mem +26 | global mem +10 | const/shared loads +83 | calls/returns (CALL/RET) +11 | branches (BRA/BSSY/BSYNC/WARPSYNC) +75 | other +435
    top: IMAD +173, ISETP +53, BRA +48, LDC +37, IADD3 +35, S2R +32
mo1533: total +192 | local mem +0 | global mem +5 | const/shared loads +4 | calls/returns (CALL/RET) +4 | branches (BRA/BSSY/BSYNC/WARPSYNC) +17 | other +162
    top: IMAD +63, ISETP +29, BRA +15, LOP3 +11, IADD3 +10, UMOV +9
mo1534: total +112 | local mem +1 | global mem +7 | const/shared loads +2 | calls/returns (CALL/RET) +7 | branches (BRA/BSSY/BSYNC/WARPSYNC) +5 | other +90
    top: IMAD +45, LOP3 +10, IADD3 +9, ISETP +7, RET +6, SHF +4

== mul_mat_vec_q
probe      regs  stack spillS spillL     SASS
original      -      -      -      -      424
empty        56      0      0      0      488
empty2       56      0      0      0      488
mo1530       56      8      0      0      512
mo1531       56      0      0      0      512
mo1532       56    632      0      0     1152
mo1533       56      0      0      0      680
mo1534       56    592      0      0      608
mo1530: total +24 | local mem +2 | global mem +1 | const/shared loads +1 | calls/returns (CALL/RET) +3 | branches (BRA/BSSY/BSYNC/WARPSYNC) +0 | other +17
    top: IMAD +8, MOV +6, IADD3 +2, UMOV +2, STL +2, RET +2
mo1531: total +24 | local mem +0 | global mem +2 | const/shared loads +2 | calls/returns (CALL/RET) +2 | branches (BRA/BSSY/BSYNC/WARPSYNC) +2 | other +16
    top: IMAD +7, MOV +4, ISETP +3, ULDC +2, NOP -2, S2R +2
mo1532: total +664 | local mem +26 | global mem +10 | const/shared loads +102 | calls/returns (CALL/RET) +11 | branches (BRA/BSSY/BSYNC/WARPSYNC) +75 | other +440
    top: IMAD +164, ISETP +53, BRA +48, IADD3 +39, LDC +37, ULDC +37
mo1533: total +192 | local mem +0 | global mem +5 | const/shared loads +7 | calls/returns (CALL/RET) +4 | branches (BRA/BSSY/BSYNC/WARPSYNC) +17 | other +159
    top: IMAD +61, ISETP +29, BRA +15, IADD3 +11, LOP3 +11, UMOV +10
mo1534: total +120 | local mem +1 | global mem +7 | const/shared loads +7 | calls/returns (CALL/RET) +7 | branches (BRA/BSSY/BSYNC/WARPSYNC) +5 | other +93
    top: IMAD +39, IADD3 +10, LOP3 +10, ISETP +7, ULDC +7, RET +6

```
