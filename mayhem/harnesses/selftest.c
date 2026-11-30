/* Known-answer checks of spectrwm's own parsers, against a private Xvfb (built with normal flags;
 * run by mayhem/test.sh). Prints "ok <name>" or "FAIL <name>" per check. */
#include "swm_harness.h"

static int nfail;
#define CHECK(name, cond) do { if (cond) printf("ok %s\n", name); \
	else { printf("FAIL %s\n", name); nfail++; } } while (0)

int main(int argc, char **argv)
{
	char path[4096], fmtexp[SWM_BAR_MAX], fmtrep[SWM_BAR_MAX];
	const char *tmp = getenv("TMPDIR");
	struct swm_region *r;
	int fd, p[2];
	static const char conf[] =
	    "border_width = 3\n"
	    "bar_enabled = 1\n"
	    "bar_action_expand = 0\n"
	    "bar_format = X+AY\n"
	    "workspace_limit = 7\n"
	    "bar_font = -*-fixed-medium-r-*-*-13-*-*-*-*-*-*-*\n";
	(void)argc; (void)argv;

	snprintf(path, sizeof path, "%s/swm-selftest-XXXXXX", tmp && *tmp ? tmp : "/tmp");
	if ((fd = mkstemp(path)) < 0 || write(fd, conf, strlen(conf)) != (ssize_t)strlen(conf))
		return 2;
	close(fd);
	swm_harness_init(path);

	CHECK("conf_border_width", border_width == 3);
	CHECK("conf_workspace_limit", workspace_limit == 7);
	CHECK("conf_bar_format", bar_format && strcmp(bar_format, "X+AY") == 0);
	CHECK("conf_bar_font_legacy", bar_font_legacy);
	CHECK("isxlfd_yes", isxlfd("-*-fixed-medium-r-*-*-13-*-*-*-*-*-*-*"));
	CHECK("isxlfd_no", !isxlfd("DejaVu Sans:size=10"));

	/* bar_action output through spectrwm's own reader. */
	if (pipe(p) != 0 || dup2(p[0], STDIN_FILENO) < 0)
		return 2;
	socket_setnonblock(STDIN_FILENO);
	if (write(p[1], "first\nsecond line\npart", 22) != 22)
		return 2;
	bar_extra = true;
	errno = 0;
	bar_extra_update();
	CHECK("bar_extra_last_line", strcmp(bar_ext, "second line") == 0);
	CHECK("bar_extra_buffered", strcmp(bar_ext_buf, "part") == 0);

	r = TAILQ_FIRST(&screens[0].rl);
	bar_fmt_expand(fmtexp, sizeof fmtexp);
	CHECK("bar_fmt_expand", strcmp(fmtexp, "X+AY") == 0);
	memset(fmtrep, 0, sizeof fmtrep);
	bar_replace(fmtexp, fmtrep, r, sizeof fmtrep);
	CHECK("bar_replace_action", strcmp(fmtrep, "Xsecond lineY") == 0);

	/* Reload with a different config restores defaults first. */
	{ static const char c2[] = "border_width = 5\nbar_font = DejaVu Sans:size=10\n";
	  swm_set_conf(path, (const uint8_t *)c2, strlen(c2)); }
	reload(NULL, NULL, NULL);
	CHECK("reload_border_width", border_width == 5);
	CHECK("reload_defaults", bar_format == NULL);
	CHECK("reload_xft_font", !bar_font_legacy);

	unlink(path);
	printf("selftest: %d failed\n", nfail);
	fflush(stdout);
	_exit(nfail ? 1 : 0);
}
