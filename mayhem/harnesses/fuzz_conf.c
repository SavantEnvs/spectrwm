/* spectrwm configuration file (`spectrwm -c <file>`): the input is a whole config file, loaded
 * the way a running spectrwm reloads its config (reload(): conf_load + every setconf* handler,
 * bindings, quirks, spawn flags, colors, regions, fonts, bar_format), then the bars are drawn.
 *
 * Kept across inputs: the X connection and the WM's screens/workspaces. reload() first restores
 * every setting it manages to its default, so each input's config starts from the defaults. */
#include "swm_harness.h"

static char conf_path[4096];

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
	const char *tmp = getenv("TMPDIR");
	int fd;
	(void)argc; (void)argv;
	snprintf(conf_path, sizeof conf_path, "%s/swm-fuzz-conf-XXXXXX",
	    tmp && *tmp ? tmp : "/tmp");
	if ((fd = mkstemp(conf_path)) < 0)
		abort();
	close(fd);
	swm_harness_init(NULL);
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	swm_set_conf(conf_path, data, size);
	reload(NULL, NULL, NULL);
	swm_reap_bar();
	swm_settle();
	return 0;
}
