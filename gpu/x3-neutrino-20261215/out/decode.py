import struct, sys
for f in sys.argv[1:]:
    b = open(f, 'rb').read(); n = len(b) // 16; bad = 0; mx = 0; sms = set()
    for i in range(n):
        st, el, sm = struct.unpack_from('<QII', b, 16 * i)
        if not (st > 0 and 0 < el < 10_000_000 and sm < 8): bad += 1
        mx = max(mx, el); sms.add(sm)
    print(f, 'records', n, 'bad', bad, 'max elapsed', mx, 'SMs', sorted(sms))
