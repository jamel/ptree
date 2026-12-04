#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include <ctype.h>
#include <inttypes.h>
#include <limits.h>
#include <locale.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "mem.h"
#include "render.h"
#include "snapshot.h"
#include "terminal.h"

const char *usage_color(double value, double yellow, double red)
{
	if (value >= red) {
		return SGR_RED;
	}

	if (value >= yellow) {
		return SGR_YELLOW;
	}

	return SGR_GREEN;
}

void format_size(char *text, size_t size, uint64_t bytes)
{
	static const char units[] = "KMGT";

	if (bytes < 1024) {
		snprintf(text, size, "%" PRIu64, bytes);
		return;
	}

	double value = (double)bytes / 1024;
	size_t unit = 0;
	while (value >= 1023.5 && unit + 1 < sizeof(units) - 1) {
		value /= 1024;
		unit++;
	}

	snprintf(text, size, "%.*f%c", value < 9.95 ? 1 : 0, value,
		 units[unit]);
}

double cpu_usage(const proc_t *proc, const snapshot_t *previous, double uptime,
		 double interval)
{
	/* Watch frames use the CPU time consumed since the last scan. */
	if (interval > 0) {
		size_t index = find_proc(previous, proc->pid);
		if (index != UINT32_MAX) {
			const proc_t *old = &previous->procs[index];
			/* A reused PID belongs to a different process, and a
			 * hidden sample has no counters to subtract. */
			if (!old->usage_hidden &&
			    old->start_ns == proc->start_ns &&
			    proc->utime_ns >= old->utime_ns &&
			    proc->stime_ns >= old->stime_ns) {
				double used_ns = (double)(proc->utime_ns -
							  old->utime_ns) +
						 (double)(proc->stime_ns -
							  old->stime_ns);
				return 100.0 * used_ns / 1e9 / interval;
			}
		}
	}

	/* One-shot output and a process's first sample use the lifetime average. */
	double elapsed = uptime - (double)proc->start_ns / 1e9;

	return elapsed > 0 ? 100.0 *
				     ((double)proc->utime_ns +
				      (double)proc->stime_ns) /
				     1e9 / elapsed :
			     0;
}

void view_init(format_t format, int color, const proc_system_t *sys,
	       view_t *view)
{
	*view = (view_t){
		.format = format,
		.color = color,
		.pid_width = snprintf(NULL, 0, "%d", sys->pid_max - 1),
		.cpu_width = snprintf(NULL, 0, "%.1f", sys->ncores * 100.0),
		.mem_width = (int)strlen("1023K"), /* widest below 1024T */
		.name_max = sys->name_max,
	};

	if (view->pid_width < 3) {
		view->pid_width = 3;
	}
}

static int print_string(const char *text, buff_t **frame)
{
	return buff_append(frame, text, strlen(text));
}

/* Keep text on one display line, including in terminal watch mode: control
 * characters become '?'. */
static int print_text(const char *text, size_t n, buff_t **frame)
{
	int rv = buff_append(frame, text, n);
	if (rv != 0) {
		return rv;
	}

	char *copy = (*frame)->data + (*frame)->len - n;
	for (size_t i = 0; i < n; i++) {
		if (iscntrl((unsigned char)copy[i])) {
			copy[i] = '?';
		}
	}

	return 0;
}

span_t find_command_name(const char *cmdline, size_t len, const char *comm,
			 uint8_t name_max)
{
	const size_t comm_len = strlen(comm);

	/* A word starts the line or follows a space; its basename follows its
	 * last slash. */
	for (size_t at = 0; comm_len > 0 && at + comm_len <= len; at++) {
		if ((at > 0 && cmdline[at - 1] != ' ' &&
		     cmdline[at - 1] != '/') ||
		    memcmp(cmdline + at, comm, comm_len) != 0) {
			continue;
		}

		/* A truncated comm names the rest of the basename too. */
		size_t end = at + comm_len;
		while (comm_len == name_max && end < len &&
		       cmdline[end] != ' ' && cmdline[end] != '/') {
			end++;
		}

		if (end == len || cmdline[end] == ' ') {
			return (span_t){ .start = at, .end = end };
		}
	}

	size_t end = 0;
	while (end < len && cmdline[end] != ' ') {
		end++;
	}

	size_t start = end;
	while (start > 0 && cmdline[start - 1] != '/') {
		start--;
	}

	return (span_t){ .start = start, .end = end };
}

/* Print a command, dimming what precedes its name and brightening the name. */
static int print_command(const char *command, size_t n, span_t name, int color,
			 buff_t **frame)
{
	if (!color) {
		return print_text(command, n, frame);
	}

	if (name.start) {
		int rv = print_string(SGR_GRAY, frame);
		if (rv != 0) {
			return rv;
		}

		rv = print_text(command, name.start, frame);
		if (rv != 0) {
			return rv;
		}
	}

	int rv = print_string(SGR_BRIGHT_WHITE, frame);
	if (rv != 0) {
		return rv;
	}

	rv = print_text(command + name.start, name.end - name.start, frame);
	if (rv != 0) {
		return rv;
	}

	rv = print_string(SGR_RESET, frame);
	if (rv != 0) {
		return rv;
	}

	return print_text(command + name.end, n - name.end, frame);
}

/* Print a row's PID, %CPU and RSS columns. */
static int print_usage(const view_t *view, const proc_t *proc,
		       const snapshot_t *previous, double uptime,
		       double interval, buff_t **frame)
{
	int color = view->color;
	const char *reset = color ? SGR_RESET : "";

	if (proc->usage_hidden) {
		return buff_printf(frame, "%s%*d%s %*s %*s ",
				   color ? SGR_CYAN : "", view->pid_width,
				   (int)proc->pid, reset, view->cpu_width, "-",
				   view->mem_width, "-");
	}

	double cpu = cpu_usage(proc, previous, uptime, interval);
	uint64_t bytes = proc->rss_bytes;
	const char *cpu_color = color ? usage_color(cpu, 50, 90) : "";
	const char *mem_color =
		color ? usage_color((double)bytes, 100 << 20, 1 << 30) : "";
	char rss[16];
	format_size(rss, sizeof(rss), bytes);

	return buff_printf(frame, "%s%*d%s %s%*.1f%s %s%*s%s ",
			   color ? SGR_CYAN : "", view->pid_width,
			   (int)proc->pid, reset, cpu_color, view->cpu_width,
			   cpu, reset, mem_color, view->mem_width, rss, reset);
}

/* Print the branches from a row's ancestors down to it. */
static int print_branches(const proc_t *procs, const size_t *ancestors,
			  size_t depth, int color, buff_t **frame)
{
	if (!depth) {
		return 0;
	}

	if (color) {
		int rv = print_string(SGR_DIM, frame);
		if (rv != 0) {
			return rv;
		}
	}

	for (size_t i = 1; i < depth; i++) {
		const char *branch = procs[ancestors[i]].sibling != UINT32_MAX ?
					     " |  " :
					     "    ";
		int rv = print_string(branch, frame);
		if (rv != 0) {
			return rv;
		}
	}

	return buff_printf(frame, " \\_ %s", color ? SGR_RESET : "");
}

/* End a row with its command line, or [comm] when that is empty or
 * unreadable. */
static int print_command_line(const view_t *view, const snapshot_t *current,
			      const proc_t *proc, buff_t **frame)
{
	const int color = view->color;
	const span_t cmdline = proc->cmdline;
	if (cmdline.end > cmdline.start) {
		const char *command = current->commands->data + cmdline.start;
		size_t n = cmdline.end - cmdline.start;
		/* Only color shows the name. */
		span_t name = color ? find_command_name(command, n, proc->comm,
							view->name_max) :
				      (span_t){ 0 };
		int rv = print_command(command, n, name, color, frame);
		if (rv != 0) {
			return rv;
		}

		return buff_append(frame, "\n", 1);
	}

	size_t length = strlen(proc->comm);
	int rv = buff_append(frame, "[", 1);
	if (rv != 0) {
		return rv;
	}

	rv = print_command(proc->comm, length, (span_t){ .end = length }, color,
			   frame);
	if (rv != 0) {
		return rv;
	}

	return buff_append(frame, "]\n", 2);
}

/* Render the tree under each root, from the child lists linked in PID order. */
static int print_forest(const view_t *view, snapshot_t *current,
			const snapshot_t *previous, const size_t *roots,
			size_t nroots, buff_t **frame)
{
	const proc_t *procs = current->procs;
	int color = view->color;

	double interval = 0;
	if (previous && previous->procs) {
		interval = (double)(current->sampled_at.tv_sec -
				    previous->sampled_at.tv_sec) +
			   (current->sampled_at.tv_nsec -
			    previous->sampled_at.tv_nsec) /
				   1e9;
	}

	int rv = buff_reserve(&current->stack, current->n * sizeof(size_t));
	if (rv != 0) {
		return rv;
	}

	size_t *ancestors = (size_t *)current->stack->data;

	rv = buff_printf(frame, "%s%*s %*s %*s %s%s\n", color ? SGR_BOLD : "",
			 view->pid_width, "PID", view->cpu_width, "%CPU",
			 view->mem_width, "RSS", "COMMAND",
			 color ? SGR_RESET : "");
	if (rv != 0) {
		return rv;
	}

	size_t depth = 0, root = 0;
	for (size_t cur = nroots ? roots[0] : UINT32_MAX; cur != UINT32_MAX;) {
		const proc_t *proc = &procs[cur];
		rv = print_usage(view, proc, previous, current->uptime,
				 interval, frame);
		if (rv != 0) {
			return rv;
		}

		rv = print_branches(procs, ancestors, depth, color, frame);
		if (rv != 0) {
			return rv;
		}

		rv = print_command_line(view, current, proc, frame);
		if (rv != 0) {
			return rv;
		}

		if (proc->child != UINT32_MAX) {
			ancestors[depth++] = cur;
			cur = proc->child;
			continue;
		}

		while (depth > 0 && procs[cur].sibling == UINT32_MAX) {
			cur = ancestors[--depth];
		}

		if (depth > 0) {
			cur = procs[cur].sibling;
		} else {
			/* A root's sibling link belongs to its unselected parent. */
			cur = ++root < nroots ? roots[root] : UINT32_MAX;
		}
	}

	return 0;
}

int render(const view_t *view, snapshot_t *current, const snapshot_t *previous,
	   buff_t **frame)
{
	proc_t *procs = current->procs;

	if (view->format == FORMAT_TREE) {
		const pid_key_t *keys = (const pid_key_t *)current->keys->data;
		size_t *roots = (size_t *)current->queue->data;
		size_t nroots = 0;
		for (size_t k = 0; k < current->n; k++) {
			size_t i = keys[k].index;
			size_t parent = procs[i].parent;
			if (procs[i].matched &&
			    (parent == UINT32_MAX || !procs[parent].selected)) {
				roots[nroots++] = i;
			}
		}

		current->queue->len = nroots * sizeof(*roots);

		return print_forest(view, current, previous, roots, nroots,
				    frame);
	}

	const size_t *queue = (const size_t *)current->queue->data;
	size_t n = current->queue->len / sizeof(*queue);
	char separator = view->format == FORMAT_COMMA ? ',' : '\n';
	for (size_t i = 0; i < n; i++) {
		int rv = buff_printf(frame, "%d%c", (int)procs[queue[i]].pid,
				     i + 1 < n ? separator : '\n');
		if (rv != 0) {
			return rv;
		}
	}

	return 0;
}

/* Erase the rest of a row that the frame doesn't fill. A full row is left
 * alone: the cursor stays on its last column, which the erase would clear. */
static void erase_rest_of_row(int col, int cols, FILE *out)
{
	if (col < cols) {
		fputs(ERASE_LINE, out);
	}
}

void redraw(const char *frame, int rows, int cols, int color,
	    locale_t display_locale, FILE *out)
{
	int row = 0, col = 0;
	mbstate_t state = { 0 };
	/* Apply the user's character encoding to display without changing regexes. */
	locale_t previous_locale = uselocale(display_locale);

	/* Overwrite the last frame rather than clear the screen first: a
	 * terminal without synchronized output may paint before it has read the
	 * whole frame, and a cleared screen would then flash blank rows. */
	fputs(SYNC_BEGIN CURSOR_HOME, out);
	while (*frame && row < rows) {
		/* Renderer-generated SGR sequences take no display columns. */
		if (frame[0] == '\033' && frame[1] == '[') {
			size_t length = 2 + strspn(frame + 2, "0123456789;");
			if (frame[length] == 'm') {
				fwrite(frame, 1, length + 1, out);
				frame += length + 1;
				continue;
			}
		}

		if (*frame == '\n') {
			erase_rest_of_row(col, cols, out);
			row++;
			if (row < rows) {
				fputc('\n', out);
			}

			col = 0;
			frame++;
		} else {
			wchar_t wc;
			/* macOS's MB_CUR_MAX ignores uselocale. */
			size_t length = mbrtowc(&wc, frame, MB_LEN_MAX, &state);
			size_t count = length;
			const char *text = frame;
			int width;
			if (length == (size_t)-1 || length == (size_t)-2) {
				state = (mbstate_t){ 0 };
				length = count = 1;
				text = "?";
				width = 1;
			} else {
				width = wcwidth(wc);
				if (width < 0 || width > cols) {
					count = 1;
					text = "?";
					width = 1;
				}
			}

			if (col + width > cols) {
				erase_rest_of_row(col, cols, out);
				row++;
				if (row == rows) {
					break;
				}

				fputc('\n', out);
				col = 0;
			}

			fwrite(text, 1, count, out);
			col += width;
			frame += length;
		}
	}

	/* A frame shorter than the screen leaves the last one's lower rows. */
	if (row < rows) {
		if (col < cols) {
			fputs(ERASE_DISPLAY, out);
		} else if (row + 1 < rows) {
			fputs("\n" ERASE_DISPLAY, out);
		}
	}

	if (color && *frame) {
		/* Clipping may discard the reset at the end of a styled field. */
		fputs(SGR_RESET, out);
	}

	fputs(SYNC_END, out);

	if (display_locale) {
		uselocale(previous_locale);
	}
}
