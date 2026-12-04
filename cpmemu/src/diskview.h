#ifndef CPMEMU_DISKVIEW_H
#define CPMEMU_DISKVIEW_H

/* Link to disk-display (DISK_DISPLAY.md sections 4 and 7): streams the
 * disk activity record (disk_activity.c) to the window. cpmemu is the TCP
 * client, like the front panel. */

void diskview_init(void);       /* from main, when DISKVIEW = on and usable */
int  diskview_connected(void);

#endif
