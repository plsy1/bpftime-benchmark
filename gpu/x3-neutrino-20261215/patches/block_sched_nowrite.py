from neutrino import probe, Map
import neutrino.language as nl

CALLBACK = "" # Gate G control (RULES-x3 A1): block_sched_stream without the record write. X3: records go to the map model's record stream (gpu_maps)

# declare maps for persistence
@Map(level="warp", type="stream", size=16, cap=1)
class block_sched:
    start: nl.u64
    elapsed: nl.u32
    cuid: nl.u32

# declare probe registers shared across probes
start: nl.u64 = 0 # starting clock
elapsed: nl.u64 = 0 # elapsed time, initialized to 0
cuid_r: nl.u64 = 0 # Gate G control: the SM id, not saved

# define probes with decorator
@probe(pos="kernel", level="warp", before=True)
def thread_start():
    start = nl.clock()

@probe(pos="kernel", level="warp")
def thread_end():
    elapsed = nl.clock() - start
    cuid_r = nl.cuid() # Gate G control: no SAVE (the record write)