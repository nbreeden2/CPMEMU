#include <stdio.h>

/*
 * Send Tek 40xx plot files to a Tek 40xx terminal via a dedicated
 * SIO-2 channel — bypasses the BDOS console (which Path A on the
 * tek-display project shares with the Tek wire). Output goes
 * straight to ports 04/05 (SIO-2 channel B at port_base 0x02).
 *
 * cpmemu CNF for this:
 *   SIO2_CHA = cmd                  ; console stays in cmd window
 *   SIO2_CHB = tcp-listen:13770     ; SIO-2 chB is the Tek wire
 *
 * tek-display connects with --connect; this program writes the
 * .plt bytes directly to chB so the tube renders graphics while
 * your CP/M console output stays in cmd.
 *
 * 8251 status register at port 0x05, bit 0 = TxRDY (transmit
 * holding register empty). Spin until set, then write the data
 * byte to port 0x04.
 *
 * Compile with BDS C V1.6 under CP/M 2.2:
 *   cc plot2
 *   clink plot2 wildex20
 *
 * Derived from PLOT.C by the Shadowtron Blog author (public
 * domain, Feb 2023). This variant is also released as public
 * domain.
 */

#define DATA_PORT  0x04   /* SIO-2 chB data */
#define STAT_PORT  0x05   /* SIO-2 chB status; bit 0 = TxRDY */

#define BLENGTH    128

/* --- low-level I/O -------------------------------------------- */

sendByte(b)
char b;
{
    /* Wait for the 8251 chB transmit holding register to be empty. */
    while ((inp(STAT_PORT) & 1) == 0) ;
    outp(DATA_PORT, b);
}

sendBuffer(buf, count)
char *buf;
int   count;
{
    int i;
    for (i = 0; i < count; i++) sendByte(buf[i]);
}

/* Reset + clear the Tek surface. */
tekClear()
{
    sendByte(27); sendByte(17);   /* <esc>DC1 — reset           */
    sendByte(27); sendByte(12);   /* <esc>FF  — clear screen    */
}

/* --- argument parsing + file loop --------------------------- */

main(argc, argv)
int    argc;
char **argv;
{
    int   i;
    int   message;
    int   loop;
    int   clear;
    int   delay;
    int   pause;
    FILE *pfile;
    char  buffer[BLENGTH + 1];
    int   count;

    message = 0;
    loop    = 0;
    clear   = 0;
    delay   = 0;
    pause   = 0;

    if (argc < 2) {
        doHelp();
        return;
    }

    /* same flag scanning shape as PLOT.C — walk argv backwards
     * stripping recognised flags so wildexp doesn't see them. */
    for (i = (argc - 1); i > 1; i--) {
        if (strcmp(argv[i], "-L") == 0) {
            loop = 1; argc--;
        }
        else if (strcmp(argv[i], "-D") == 0) {
            delay = atoi(argv[i + 1]); argc--; argc--;
        }
        else if (strcmp(argv[i], "-C") == 0) {
            clear = 1; argc--;
        }
        else if (strcmp(argv[i], "-P") == 0) {
            pause = 1; argc--;
        }
        else if (strcmp(argv[i], "-M") == 0) {
            message = 1; argc--;
        }
    }

    /* Status messages stay on the BDOS console — they don't
     * pollute the Tek window. That's the whole point of plot2. */
    if (message == 1) {
        printf("plot2: ");
        if (clear  == 1) printf("clear ");
        if (delay  >  0) printf("delay=%d ", delay);
        if (loop   == 1) printf("loop ");
        if (pause  == 1) printf("pause ");
        printf("\n");
        if (pause == 0) {
            printf("Press <ctrl>c on the console to exit.\n");
        }
    }

    wildexp(&argc, &argv);

    if (argc <= 1) {
        printf("plot2: no files match the filter\n");
        return;
    }

    if (message == 1) {
        printf("Files to plot:\n");
        for (i = 1; i < argc; i++) {
            printf("  %d: %s\n", i, argv[i]);
        }
    }

    do {
        for (i = 1; i < argc; i++) {
            if (message == 1) {
                printf("Plotting %s\n", argv[i]);
            }

            if (clear == 1) tekClear();

            pfile = fopen(argv[i], "rb");
            if (pfile == NULL) {
                printf("plot2: cannot open %s\n", argv[i]);
                continue;
            }

            count = fread(buffer, 1, BLENGTH, pfile);
            while (count > 0) {
                sendBuffer(buffer, count);
                count = fread(buffer, 1, BLENGTH, pfile);
            }

            fclose(pfile);

            if (delay > 0) sleep(delay);

            if (pause == 1) {
                printf("Press key for next plot, or <ctrl>c to exit\n");
                getchar();
                while (kbhit() == 1) getchar();
            }
        }
    } while (loop == 1);

    return;
}

doHelp()
{
    printf("\n");
    printf("plot2 - Version 1.0\n");
    printf("Outputs Tek plot files to SIO-2 channel B (ports 04/05).\n");
    printf("Console stays in cmd; Tek wire is dedicated.\n\n");
    printf("Required cpmemu CNF:\n");
    printf("  SIO2_CHA = cmd\n");
    printf("  SIO2_CHB = tcp-listen:13770\n\n");
    printf("Options: -L     loop over all files continuously\n");
    printf("         -C     clear the Tek screen between plots\n");
    printf("         -D nnn delay nnn cycles between plots\n");
    printf("         -P     pause for keypress between plots\n");
    printf("         -M     enable status messages on console\n\n");
    printf("Usage:   plot2 file [-L] [-C] [-D nnn] [-P] [-M]\n");
    printf("         plot2 *.plt -C -L -D 40\n");
}
