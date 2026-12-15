import sys
first={}; last={}; names={}
for l in open(sys.argv[1]):
    p=l.split()
    if len(p)<7: continue
    t,tid,name=float(p[0]),p[1],p[2]; c=int(p[3])+int(p[4]); v,n=int(p[5]),int(p[6])
    names[tid]=name
    if tid not in first: first[tid]=(t,c,v,n)
    last[tid]=(t,c,v,n)
rows=sorted(((last[k][1]-first[k][1], k) for k in last), reverse=True)[:5]
for ticks,k in rows:
    dt=last[k][0]-first[k][0]
    print('tid %s %-16s %4.0f%% of a core  voluntary %6d  involuntary %5d  over %.1fs'%(k,names[k],ticks/dt if dt else 0,last[k][2]-first[k][2],last[k][3]-first[k][3],dt))
