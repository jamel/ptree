/*
 * A sleep stand-in that keeps any argv[0]. uutils coreutils' sleep exits when
 * argv[0] doesn't name the utility, and macOS has no /usr/bin/sleep. Usage:
 * <any argv[0]> <seconds> [ignored...]
 */

#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc < 2) {
		return 2;
	}

	sleep((unsigned)atoi(argv[1]));

	return 0;
}
