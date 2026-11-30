/* Shared setup for the spectrwm harnesses.
 *
 * spectrwm is one translation unit with no library API, so the harness compiles it in
 * (`#include "../../spectrwm.c"`, its main() renamed) and calls its own entry points.
 *
 * swm_harness_init() does what spectrwm's main() does before its event loop, against a
 * private Xvfb this process starts (spectrwm needs an X display and must be the only WM on it).
 *
 * Environment mocking (not target code):
 *  - fork() in spectrwm.c is routed to swm_h_fork(): the child exits at once, so a config's
 *    bar_action / autorun never runs an arbitrary program per input. The parent side of
 *    spectrwm's code runs unchanged.
 *  - SWM_STARTED=YES is set, as main() sets it after its first load (disables autorun/layout
 *    re-application on reload, exactly like a running WM's reload).
 */
#ifndef SWM_HARNESS_H
#define SWM_HARNESS_H

#include <sys/types.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>

pid_t swm_h_fork(void);
#define fork swm_h_fork
#define main swm_main
#include "../../spectrwm.c"
#undef main
#undef fork

pid_t swm_h_fork(void)
{
	pid_t p = fork();
	if (p == 0)
		_exit(0);
	return p;
}

/* Start a private Xvfb; it picks a free display (-displayfd) and dies with us. */
static int swm_spawn_xvfb(void)
{
	int fds[2];
	char fdarg[16], buf[32], disp[40];
	ssize_t n, got = 0;
	pid_t pid;

	if (pipe(fds) != 0)
		return -1;
	pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		close(fds[0]);
		snprintf(fdarg, sizeof fdarg, "%d", fds[1]);
		int devnull = open("/dev/null", O_WRONLY);
		if (devnull >= 0) { dup2(devnull, 1); dup2(devnull, 2); }
		execlp("Xvfb", "Xvfb", "-displayfd", fdarg, "-screen", "0", "800x600x24",
		    "-nolisten", "tcp", "-noreset", "-extension", "MIT-SHM", (char *)0);
		_exit(127);
	}
	close(fds[1]);
	while (got < (ssize_t)sizeof buf - 1 &&
	    (n = read(fds[0], buf + got, sizeof buf - 1 - got)) > 0) {
		got += n;
		if (memchr(buf, '\n', got))
			break;
	}
	close(fds[0]);
	if (got <= 0)
		return -1;
	buf[got] = 0;
	buf[strcspn(buf, "\n")] = 0;
	snprintf(disp, sizeof disp, ":%s", buf);
	setenv("DISPLAY", disp, 1);
	return 0;
}

/* Write `data` to the config file path and point spectrwm at it (like `spectrwm -c path`). */
static void swm_set_conf(const char *path, const uint8_t *data, size_t size)
{
	FILE *f = fopen(path, "wb");
	if (f == NULL)
		abort();
	if (size && fwrite(data, 1, size, f) != size)
		abort();
	fclose(f);
	free(conf_file);
	if ((conf_file = strdup(path)) == NULL)
		abort();
	conf_file_user = true;
}

/* After a reload, reap a bar_action child spectrwm started (swm_h_fork's child exited). */
static void swm_reap_bar(void)
{
	if (bar_pid) {
		waitpid(bar_pid, NULL, 0);
		bar_pid = 0;
	}
	bar_extra_stop();
	bar_ext_buf[0] = '\0';
}

/* main()'s setup, minus getopt and the event loop. `conf` may be NULL (defaults). */
static void swm_harness_init(const char *conf)
{
	xcb_generic_event_t *evt;
	struct swm_region *r;
	int i, num_screens;
	const char *tmp = getenv("TMPDIR");

	if (swm_spawn_xvfb() != 0)
		abort();
	setenv("SWM_STARTED", "YES", 1);
	setenv("HOME", tmp && *tmp ? tmp : "/tmp", 1);
	signal(SIGPIPE, SIG_IGN);

	time_started = time(NULL);
	static char *argv0[] = { "spectrwm", NULL };
	start_argv = argv0;
	setlocale(LC_CTYPE, "");
	setlocale(LC_TIME, "");

	if ((display = XOpenDisplay(0)) == NULL)
		abort();
	conn = XGetXCBConnection(display);
	if (xcb_connection_has_error(conn))
		abort();
	XSetEventQueueOwner(display, XCBOwnsEventQueue);
	xcb_prefetch_extension_data(conn, &xcb_randr_id);
	xcb_grab_server(conn);
	xcb_aux_sync(conn);
	while ((evt = get_next_event(false)))
		free(evt);
	if (enable_wm())
		abort();
	cursors_load();
	xcb_aux_sync(conn);

	setup_globals();
	setup_extensions();
	setup_screens();
	setup_ewmh();
	setup_keybindings();
	setup_btnbindings();
	setup_quirks();
	setup_spawn();
	if (conf) {
		conf_file = strdup(conf);
		conf_file_user = true;
		conf_load(conf_file, SWM_CONF_DEFAULT);
	}
	setup_marks();
	setup_fonts();
	validate_spawns();

	num_screens = get_screen_count();
	for (i = 0; i < num_screens; i++)
		TAILQ_FOREACH(r, &screens[i].rl, entry)
			bar_setup(r);
	grab_windows();
	grabkeys();
	grabbuttons();
	for (i = 0; i < num_screens; i++) {
		refresh_stack(&screens[i]);
		update_stacking(&screens[i]);
		refresh_strut(&screens[i]);
		update_layout(&screens[i]);
		update_mapping(&screens[i]);
	}
	xcb_ungrab_server(conn);
	flush();
	setup_focus();
}

/* Drain X events spectrwm's own requests caused, then redraw every bar. */
static void swm_settle(void)
{
	xcb_generic_event_t *evt;
	int i, num_screens = get_screen_count();

	xcb_aux_sync(conn);
	while ((evt = get_next_event(false))) {
		event_handle(evt);
		free(evt);
	}
	for (i = 0; i < num_screens; i++)
		update_bars(&screens[i]);
	xcb_aux_sync(conn);
}

#endif
