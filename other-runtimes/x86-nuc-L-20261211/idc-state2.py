# Read libidc's 'mode' variable from a running process (offset taken from the library's symbol table at run time).
import sys,struct,subprocess
pid=int(sys.argv[1]); lib=None
for l in open(f"/proc/{pid}/maps"):
    f=l.split()
    if len(f)>5 and f[5].endswith("libidc.so") and f[2]=="00000000": base=int(f[0].split('-')[0],16); lib=f[5]; break
off=int([x for x in subprocess.run(["nm",lib],capture_output=True,text=True).stdout.splitlines() if x.endswith(" b mode")][0].split()[0],16)
with open(f"/proc/{pid}/mem","rb") as m: m.seek(base+off); v=struct.unpack("<i",m.read(4))[0]
print(pid,"mode",v)
