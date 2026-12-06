#!/bin/sh
# Namespace test U1 (12-06): the target runs as y in a new user namespace where y is root (getuid() 0, kernel 1000).
# The bpftime segment is created by root's loader; open it to y (test segments e5shm_* only), then drop to y.
chmod 666 /dev/shm/e5shm_* 2>/dev/null
exec sudo -n -u y unshare --user --map-root-user "$@"
