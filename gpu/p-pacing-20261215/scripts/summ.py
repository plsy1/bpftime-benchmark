import sys, statistics as st
for f in sys.argv[1:]:
    rows=[list(map(int,l.split())) for l in open(f).readlines()[1:]]
    if not rows: continue
    # cols: t pass flags took enq used reserve work cpu due why syncs dfull dclosed
    big=[r for r in rows if r[3]>0]
    took=[r[3] for r in big]; work=[r[7]/1e6 for r in big]; cpu=[r[8]/1e6 for r in big]
    gaps=[(rows[i][0]-rows[i-1][0])/1e6 for i in range(1,len(rows))]
    why={}
    for r in rows: why[r[10]]=why.get(r[10],0)+1
    drops=sum(r[12]+r[13] for r in rows)
    print('%-16s passes %4d moving %4d | took med %8.0f max %8d | work ms med %.2f max %.1f | cpu ms med %.2f max %.1f | gap ms med %.1f p90 %.1f max %.0f | why %s | drops %d'%(
      f.split('/')[-1],len(rows),len(big),st.median(took),max(took),st.median(work),max(work),st.median(cpu),max(cpu),st.median(gaps),sorted(gaps)[int(.9*len(gaps))],max(gaps),why,drops))
