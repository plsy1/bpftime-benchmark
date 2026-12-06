# Print the libidc state block (epoch, shared_tls, vfork_pending, mode) of a process: idc-state.py <pid>
import sys,struct
pid=int(sys.argv[1]); off=0x4140
for l in open(f"/proc/{pid}/maps"):
    if "libidc.so" in l and l.split()[2]=="00000000": base=int(l.split('-')[0],16); break
with open(f"/proc/{pid}/mem","rb") as f:
    f.seek(base+off); e,s,v=struct.unpack("<Qii",f.read(16)); f.seek(base+0x4130); m=struct.unpack("<i",f.read(4))[0]
print(pid,"epoch",e,"shared_tls",s,"vfork_pending",v,"mode",m)
