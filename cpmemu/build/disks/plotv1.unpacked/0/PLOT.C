#include <stdio.h>

/*
 * Send Tek 40xx plot files to a Tek 40xx terminal
 * Expects to run on a DEC VTxxx terminal
 * Assumes the Tek terminal is on the VTxxx AUX port
 * Compile with BDSC V1.6 under CP/M 2.2 (K&R c compiler)
 * Written on the High Nibble IMSAI 8080 Emulator
 * Uses WILDEX20 to do the filename wildcard expansion
 *  To compile
 *    cc wildex20     (part of the BDSC distribution, only needed once)
 *    cc plot
 *    clink plot wildex20
 * This program is released as public domain by the author, Feb 2023
 * http://www.youtube.com/shadowtronblog
 */

#define BLENGTH  128 /* length of the plot file read buffer */ 

/* V1.0 */
main(argc,argv)
int  argc;
char **argv;
{
  int  i;
  int  message; /* true = display run time messages on TTY:       */
  int  loop;    /* true = keep looping on the file(s)             */
  int  clear;   /* true = clear screen between loops              */
  int  delay;   /* true = delay between loops                     */
  int  pause;   /* true = pause between plots, wait for keypress  */
  FILE *pfile;  /* File struct * for the file  to be dumped       */
  char buffer[BLENGTH+1]; /* need room for a 0x00 at the end      */
  int  count;   /* how many bytes were read from the file         */

  /* set the initial switches - all disabled */
  message = 0;
  loop    = 0;
  clear   = 0;
  delay   = 0;
  pause  = 0;
  
  /* one or more command line args is required */
  if (argc < 2)
  {
    doHelp();  /* give a brother a little help */
    return;
  } 

  for (i=(argc-1);i>1;i--)  /* loop over all argc[]s */
  {
    if (strcmp(argv[i],"-L") == 0)  /* loop */
    {
      loop = 1;
      argc--;   /* we decrement argc so wildex20 won't see this argv[] */
    }
    else if (strcmp(argv[i],"-D") == 0)  /* delay */
    {
      delay = atoi(argv[i+1]); /* retrieve the requested delay */
      argc--;
      argc--;
    }
    else if (strcmp(argv[i],"-C") == 0)  /* clear */
    {
      clear = 1;
      argc--;
    }
    else if (strcmp(argv[i],"-P") == 0)  /* pause */
    {
      pause = 1;
      argc--;
    }
    else if (strcmp(argv[i],"-M") == 0)  /* message */
    {
      message = 1;
      argc--;
    }
  }

  if (message == 1)
  {
    printf("Enabled");
    if (clear   == 1) printf(":clear");
    if (delay   >  0) printf(":delay=%d",delay);
    if (loop    == 1) printf(":loop");
    if (pause   == 1) printf(":pause");
    if (message == 1) printf(":message");
    printf("\n");
    printf("Disabled");
    if (clear   == 0) printf(":clear");
    if (delay   == 0) printf(":delay");
    if (loop    == 0) printf(":loop");
    if (pause   == 0) printf(":pause");
    if (message == 0) printf(":message");
    printf("\n");
    if (pause == 0)  /* message only valid is pause is not enabled */
    {
      printf("To exit press <crtl>c on the TEK: terminal\n");
    }
  }
  
  /* process the filename(s), expand wildcards etc. */
  wildexp(&argc,&argv);

  /* handle no files match/found */
  if (argc <= 1)
  {
    printf("Error:No files match the filter criteria / filename\n");
    return;
  }

  /* argc and **argv now contain a full list of */
  /*   matching file(s) names */
  if (message == 1)
  {
    printf("Files to plot:\n");
    for (i = 1; i < argc; i++) 
    {
      printf("  %d:%s\n",i,argv[i]);
    }
  }

  auxOn();  /* output to the VT100 is redirected to the */
            /*   VT100 AUX output */
  
  do  /* we will make at least one full pass */
  {   /* file loop */
    for (i = 1; i < argc; i++) /* process each file in the list */
    {
      if (message == 1)
      {
        auxOff();
        /* will print to the TTY: */
        printf("Plotting %s\n",argv[i]);
        auxOn();
      }

      if (clear == 1)   /* clear the tek screen before each plot */
      {
        tekClear();
      }

      pfile = fopen(argv[i],"rb"); /* open for read buffered */
  
      /* get the first block from the file */
      count = fread(buffer,1,BLENGTH,pfile);
      buffer[count] = 0; /* terminate the buffer */
  
      do /* plot loop */
      {
        /* send the buffer to the aux port */
        printf("%s",buffer);

        /* get the next block from the file */
        count = fread(buffer,1,BLENGTH,pfile);
        buffer[count] = 0; /* terminate the buffer */
      }      
      while (count > 0);  /* count = 0 indicates we are at the EOF */
    
      /* all done so close the file */
      fclose(pfile);
 
      if (delay > 0)   /* user asked for a delay */
      {
        sleep(delay);  /* add some delay after plot is finished */
      }
      
      if (pause == 1)  /* wait for the user to press <Return> */
      {
        auxOff();
        printf("Press key for next plot  or  <ctrl>c to exit the run\n"); 
        getchar();  /* wait for <return> between plots */
        while (kbhit() == 1) getchar();  /* empty the buffer */
        auxOn();
      }
    }
  }
  while(loop == 1);  /* if loop is a 1 go do it again */
  
  auxOff();
  return;
}

/* display a bit of help for using the program */
doHelp()
{
  printf("\n");
  printf("plot - Version 1.0\n");
  printf("Outputs file(s) to the AUX: device\n");
  printf("Typically to a TEK: 40xx terminal\n");
  printf("Options: -l     = loop over all files continuously\n"); 
  printf("         -c     = clear the screen between each plot\n");
  printf("         -d nnn = delay after each plot 1..32000\n");
  printf("                  2MHz - 10 = 1 second\n");
  printf("                  4MHz - 20 = 1 second\n");
  printf("         -p     = pause, wait for key press between files\n");
  printf("         -m     = messages enabled\n\n"); 
  printf("Usage:   plot file <-l> <-c> <-d> <-d nnn> <-p> <-m>\n");
  printf("         plot somefile.plt\n");
  printf("         plot somefile.plt <-l> <-c> <-d nnn <-p> <-m>>\n\n");
  printf("         plot filter <-l> <-c> <-d nnn> <-p> <-m>\n");
  printf("         plot filter filter <-l> <-c> <-d nnn> <-p> <-m>\n\n");  
  printf("filters: ?=single char match   -  plot 0?.plt  <...>\n");
  printf("         *=multi  char match   -  plot 0*.plt  <...>\n");
  printf("         You can specify multiple filters\n\n"); 
}

/* Tell the TEK terminal to reset and clear the plot surface */
tekClear()
{
  printf("%c%c",27,17);   /* <esc>DC1            */
  printf("%c%c",27,12);   /* <esc><CTRL><SHIFT>K */
}  

/* redirect output to the VTxxx terminal to it's AUX port */
auxOn()
{
  printf("%c[?38h",27);  /* <esc>[?38h */
}

/* disable to redirect to the AUX port back to the terminal */
auxOff()
{
  printf("%c%c",27,03);  /* <esc><ext> */
}

