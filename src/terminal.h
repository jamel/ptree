/* Terminal control sequences shared by rendering and watch mode. */

#pragma once

/* Synchronized output: a terminal that supports it shows nothing drawn after
 * SYNC_BEGIN until SYNC_END, and one that doesn't ignores both. */
#define SYNC_BEGIN "\033[?2026h"
#define SYNC_END "\033[?2026l"

#define HIDE_CURSOR "\033[?25l"
#define SHOW_CURSOR "\033[?25h"
#define CURSOR_HOME "\033[H"

/* Erase from the cursor to the end of the line or display. */
#define ERASE_LINE "\033[K"
#define ERASE_DISPLAY "\033[J"

/* Select Graphic Rendition: text styles and foreground colors. */
#define SGR_RESET "\033[0m"
#define SGR_BOLD "\033[1m"
#define SGR_DIM "\033[2m"
#define SGR_RED "\033[31m"
#define SGR_GREEN "\033[32m"
#define SGR_YELLOW "\033[33m"
#define SGR_CYAN "\033[36m"
#define SGR_GRAY "\033[90m"
#define SGR_BRIGHT_WHITE "\033[97m"
