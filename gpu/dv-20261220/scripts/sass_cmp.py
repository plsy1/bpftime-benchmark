import sys, re
def funcs(p):
    d={}; cur=None
    for l in open(p):
        m=re.match(r'\s*Function : (\S+)', l)
        if m: cur=m.group(1); d[cur]=[]; continue
        if cur and re.search(r'/\*[0-9a-f]{4}\*/|^\s+[A-Z@]', l): d[cur].append(re.sub(r'\s+',' ',l.strip()))
    return d
a,b=funcs(sys.argv[1]),funcs(sys.argv[2])
same=[f for f in a if f in b and a[f]==b[f]]; diff=[f for f in a if f in b and a[f]!=b[f]]
print('common', len(set(a)&set(b)), 'identical', len(same), 'differ', len(diff), 'only before', len(set(a)-set(b)), 'only after', len(set(b)-set(a)))
for f in diff: print('  DIFFERS', f, len(a[f]), '->', len(b[f]), 'lines')
for f in sorted(set(b)-set(a)): print('  new', f)
