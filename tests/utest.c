#include "suites.h"
#include "test.h"

int main(int argc, char **argv)
{
	t_init(argc, argv);
	mem_suite();
	snapshot_suite();
	collect_suite();
	render_suite();
	opts_suite();

	return t_done();
}
