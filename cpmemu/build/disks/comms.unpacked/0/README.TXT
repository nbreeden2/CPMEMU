The communication programs for IMSAI 8080 require CP/M 2.2
with the latest BIOS from August 2019 with support for the
second SIO-2 port. For the IMSAI 8080esp firmware update
v1.2.1 or later is required.


Kermit is the generic CP/M-80 version, to connect to the
serial port use:

	SET PORT UC1
	CONNECT


The configuration file for xmodem has the IMSAI 8080
ports defined for the second serial port, so that is
used if the configuration file is found on the current
disk. The program also can be used without configuration
file and option /X1, it will use the CP/M PTR and PTP
devices supported in the BIOS then.


QTerm is patched for a DEC VT-100 terminal, so don't
use the program on the VIO screen. The escape character
is patched to CTL-^. With CTL-^ U you can select which
channel to use for the modem, A is the second serial
in the IMSAI 8080esp, B is a Hayes modem in a future
update.

Udo Munk - September 2019