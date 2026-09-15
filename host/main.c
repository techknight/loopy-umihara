// Umihara Kawase for the Casio Loopy
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Host harness entry point.
//
// Runs the hardware-free core natively under the sanitisers. Test data here
// is synthetic -- no ROM content is embedded in this repository. Commands
// grow with the phases: `replay` (a demo through the core, writing a
// per-frame state trace to compare with the original's) arrives with the
// physics.
//

#include <stdio.h>
#include <string.h>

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
	// Placeholder until the core has code to test: proves the harness
	// builds and runs under the sanitisers.
	CHECK(sizeof(unsigned short) == 2);
	if (failures)
		return 1;
	printf("selftest: ok\n");
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && strcmp(argv[1], "selftest") == 0)
		return Selftest();
	fprintf(stderr, "usage: umhost selftest\n");
	return 2;
}
