#include "suites.h"
#include "test.h"

int main(int argc, char **argv)
{
	t_init(argc, argv);
	backend_suite();

	return t_done();
}
