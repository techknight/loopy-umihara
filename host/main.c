// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Host harness entry point.
//
// Runs the hardware-free core natively under the sanitisers. Test data here
// is synthetic -- no ROM content is embedded in this repository.
//
//   umhost selftest              synthetic checks
//   umhost rng-check TRACE       replay a trace of $023E (mesen/rng_trace.lua)
//                                through um_rng_next: each logged state must
//                                follow from the previous one by one draw or
//                                more (reports the step counts seen)
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "um_math.h"
#include "um_rng.h"

static int failures;

#define CHECK(cond)                                                       \
	do {                                                              \
		if (!(cond)) {                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
			       #cond);                                    \
			++failures;                                       \
		}                                                         \
	} while (0)

static int Selftest(void)
{
	uint16_t q, r;
	uint16_t s;

	CHECK(um_mul8(0xFF, 0xFF) == 0xFE01);
	um_div16(0x1234, 0x10, &q, &r);
	CHECK(q == 0x0123 && r == 0x0004);
	um_div16(0x1234, 0, &q, &r);
	CHECK(q == 0xFFFF && r == 0x1234);
	CHECK(um_m7mul(-2, -3) == 6);
	CHECK(um_m7mul(0x7FFF, -128) == -4194176);

	// Two draws the attract selection was steered with (docs/disasm.md
	// "Built-in demos"): mesen/demo_force.lua's Lua copy of 81:D361 gave
	// these, and the game then chose the demo that draw implies.
	s = 0x027B;
	CHECK(um_rng_next(&s) == 0x7EC9);
	s = 0x025E;
	CHECK(um_rng_next(&s) == 0x766C);

	if (failures)
		return 1;
	printf("selftest: ok\n");
	return 0;
}

// Trace lines: "frame state" (hex state). Lines starting with '#' skipped.
static int RngCheck(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[256];
	int have = 0;
	uint16_t prev = 0;
	unsigned long rows = 0, same = 0, bad = 0;
	unsigned long steps[5] = { 0 };

	if (!f) {
		perror(path);
		return 2;
	}
	while (fgets(line, sizeof line, f)) {
		unsigned long frame;
		unsigned state;
		uint16_t s;
		int n;

		if (line[0] == '#')
			continue;
		if (sscanf(line, "%lu %x", &frame, &state) != 2)
			continue;
		++rows;
		if (have) {
			if (state == prev) {
				++same;
			} else {
				s = prev;
				for (n = 1; n <= 4; ++n) {
					if (um_rng_next(&s) == state)
						break;
				}
				if (n <= 4) {
					++steps[n];
				} else {
					if (bad < 10)
						printf("frame %lu: %04X does not follow %04X within 4 draws\n",
						       frame, state, prev);
					++bad;
				}
			}
		}
		prev = (uint16_t) state;
		have = 1;
	}
	fclose(f);
	printf("rng-check: %lu rows, %lu unchanged, 1 draw %lu, 2 draws %lu, 3 draws %lu, 4 draws %lu, %lu unexplained\n",
	       rows, same, steps[1], steps[2], steps[3], steps[4], bad);
	return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && strcmp(argv[1], "selftest") == 0)
		return Selftest();
	if (argc >= 3 && strcmp(argv[1], "rng-check") == 0)
		return RngCheck(argv[2]);
	fprintf(stderr, "usage: umhost selftest | rng-check TRACE\n");
	return 2;
}
