import subprocess, os, sys
n = int(sys.argv[1])
for _ in range(n): subprocess.run(['true'])
for _ in range(n // 10):
    pid = os.fork()
    if pid == 0: os._exit(0)
    os.waitpid(pid, 0)
