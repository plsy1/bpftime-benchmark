# E5-harm workload P: Python's subprocess (vfork in CPython >= 3.10 when allowed), then plain os.fork as a control.
import os, subprocess, sys
n = int(sys.argv[1])
for _ in range(n):
    subprocess.run(['true'])
for _ in range(n // 10):
    subprocess.run('echo x | tr x y > /dev/null', shell=True)
for _ in range(n // 10):
    pid = os.fork()
    if pid == 0:
        os._exit(0)
    os.waitpid(pid, 0)
