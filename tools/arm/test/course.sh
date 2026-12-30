#!/bin/bash
# course.sh COURSE NAME FRAMES EVERY FROM -- a race on that course in the test build (testgame.c's SB_* pass through): pictures in $MK_RUN/NAME/shots
here=$(cd "$(dirname "$0")" && pwd)
SB_COURSE=$1 SB_FRAMES=$3 SB_SHOT=$4:$5:$3 T=${T:-3} bash "$here/run.sh" "${MK_BIN:-/dev/shm/mk/t.arm}" "$2" "${LIM:-280}"
