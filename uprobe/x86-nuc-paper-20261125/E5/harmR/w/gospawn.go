// E5-harm G (12-09): a dynamically linked (cgo) Go launcher. Two goroutines each start N/2 children with os/exec,
// which forks and execs with raw system calls (no libc fork, no atfork handlers). The child is /bin/echo, so libc
// write and open probes fire in the exec'd image; the Go parent itself calls libc once per child (C.getpid, through
// cgo) so that libc probes also fire in the launcher's own threads.
package main

/*
#include <unistd.h>
#include <fcntl.h>
static int touch(void) { int fd = open("/dev/null", O_WRONLY); if (fd >= 0) { (void)write(fd, "g", 1); close(fd); } return getpid(); }
*/
import "C"

import (
	"fmt"
	"os"
	"os/exec"
	"strconv"
	"sync"
)

func main() {
	n := 200
	if len(os.Args) > 1 {
		n, _ = strconv.Atoi(os.Args[1])
	}
	var wg sync.WaitGroup
	for g := 0; g < 2; g++ {
		wg.Add(1)
		go func(g int) {
			defer wg.Done()
			for i := 0; i < n/2; i++ {
				C.touch()
				if err := exec.Command("/bin/echo", "x").Run(); err != nil {
					fmt.Fprintln(os.Stderr, err)
					os.Exit(1)
				}
			}
		}(g)
	}
	wg.Wait()
}
