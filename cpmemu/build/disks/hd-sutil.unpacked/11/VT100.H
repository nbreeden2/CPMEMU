/* VT100.H
 * Header file to setup defines and functions 
 *   for managing a VT100/VT132/S-132 terminals.
 * Includes defintions that are not VT100 specific
 *   for later terminals in the VTxxx series. 
 * V1.1b June 19, 2023 - NBBII 
 * https://thehighnibble.com/vt132/
 */

/* Character Attributes On and Off */
#define RESET       0  /* VT100 - All  off         - SGR0 */
#define BOLD        1  /* VT100 - Bold             - SGR1 */
#define BOLDOFF    21  /*       - Bold Off         -      */
#define DIM         2  /*       - Dim              - SGR2 */
#define NORMINTEN  22  /*       - Normal Intensity -      */
#define ITALIC      3  /*       - Italic           - SGR3 */
#define ITALICOFF  23  /*       - Italic Off       -      */
#define UNDERSCORE  4  /* VT100 - Underscore       - SGR4 */
#define UNDERLINE   4  /* VT100 - Underscore       - SGR4 */
#define UNDEROFF   24  /*       - Underscore off   -      */
#define BLINK       5  /* VT100 - Blink            - SGR5 */
#define BLINKOFF   25  /*       - Blinking off     -      */
#define RAPID       6  /*       - Rapid Blink      -      */
#define RAPOFF     26  /*       - Rapid Off        -      */
#define REVERSE     7  /* VT100 - Reverse          - SGR6 */
#define REVOFF     27  /*       - Reverse off      -      */
#define INVISIBLE   8  /*       - Invisible Image  - SGR7 */
#define INVOFF     28  /*       - Invisible off    -      */
#define STRIKE      9  /*       - Strike Thru      -      */
#define STRIKEOFF  29  /*       - Strike Thru off  -      */
/* Character Attributes Others */
#define PRIMARY    10  /*       - Default Font      -     */
#define ALT1FONT   11  /*       - Alt Font 1        -     */ 
#define ALT2FONT   12  /*       - Alt Font 2        -     */ 
#define ALT3FONT   13  /*       - Alt Font 3        -     */ 
#define ALT4FONT   14  /*       - Alt Font 4        -     */ 
#define ALT5FONT   15  /*       - Alt Font 5        -     */ 
#define ALT6FONT   16  /*       - Alt Font 6        -     */ 
#define ALT7FONT   17  /*       - Alt Font 7        -     */ 
#define ALT8FONT   18  /*       - Alt Font 8        -     */ 
#define ALT9FONT   19  /*       - Alt Font 9        -     */ 
#define FRAKTUR    20  /*       - Gothic            -     */
#define DBLUNDER   21  /*       - Double Underscore -     */

/* Colors supported by the VT132/S-132 and others
 * The #defined value is sent to the terminal as part of "^[[%1d" 
 *  or "^[[%1d;%1dm" 
 */
#define BLACK      30
#define RED        31
#define GREEN      32
#define YELLOW     33
#define BLUE       34
#define MAGENTA    35
#define CYAN       36
#define WHITE      37
/* Color modifiers - are added to the base color I.E.  WHITE+BG+BRIGHT */
#define FG          0  /* Colors are for Foreground */
#define BG         10  /* Offset for Background     */
#define BRIGHT     60  /* Offset for bright colors FG=90-97 BG=100-107 */
/*
   sColor(GREEN);         will set the character foreground : GREEN
   sColor(GREEN+BG);      will set the character background : GREEN
   sColor(RED+BRIGHT);    will set the character foreground : BRIGHT RED
   sColor(RED+BG+BRIGHT); will set the character background : BRIGHT RED
*/

/* Terminal Attributes */
#define COL132    100   /* VT100 - 132 Column mode - DECCOLM */
#define COL80     101   /* VT100 -  80 Column mode - DECCOLM */
#define ENACOL    102   /* VT100 - Allow   80/132 switching */
#define DISCOL    103   /* VT100 - Disable 80/132 switching */
#define DWSH      104   /* VT100 - Double width single height */
#define SWSH      105   /* VT100 - Single width single height */
#define DHTOP     106   /* VT100 - Double height top row    */
#define DHBOT     107   /* VT100 - Double height bottom row */
#define SMOOTH    108   /* VT100 - Smooth Scrolling - DECSCLM */
#define JUMP      109   /* VT100 - Jump Scrolling   - DECSCLM */

/* Character sets
 * For VT132, S-132 and Standalone 132 these may require toggling bit 8
 *   in setup on page 'Set-up D' Option 7 'Toggle MCS/NRCS'
 */
#define UKG0      120 /* G0 United Kingdom */
#define UKG1      121 /* G1 United Kingdom */
#define USG0      122 /* G0 United States */
#define USG1      123 /* G1 United States */
#define G0SPEC    124 /* G0 Special Chars & Line set */
#define G1SPEC    125 /* G1 Special Chars & Line set */
#define G0ALT     126 /* G0 Alternate ROM */
#define G1ALT     127 /* G1 Alternate ROM */
#define G0ROM     128 /* G0 Alt Char ROM & Special Graphics */
#define G1ROM     129 /* G1 Alt Char ROM & Special Graphics */

/* misc stuff */
#define BGRESET   140  /* reset the background color to default */

/* Keyboard LEDs */
#define LOFF      160  /* All keyboard LEDs off           - DECLL0 */
#define L1ON      161  /* Keyboard LED 1 On - NumLock     - DECll1 */
#define L2ON      162  /* Keyboard LED 2 On - CapsLock    - DECLL2 */
#define L3ON      163  /* Keyboard LED 3 On - ScrollLock  - DECLL3 */
#define L4ON      164  /* No LED on a PC keyboard         - DECLL4 */
#define L1OFF     165  /* Keyboard LED 1 Off - NumLock    - DECLL1 */
#define L2OFF     166  /* Keyboard LED 2 Off - CapsLock   - DECLL2 */
#define L3OFF     167  /* Keyboard LED 3 Off - ScrollLock - DECLL3 */
#define L4OFF     168  /* No LED on a PC keyboard         - DECLL4 */

/* end of the header file */

