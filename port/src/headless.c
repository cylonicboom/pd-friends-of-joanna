// The blind server's pacer, from Kai (murkantor/Perfect-Dark-Kai,
// port/src/headless.c). His console-signal handlers are not here: fojo's
// main.c already turns SIGINT/SIGTERM into a quit honoured at end of frame,
// which saves, and his _exit(0) would skip that.
#include "platform.h"
#include <PR/ultratypes.h>
#include <stdlib.h>
#include "system.h"
#include "headless.h"

// the sleep's granularity is ~1ms on most platforms; sleep to within 1500us
// and spin the rest so the cadence stays tight
#define HEADLESS_SPIN_THRESHOLD_US 1500ULL

static u64 s_nextTickUs = 0;

void headlessPace(s32 target_hz)
{
	if (target_hz <= 0) {
		return;
	}

	const u64 period_us = 1000000ULL / (u64)target_hz;
	const u64 now_us = sysGetMicroseconds();

	if (s_nextTickUs == 0) {
		s_nextTickUs = now_us + period_us;
		return;
	}

	if (s_nextTickUs > now_us + HEADLESS_SPIN_THRESHOLD_US) {
		const u64 sleep_us = (s_nextTickUs - now_us) - HEADLESS_SPIN_THRESHOLD_US;
		// sysSleep takes 100ns units
		sysSleep((s64)sleep_us * 10);
	}

	while (sysGetMicroseconds() < s_nextTickUs) {
		// brief spin for sub-ms precision
	}

	s_nextTickUs += period_us;

	// more than 4 ticks behind (a stall, a debugger break): snap forward
	// instead of bursting to catch up, which would starve clients on the wire
	const u64 now2 = sysGetMicroseconds();
	if (s_nextTickUs + (period_us * 4) < now2) {
		s_nextTickUs = now2 + period_us;
	}
}
