Running plot.com to display .plt files

# display general help
plot

# display the file 01.plt
plot 01.plt

# display all .plt files, -c = clear between plots
#                         -l = loop (don't stop plotting)
#                         -m = display messages
#                         -d 40 = delay between plots
plot *.plt -c -l -m -d 40

# Note on -d xxx
#  on 4MHz   -d 40   will delay 2 seconds  (40/20)
#  on 2MHz   -d 40   will delay 4 seconds  (40/10)

