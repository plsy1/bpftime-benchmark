import re,difflib,sys
S='/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/dv'
exec(open(S+'/sass_cmp.py').read().split('a,b=funcs')[0])
t,f=sys.argv[1],sys.argv[2]
a=funcs(S+'/nvb-before/'+t+'.sass')[f]; b=funcs(S+'/nvb-after/'+t+'.sass')[f]
strip=lambda l: re.sub(r'/\*.*?\*/','',l).strip()
for l in difflib.unified_diff([strip(x) for x in a],[strip(x) for x in b],lineterm='',n=1): print(l)
