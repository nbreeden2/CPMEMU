/* editcfg.h - Configuration constants for EDIT */

#ifndef EDITCFG_H
#define EDITCFG_H

/* BDS C compatibility */
#define NULL 0

/* Screen dimensions */
#define TABSIZE  8              /* Tab stop spacing */
#define LINEWID  74             /* Line width (80 - 6 for line nums) */
#define MAXLINE  255            /* Maximum line length */
#define SCRLINES 22             /* Editable screen lines */
#define SCRCOLS  80             /* Screen columns */
#define LNUMWID  5              /* Line number width */

/* Undo/clipboard */
#define UNDODPTH 10             /* Undo stack depth */
#define BLKSIZE  3072           /* Clipboard size (3K) */
#define SRCHMAX  64             /* Max search string length */

/* File backup option */
#define BACKUP   1              /* 1=create .BAK, 0=no backup */

/* Memory allocation for 48K system */
#define TXTBUFSZ 18432          /* Text buffer size (~18K) */
#define UNDOBFSZ 3072           /* Undo buffer size (3K) */
#define MAXLINES 500            /* Maximum number of lines */

/* Key codes */
#define K_UP     256
#define K_DOWN   257
#define K_LEFT   258
#define K_RIGHT  259
#define K_HOME   260
#define K_END    261
#define K_PGUP   262
#define K_PGDN   263
#define K_DEL    264
#define K_F1     265
#define K_F3     266

/* Control key codes */
#define CTRL_A   1
#define CTRL_B   2
#define CTRL_F   6
#define CTRL_G   7
#define CTRL_H   8
#define CTRL_K   11
#define CTRL_N   14
#define CTRL_O   15
#define CTRL_Q   17
#define CTRL_R   18
#define CTRL_S   19
#define CTRL_T   20
#define CTRL_W   23
#define CTRL_X   24
#define CTRL_Y   25
#define CTRL_Z   26
#define ESC_CHAR 27
#define BKSPC    8
#define DEL_CHAR 127
#define ENTER    13

/* VT100 escape sequences */
#define ESC      "\033"
#define CLR_SCR  "\033[2J"
#define HOME_CUR "\033[H"
#define CLR_EOL  "\033[K"
#define CLR_EOS  "\033[J"
#define NORMAL   "\033[0m"
#define REVERSE  "\033[7m"
#define HIDE_CUR "\033[?25l"
#define SHOW_CUR "\033[?25h"

#endif
