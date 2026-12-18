#pragma once
#include <linux/ioprio.h>
#include <sys/syscall.h>
#include <unistd.h>

// for background loaders: the calling thread's disk reads are served only when
// no other thread is waiting for the disk. On a cold boot the SD card is the
// bottleneck, and the glyphs / data the screen needs now must not queue behind
// prefetches (a HUD frame waited 680 ms for 28 glyphs).
inline auto idle_io() -> void {
    syscall(SYS_ioprio_set, IOPRIO_WHO_PROCESS, 0 /* this thread */, IOPRIO_PRIO_VALUE(IOPRIO_CLASS_IDLE, 0));
}
