/* spectrwm status bar text: the input is what a `bar_action` script writes to spectrwm's stdin.
 * It goes through spectrwm's own reader (bar_extra_update: line buffering into bar_ext) and is
 * rendered by bar_draw (bar_format expansion with +A, bar_action_expand, bar_split_format,
 * bar_parse_markup with +@fg/+@bg/+@fn, and the Xft or legacy XLFD print path).
 *
 * Byte 0 picks the font path (even: Xft fonts, odd: legacy XLFD font set, the path 23280ec fixed);
 * the rest is the bar_action output. The font mode is selected by reloading a fixed config, so it
 * is a function of the input; bar_ext and the line buffer are cleared for every input. */
#include "swm_harness.h"

static char conf_path[2][4096];
static int cur_mode = -1;

static const char *confs[2] = {
	"bar_enabled = 1\n"
	"bar_action_expand = 1\n"
	"bar_font = DejaVu Sans Mono:size=9,DejaVu Sans:size=10\n"
	"bar_color = black,rgb:20/20/40,rgb:40/20/20\n"
	"bar_font_color = white,rgb:ff/00/00,yellow\n"
	"bar_format = +|L+S +D +A+|1R+@fg=1;+A+@fg=0;+@fn=1; +W\n",
	"bar_enabled = 1\n"
	"bar_action_expand = 1\n"
	"bar_font = -*-fixed-medium-r-*-*-13-*-*-*-*-*-*-*,-*-fixed-bold-r-*-*-13-*-*-*-*-*-*-*\n"
	"bar_color = black,rgb:20/20/40,rgb:40/20/20\n"
	"bar_font_color = white,rgb:ff/00/00,yellow\n"
	"bar_format = +|L+S +D +A+|1R+@fg=1;+A+@fg=0;+@fn=1; +W\n",
};

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
	const char *tmp = getenv("TMPDIR");
	int fd, i;
	(void)argc; (void)argv;
	for (i = 0; i < 2; i++) {
		snprintf(conf_path[i], sizeof conf_path[i], "%s/swm-fuzz-bar%d-XXXXXX",
		    tmp && *tmp ? tmp : "/tmp", i);
		if ((fd = mkstemp(conf_path[i])) < 0)
			abort();
		if (write(fd, confs[i], strlen(confs[i])) != (ssize_t)strlen(confs[i]))
			abort();
		close(fd);
	}
	swm_harness_init(conf_path[0]);
	cur_mode = 0;
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	int p[2], mode;

	if (size < 1 || size > 16384)
		return -1;
	mode = data[0] & 1;
	data++; size--;
	if (mode != cur_mode) {
		free(conf_file);
		if ((conf_file = strdup(conf_path[mode])) == NULL)
			abort();
		conf_file_user = true;
		reload(NULL, NULL, NULL);
		cur_mode = mode;
	}

	/* The bar_action pipe, as bar_extra_setup() wires it: read end on stdin, non-blocking. */
	if (pipe(p) != 0)
		abort();
	if (dup2(p[0], STDIN_FILENO) < 0)
		abort();
	close(p[0]);
	socket_setnonblock(STDIN_FILENO);
	if (size && write(p[1], data, size) != (ssize_t)size)
		abort();
	clearerr(stdin);
	bar_ext[0] = '\0';
	bar_ext_buf[0] = '\0';
	bar_extra = true;
	errno = 0;
	bar_extra_update();
	close(p[1]);
	swm_settle();
	bar_extra = false;
	return 0;
}
